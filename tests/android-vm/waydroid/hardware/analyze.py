"""從 SurfaceFlinger 的實際呈現時間與 Mac 視窗傳送時間計算畫格間隔。"""
import argparse
import json
import math
from pathlib import Path
import re
from statistics import median


def stats(times, start, end):
    # 每輪 dumpsys 都重複列出最近 128 張。去除重複記錄與尚未完成的 fence。
    ns = sorted(t for t in set(times) if start <= t < end)
    if len(ns) < 2:
        raise ValueError('沒有足夠的畫格時間記錄')
    gaps = sorted((b-a)/1e6 for a,b in zip([start]+ns, ns+[end]))
    return dict(frames=len(ns), fps=round(len(ns)*1e9/(end-start),2),
                p95_ms=round(gaps[math.ceil(.95*len(gaps))-1],2),
                max_ms=round(gaps[-1],2), over100ms=sum(g>100 for g in gaps))


def panel_rates(log, first, last):
    """用主機單調時間核對整個桌面的發布和呈現計數，不將其他視窗的更新計為影片。"""
    samples = [tuple(map(int, row)) for row in re.findall(
        r'AOS_PANEL t_ns=(\d+) published=(\d+) presented=(\d+) failures=(\d+)', log)]
    if not samples:
        return None
    rows = [row for row in samples if first <= row[0]/1e9 <= last]
    if (len(rows) < 2 or rows[0][0]/1e9 > first+1 or rows[-1][0]/1e9 < last-1 or
            any(not 0 < b[0]-a[0] <= 1e9 or any(x > y for x,y in zip(a[1:],b[1:]))
                for a,b in zip(rows,rows[1:]))):
        raise ValueError('Mac 桌面呈現計數中斷或已重設')
    elapsed = (rows[-1][0]-rows[0][0])/1e9
    def rate(i):
        return round((rows[-1][i]-rows[0][i])/elapsed, 2)
    return dict(seconds=round(elapsed,2), published_fps=rate(1), presented_fps=rate(2),
                gpu_failures=rows[-1][3]-rows[0][3])


def playback_memory(report, hw, start, end, size):
    """以主機單調時間對齊解碼器及量測資料，分列整輪峰值與播放區間。"""
    trace = [(t,procs) for t,procs in report['trace'] if 'qemu' in procs]
    if report['exit'] or not trace:
        raise ValueError('主機量測不完整')
    # 首次觀察到 QEMU 和客體開始計時會有偏移，檢查前後相鄰的解碼記錄。
    zero = trace[0][0]
    first, last = zero+start/1e9, zero+end/1e9
    actual = [(int(t)/1e9-report['start_monotonic'],int(n),s) for t,n,s in re.findall(
        r'AOS_VT_SAMPLE t_ns=(\d+) frame=(\d+) size=(\d+x\d+)',hw)]
    samples = [(t,n,s) for t,n,s in actual if first-1.2<=t<=last+1.2]
    if len(samples)<2 or samples[0][0]>first+1 or samples[-1][0]<last-1:
        raise ValueError('實際解碼紀錄未涵蓋播放區間')
    if any(s!=size for t,n,s in samples):
        raise ValueError('播放期間的解碼尺寸不同於 '+size)
    if any(not 0<b[0]-a[0]<=2.5 or b[1]<=a[1] for a,b in zip(samples,samples[1:])):
        raise ValueError('解碼畫格中斷或工作階段已變更')
    fp = dict(report['qemu_footprint_KiB'])
    rows = [(t,p) for t,p in trace if first<=t<=last and t in fp]
    if len(rows)<10 or rows[0][0]>first+1.5 or rows[-1][0]<last-1.5:
        raise ValueError('缺少播放區間的主機取樣')
    def summarize(values):
        return dict(median_mib=round(median(values)/1024,1),peak_mib=round(max(values)/1024,1))
    sent = (samples[-1][1]-samples[0][1])/(samples[-1][0]-samples[0][0])
    return dict(size=size, decoder_samples=len(samples), decoder_fps=round(sent,2), memory_samples=len(rows),
                qemu_rss=summarize([p['qemu'][0] for t,p in rows]),
                combined_rss=summarize([sum(v[0] for v in p.values()) for t,p in rows]),
                qemu_footprint=summarize([fp[t] for t,p in rows]))


