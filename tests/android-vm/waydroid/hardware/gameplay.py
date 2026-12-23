"""比較同一段遊戲操作。分開報告異動畫格、輸入、CPU、實體記帳及 RSS。"""
import argparse
import json
from pathlib import Path
import re
from statistics import median
from math import ceil


def game_gpu(hw, pid, start, end):
    """只計前景程序自己的 Metal 繪製。分開列出遊戲 EGL 與 Android RenderThread。"""
    contexts = {(lane, uid): int(es) for lane,es,owner,uid in re.findall(
        r'AOS_GL renderer=ANGLE [^\r\n]*Metal[^\r\n]* lane=(gles[12]?|ui\d+) es=(\d+) pid=(\d+) uid=(\d+)', hw)
        if owner == pid}
    streams = {}
    for t,lane,owner,uid,stream,size,draws,swaps in re.findall(
            r'AOS_GPU t_ns=(\d+) lane=(\w+) pid=(\d+) uid=(\d+) stream=(\d+) size=(\d+x\d+) draws=(\d+) swaps=(\d+)',hw):
        stamp = int(t)/1e9
        if owner != pid or (lane,uid) not in contexts or not start <= stamp <= end:
            continue
        streams.setdefault((lane,uid,stream,size),[]).append((stamp,int(draws),int(swaps)))
    out = []
    for (lane,uid,_,size),points in streams.items():
        a,b = points[0],points[-1]
        if not (a[0]<b[0] and a[1]<b[1] and a[2]<b[2]):
            continue
        if any(y[0] <= x[0] or y[1] < x[1] or y[2] < x[2] for x,y in zip(points,points[1:])):
            raise ValueError('繪圖通道計數逆轉')
        span = b[0]-a[0]
        out.append(dict(lane=lane,es=contexts[lane,uid],size=size,draws=b[1]-a[1],swaps=b[2]-a[2],
                        seconds=round(span,2),swap_fps=round((b[2]-a[2])/span,2),
                        coverage=round(span/(end-start),3)))
    return out


def presentation(path, start, end):
    # Mac 計數涵蓋整個桌面，動態桌布也會上屏，必須和遊戲送幀分開列出。
    if not path.exists():
        return {}
    samples = [(int(t)/1e9, int(count), int(errors)) for t,count,errors in re.findall(
        r'AOS_PANEL t_ns=(\d+) published=\d+ presented=(\d+) failures=(\d+)',
        path.read_text(errors='replace')) if start <= int(t)/1e9 < end]
    if (len(samples)<2 or samples[0][0]-start>1 or end-samples[-1][0]>1
            or any(c for _,_,c in samples)
            or any(not 0 < b[0]-a[0] <= 1 or b[1]<a[1] for a,b in zip(samples,samples[1:]))):
        raise ValueError('桌面呈現失敗或計數不完整')
    dt = samples[-1][0]-samples[0][0]
    return dict(desktop_fps=round((samples[-1][1]-samples[0][1])/dt,2))


def responses(actions):
    # 桌面消費指令後輪詢送幀紀錄。只適用於兩次操作之間畫面會靜止的遊戲。
    if not actions or all(len(row) == 4 for row in actions):
        return {}
    if any(len(row) != 6 or not row[1] <= row[2] <= row[4] or row[5] < row[3] for row in actions):
        raise ValueError('操作取樣缺欄位或時間逆轉')
    changed = sorted(1000*(row[4]-row[2]) for row in actions if row[5]>row[3])
    result = dict(changed=len(changed), missing=len(actions)-len(changed))
    if changed:
        result.update(median_ms=round(median(changed),1), p95_ms=round(changed[ceil(.95*len(changed))-1],1))
    return dict(response=result)


def motion(log, begin, end, times, actions, duration):
    # 由客體收到每次手勢開始算固定長度，包含第一格的等待。不可事後刪除慢幀或靜止幀。
    if not duration:
        return {}
    # 主機輪詢的第一筆 QEMU 與客體開機原點可能相差一個取樣間隔。
    # 只在定位手勢時容許該誤差，手勢、畫格與完整分析區間使用客體同一時鐘。
    starts = [float(t) for t in re.findall(r'^GAME_DRAG_BEGIN=([0-9.]+)',log,re.M)
              if begin-.6 <= float(t) < end]
    if (not 0 < duration <= end-begin or not starts or len(starts)!=len(actions)
            or starts[-1]+duration > end+.6
            or any(b-a < duration for a,b in zip(starts,starts[1:]))):
        raise ValueError('動作取樣數不符、重疊或超出測試區間')
    counts, gaps, first, active = [], [], [], []
    for start in starts:
        frame = [t for t in times if start <= t < start+duration]
        counts.append(len(frame))
        span = [1000*(b-a) for a,b in zip([start]+frame,frame+[start+duration])]
        gaps.extend(span)
        # 沒收到畫格時保留整段等待，不能把逾時誤記為零延遲。
        first.append(round(span[0],1) if frame else None)
        active.extend(span[1:])
    return dict(motion=dict(seconds_per_action=duration,frames=counts,
                fps=round(sum(counts)/(len(starts)*duration),2),
                first_changed_ms=first,after_first_max_gap_ms=round(max(active),1) if active else None,
                p95_gap_ms=round(sorted(gaps)[ceil(.95*len(gaps))-1],1),
                largest_gap_ms=round(max(gaps),1),over100ms=sum(g>100 for g in gaps)))


