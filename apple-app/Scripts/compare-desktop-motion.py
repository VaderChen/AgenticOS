"""比對 desktop-motion-smoke.py 同一台 Mac 的多輪原版及新版測試。"""
import argparse
import json
from pathlib import Path
from statistics import median


def read_run(folder):
    result = json.loads((folder / 'result.json').read_text())
    report = json.loads((folder / 'waydroid-a.json').read_text())
    if not report.get('success') or result['events'] < 590 or result['presented_fps'] < 55:
        raise ValueError(f'未完成 1080p 拖曳測試 {folder}')
    for phase in ('idle', 'drag', 'rest'):
        # 保留四捨五入前的 CPU 數值，避免低負載的微小差別影響門檻判定。
        rows = json.loads((folder / f'{phase}.json').read_text())
        if len(rows) < 25:
            raise ValueError(f'{folder} 的 {phase} 取樣不足')
        rows = rows[10:-4]
        elapsed = rows[-1][0] - rows[0][0]
        cpu = 100 * (rows[-1][1] - rows[0][1]) / elapsed
        footprint = median(r[2] for r in rows)
        if cpu <= 0 or footprint <= 0 or round(cpu, 1) != result[phase]['cpu_percent'] or \
                round(footprint, 1) != result[phase]['footprint_mib']:
            raise ValueError(f'{folder} 的 {phase} 原始取樣與結果不符')
        result[phase] = dict(cpu_percent=cpu, footprint_mib=footprint)
    return result


def compare(before, after):
    if len(before) != len(after) or len(before) < 3 or len(set(before + after)) != 2 * len(before):
        raise ValueError('原版和新版應各提供相同輪數，至少三輪且資料夾不可重複')
    groups = [[read_run(d) for d in folders] for folders in (before, after)]
    summary = {'rounds': len(before), 'passed': True}
    for phase in ('idle', 'drag', 'rest'):
        summary[phase] = {}
        for key in ('cpu_percent', 'footprint_mib'):
            old, new = [median(r[phase][key] for r in group) for group in groups]
            summary[phase][key] = dict(before=round(old, 3), after=round(new, 3),
                                       reduction_percent=round(100 * (1-new/old), 2))
            summary['passed'] &= new < old * 0.70
    summary['fps'] = [median(r['presented_fps'] for r in group) for group in groups]
    return summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', type=Path, required=True, nargs='+')
    parser.add_argument('--after', type=Path, required=True, nargs='+')
    args = parser.parse_args()
    stats = compare(args.before, args.after)
    print(json.dumps(stats, indent=2))
    if not stats['passed']:
        raise SystemExit('仍有階段的 CPU 或實體記憶體用量達原版的 70% 以上')
