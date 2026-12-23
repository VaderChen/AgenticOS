"""彙整實際的記憶體額度與 GLES 回傳量，避免以送出的請求代替結果。"""
import argparse
import json
from pathlib import Path
import re
from statistics import median


def host_samples(log, report):
    """依 QEMU 首次取樣對齊控制器的相對時間，分列 RSS 和實體用量。"""
    fp = dict(report.get('qemu_footprint_KiB', []))
    samples = [(t, procs['qemu'][0], fp[t]) for t, procs in report['trace']
               if 'qemu' in procs and t in fp]
    if not samples or report['exit'] != 0:
        raise ValueError('缺少 QEMU 實體用量或量測未完成')
    start = samples[0][0]
    result = []
    for m in re.finditer(r'AOS_RAM actual=(\d+) target=(\d+) [^\n]*?\bt=(\d+)\b', log):
        actual, target, seconds = map(int, m.groups())
        if result and actual == target == result[-1]['actual_mib']:
            continue
        # 暫時缺少樣本時不能將主機用量視為零，亦不沿用較早的取樣。
        near = [(rss, charge) for t, rss, charge in samples if abs(t-start-seconds) <= 1]
        if len(near) < 2:
            continue
        result.append(dict(t=seconds, actual_mib=actual, target_mib=target,
                           rss_mib=round(median(x for x, _ in near)/1024, 1),
                           footprint_mib=round(median(x for _, x in near)/1024, 1)))
    if not result:
        raise ValueError('無法將主機取樣與額度對齊')
    return result


def analyze(folder, require_cycle=False, footprint=False):
    mac = (folder/'window-1.log').is_file()
    console = (folder/('window-1.log' if mac else 'console.log')).read_text(errors='replace')
    hw = console if mac else (folder/'hardware.log').read_text(errors='replace')
    if not re.search(r'QEMU_EXIT[ =]0\b', console):
        raise ValueError('QEMU 未正常結束')
    rows = re.findall(r'AOS_PRESENT lane=\w+ frames=(\d+) packed=(\d+) raw=(\d+) wire=(\d+)', hw)
    values = [tuple(map(int, row)) for row in rows]
    if not values or any(not (0 <= n <= f and 0 < w <= r) for f,n,r,w in values):
        raise ValueError('畫面統計遺漏或長度錯誤')
    frames, packed, raw, wire = map(sum, zip(*values))
    if not packed or wire >= raw:
        raise ValueError('未驗證到無損壓縮傳輸')
    result = dict(frames=frames, packed=packed, raw=raw, wire=wire,
                  saved_percent=round(100*(raw-wire)/raw,2))
    records = re.findall(r'AOS_RAM actual=(\d+) target=(\d+) available=-?\d+ reason=(\w+)', hw)
    sequence = []
    for current, target, reason in records:
        if int(current) and (not sequence or int(current) != sequence[-1]):
            sequence.append(int(current))
    result['actual_mib'] = sequence
    if require_cycle:
        # 開始後必須同時看到回收請求、實際縮減、歸還請求、實際恢復。
        state = 0
        for current, target, reason in records:
            current, target = int(current), int(target)
            if state == 0 and reason == 'reclaim' and target < current:
                high, low, state = current, target, 1
            elif state == 1 and 0 < current <= low:
                state = 2
            if state == 2 and target >= high and reason in ('pressure','deflate','stale','invalid'):
                state = 3
            if state == 3 and current >= high:
                state = 4
                break
        if state != 4:
            raise ValueError('未觀察到完整回收與歸還循環')
    if footprint:
        path = folder.parent/(folder.name+'.json')
        result['host_samples'] = host_samples(hw, json.loads(path.read_text()))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cycle', action='store_true', help='確認動態回收與歸還')
    parser.add_argument('--footprint', action='store_true', help='對照相鄰的 measure.py 量測檔')
    parser.add_argument('folders', type=Path, nargs='+')
    args = parser.parse_args()
    for folder in args.folders:
        print(folder.name, json.dumps(analyze(folder, args.cycle, args.footprint)))