def analyze(folder, refresh_cycle=False, size=None):
    mac = (folder/'window-1.log').exists()
    log = (folder/('window-1.log' if mac else 'console.log')).read_text(errors='replace')
    hw = log if mac else (folder/'hardware.log').read_text(errors='replace')
    # Mac 共用主機日誌，先移除插在序列埠行間的音訊計數。
    log = re.sub(r'AOS_AUDIO played=\d+ queued=\d+\n','',log)
    frames = re.compile(r'AOS_FRAME_NS=(\d+)(?: copy_us=(\d+) write_us=(\d+) bytes=(\d+))?\n?')
    timings = frames.findall(log)
    window_ns = [int(row[0]) for row in timings]
    log = frames.sub('', log)
    samples = re.findall(r'^PLAY_SAMPLE=(\d+) ([.\d]+)',log,re.M)
    if ([int(i) for i,_ in samples] != list(range(1,15)) or 'PLAY_DONE' not in log
            or not re.search(r'QEMU_EXIT[ =]0\b',log) or 'rejected=' in hw):
        raise ValueError('缺少完整取樣或正常關機紀錄')
    start,end = (round(float(samples[i][1])*1e9) for i in (0,-1))
    if end-start<24e9:
        raise ValueError('取樣時間太短')
    layers = re.findall(r'^PLAY_LAYER=([^\n]+)\n(.*?)^PLAY_END_LAYER',log,re.M|re.S)
    if len(layers)!=len(samples) or len({name for name,_ in layers})!=1:
        raise ValueError('取樣期間目標圖層更換')
    stamps = [int(t) for _,text in layers for t in re.findall(r'^\d+\s+(\d+)\s+\d+$',text,re.M)]
    name = re.sub(r'^RequestedLayerState\{(.*#\d+)[ }].*', r'\1', layers[0][0])
    data = dict(seconds=round((end-start)/1e9,2), layer=name)
    # SurfaceFlinger 第一行為更新週期，和實際呈現時間分開統計。
    periods = [int(m[1]) for _,text in layers if (m:=re.match(r'^(\d+)\n',text))]
    if periods:
        data['period_ns'] = {str(p):periods.count(p) for p in sorted(set(periods))}
    changes = list(re.finditer(r'AOS_WINDOW min_refresh_rate=(\d+(?:\.\d+)?)',log))
    if changes:
        data['minimum_hz'] = [float(m[1]) for m in changes]
    paused = re.search(r'PLAY_PAUSE_BEGIN\n(.*?)^PLAY_DONE',log,re.M|re.S)
    if paused:
        value = re.search(r'^AOS_PAUSED_REFRESH=(\d+(?:\.\d+)?)$',paused[1],re.M)
        if not value or not re.search(r'state=PlaybackState \{state=(?:2,|PAUSED\(2\))',paused[1]):
            raise ValueError('未取得暫停狀態或最低更新率')
        data['paused_minimum_hz'] = float(value[1])
    if refresh_cycle:
        if (not mac or not changes or len(changes)%2 or 'AOS_WINDOW refresh' in log
                or changes[-1].start()>=log.index('QEMU_EXIT')):
            raise ValueError('未確認視窗的更新率調整與還原')
        pairs = list(zip(changes[::2],changes[1::2]))
        if (any(float(high[1])<=float(low[1]) for high,low in pairs)
                or not any(high.start()<log.index('PLAY_SAMPLE=1 ') and low.start()>log.index('PLAY_SAMPLE=14 ')
                           for high,low in pairs)):
            raise ValueError('播放取樣未被完整的更新率調整區間涵蓋')
        if len(periods)!=len(samples) or any(p<=0 or abs(1e9/p-float(changes[0][1]))>.1 for p in periods):
            raise ValueError('未確認播放期間的實際更新週期')
        if 'PLAY_PAUSE_BEGIN' in log and (not paused or not paused.start()<changes[-1].start()<paused.end()
                                         or data['paused_minimum_hz']!=data['minimum_hz'][-1]):
            raise ValueError('未確認暫停時已還原更新率')
    # API 36 的部分組態只提供圖層統計。保留原始統計期間，避免把總幀數套到較短的取樣區間。
    totals = re.search(r'^layerName = '+re.escape(name)+
                       r'\ntotalFrames = (\d+)\ndroppedFrames = (\d+)\naverageFPS = ([\d.]+)', log, re.M)
    if totals:
        data['timestats'] = dict(frames=int(totals[1]), dropped=int(totals[2]), fps=float(totals[3]))
    if stamps:
        data['surface'] = stats(stamps,start,end)
    elif not totals or int(totals[1]) < 24 or 'SurfaceView' not in name:
        raise ValueError('沒有對應影片圖層的時間或播放統計')
    if mac:
        if len(window_ns) < 24:
            raise ValueError('Mac 視窗未收到足夠的畫格')
        data['window']=stats(window_ns,start,end)
        # 僅以完整秒比較持續送幀能力，略過尾端的不足一秒。重複紀錄只算一次。
        seconds = [0] * ((end-start)//10**9)
        for t in set(window_ns):
            index = (t-start)//10**9
            if 0 <= index < len(seconds):
                seconds[index] += 1
        data['window']['full_seconds'] = seconds
        # 舊版僅有時間戳記。只對取樣期間完整記錄的送幀計算成本。
        costs = {int(t):(int(c),int(w),int(n)) for t,c,w,n in timings if c and start<=int(t)<end}
        if costs and len(costs)==data['window']['frames']:
            copy, write, sizes = zip(*costs.values())
            def duration(us):
                return dict(median_ms=round(median(us)/1000,3),
                            p95_ms=round(sorted(us)[math.ceil(.95*len(us))-1]/1000,3))
            # 計算兩個異動畫格之間，尚未進入下一次成功取幀的時間。
            # 其中也可能包含無變動的畫面、回呼等待或執行緒排程。
            stamps = sorted(costs)
            between = [max(0, (b-a)/1000 - costs[b][0] - costs[b][1])
                       for a,b in zip(stamps, stamps[1:])]
            data['transfer'] = dict(copy=duration(copy), write=duration(write),
                                    between_frames=duration(between),
                                    mib_s=round(sum(sizes)*1e9/(end-start)/2**20,2))
        if data['window']['frames'] < 24:
            raise ValueError('播放取樣期間未持續傳送畫格至 Mac 視窗')
    data['decoder']=re.findall(r'AOS_VT codec=(\w+) hw=1 size=(\d+x\d+)',hw)
    data['decoded_session']=sum(map(int,re.findall(r'AOS_VT codec=\w+ decoded=(\d+)',hw)))
    data['audio']=len(re.findall(r'AOS_AUDIO played=\d+',hw))
    data['playing']=len(re.findall(r'state=PlaybackState \{state=(?:3|PLAYING\(3\)),',log))
    if not data['decoder'] or data['decoded_session']<24 or not data['audio'] or not data['playing']:
        raise ValueError('無法確認影音播放')
    if size:
        if size not in (s for codec,s in data['decoder']):
            raise ValueError('沒有指定尺寸的硬體解碼工作階段')
        report=json.loads((folder.parent/(folder.name+'.json')).read_text())
        data['playback']=playback_memory(report,hw,start,end,size)
        if mac and (folder/'app.log').exists():
            zero = report['start_monotonic'] + next(t for t,p in report['trace'] if 'qemu' in p)
            panel = panel_rates((folder/'app.log').read_text(errors='replace'), zero+start/1e9, zero+end/1e9)
            if panel:
                data['panel'] = panel
        if data['playing']!=len(samples) or len(re.findall(r'state=PlaybackState \{state=',log.split('PLAY_PAUSE_BEGIN')[0]))!=len(samples):
            raise ValueError('未確認所有取樣點均在播放')
    return data


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--refresh-cycle',action='store_true',help='要求播放取樣與更新率提高及還原紀錄相符')
    parser.add_argument('--size',help='核對播放區間的硬體解碼尺寸及主機記憶體，例如 1920x1080')
    parser.add_argument('folders',type=Path,nargs='+')
    args=parser.parse_args()
    for folder in args.folders:
        result=analyze(folder,args.refresh_cycle,args.size)
        print(folder.name, json.dumps(result,ensure_ascii=False))