def analyze(folder, label, motion_seconds=0):
    data = json.loads(folder.with_suffix('.json').read_text())
    segment = json.loads((folder / (label+'.json')).read_text())
    log = (folder/'window.log').read_text(errors='replace')
    hw = (folder/'hardware.log').read_text(errors='replace')
    if (data['exit'] or 'QEMU_EXIT 0' not in log or 'AOS_WINDOW presented=' not in log
            or re.search(r'Fatal signal|FATAL EXCEPTION|AOS_WINDOW_FAIL|am_anr|rejected=|send_failed=',log+hw)):
        raise ValueError('沒有正常完成遊戲與關機')
    package = re.search(r'GAME_RESULT package:(\S+) versionCode:(\d+)\s+installer=com.android.vending\b',log)
    if not package or ' package='+package[1]+'\n' not in log:
        raise ValueError('未確認 Play 安裝或啟動套件')
    started = data['start_monotonic']
    lo, hi = (segment[k]-started for k in ('start','end'))
    charges = dict(data['qemu_footprint_KiB'])
    samples = [(t,d) for t,d in data['trace'] if lo<=t<=hi and t in charges and 'qemu' in d]
    if (len(samples)<8 or samples[0][0]-lo>1.3 or hi-samples[-1][0]>1.3 or
            any(b[0]-a[0] > 1.5 for a,b in zip(samples,samples[1:]))):
        raise ValueError('主機取樣不完整')
    zero = next(t for t,d in data['trace'] if 'qemu' in d)
    begin,end = lo-zero, hi-zero
    focus = [(float(t),pid,fg) for t,pid,fg in re.findall(
        r'GAME_SAMPLE=([0-9.]+) pid=(\d*) focused=(\d+)',log) if begin <= float(t) < end]
    if (len(focus)<2 or any(not pid or fg!='1' for t,pid,fg in focus) or
            len({pid for t,pid,fg in focus}) != 1 or focus[0][0]-begin>6 or end-focus[-1][0]>6
            or any(not 0<b[0]-a[0]<=6 for a,b in zip(focus,focus[1:]))):
        raise ValueError('無法持續確認遊戲在前景')
    trace = [(int(t)/1e9,int(c),int(w),int(n)) for t,c,w,n in re.findall(
        r'AOS_FRAME_NS=(\d+) copy_us=(\d+) write_us=(\d+) bytes=(\d+)',log)]
    frames = [f for f in trace if begin <= f[0] < end]
    times = [v[0] for v in frames]
    if not frames or times != sorted(set(times)):
        raise ValueError('取樣期間沒有可靠的畫格紀錄')
    t0, t1 = samples[0][0], samples[-1][0]
    def cpu(key):
        # 同一組程序的累計 CPU 秒數差除以實際區間，100% 等於一個核心。
        counter = [d.get(key,[0,0])[1] for t,d in samples]
        if any(a>b for a,b in zip(counter,counter[1:])):
            raise ValueError('程序更新，無法比較 CPU 用量')
        return 100*(counter[-1]-counter[0])/(t1-t0)
    groups = {k:cpu(k) for k in sorted({key for _,d in samples for key in d})}
    actions = segment.get('actions',[])
    gpu = game_gpu(hw, focus[0][1], segment['start'], segment['end'])
    gaps = sorted((b-a)*1000 for a,b in zip([begin]+times,times+[end]))
    return dict(package=package[1],version=int(package[2]),seconds=round(hi-lo,2),
                **(dict(metal=gpu) if gpu else {}),
                **motion(log,begin,end,[f[0] for f in trace],actions,motion_seconds),
                **presentation(folder/'app.log',segment['start'],segment['end']),
                samples=len(samples),foreground_samples=len(focus),actions=len(actions),
                frames=len(times),fps=round(len(times)/(hi-lo),2),
                largest_gap_ms=round(gaps[-1],1),
                p95_gap_ms=round(gaps[ceil(.95*len(gaps))-1],1),
                over100ms=sum(v>100 for v in gaps), **responses(actions),
                cpu_percent=round(sum(groups.values()),1),
                cpu_by_process={k:round(v,1) for k,v in groups.items()},
                qemu_footprint_mib=round(median(charges[t] for t,_ in samples)/1024,1),
                rss_mib=round(median(sum(v[0] for v in d.values()) for _,d in samples)/1024,1),
                write_median_ms=round(median(v[2] for v in frames)/1000,3),
                transfer_mib_s=round(sum(v[3] for v in frames)/(hi-lo)/2**20,2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('label', help='取樣檔名，不含 .json')
    parser.add_argument('folders', type=Path, nargs='+')
    parser.add_argument('--motion-seconds',type=float,default=0,help='每次手勢開始後的固定秒數，另列於全程統計之外')
    args = parser.parse_args()
    for folder in args.folders:
        print(folder.name, json.dumps(analyze(folder,args.label,args.motion_seconds), ensure_ascii=False))
