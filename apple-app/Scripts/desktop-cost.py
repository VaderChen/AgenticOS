"""分析 iPad 桌面量測程式的日誌。可一次輸入對照組及多個實驗組。

使用 python3 Scripts/desktop-cost.py control.log candidate.log
輸入需含 RANGE、STATS 和 DISPLAY HOT slices。HOT op 為選用的系統呼叫計時。
CPU 百分比以一個核心為 100%。系統呼叫已包含在桌面執行時間內。
"""
import argparse
from collections import Counter
import json
from pathlib import Path


def analyze(lines):
    ranges, stats, markers, slices, calls = {}, {}, {}, {}, {}
    passed = False
    for line in lines:
        fields = line.split()
        if not fields:
            continue
        if fields[0] == "AOS_DESK_PASS":
            passed = True
        elif fields[0] == "GEOMETRY_MISMATCH":
            raise ValueError("視窗幾何檢查失敗")
        elif fields[0] == "RANGE":
            _, phase, start, stop = fields
            if phase in ranges:
                raise ValueError("每份日誌只能包含一次測試")
            ranges[phase] = float(start), float(stop)
        elif fields[0] == "STATS":
            _, phase, duration, cpu, _, unique = fields
            stats[phase] = float(duration), float(cpu), int(unique)
        elif fields[0] == "MARKER":
            markers[fields[1]] = int(fields[3])
        elif fields[:3] == ["DISPLAY", "HOT", "slices"]:
            slices[float(fields[3])] = tuple(map(int, fields[4:10]))
        elif fields[:3] == ["DISPLAY", "HOT", "op"]:
            _, _, _, stamp, number, arg, name, _, total, _ = fields
            key = f"{name}({number})"
            if number == "29":
                key += f" {int(arg) & 0xffffffff:#x}"
            calls.setdefault(float(stamp), Counter())[key] += int(total)
    if not passed or not ranges or ranges.keys() != stats.keys():
        raise ValueError("缺少成功標記或階段資料")
    result = {}
    for phase, (start, stop) in ranges.items():
        duration, cpu, unique = stats[phase]
        times = sorted(t for t in slices if start < t < stop)
        if len(times) < 2 or duration <= 0 or abs(stop - start - duration) > 0.001:
            raise ValueError(f"{phase} 的取樣不足或時段不符")
        # 第一筆涵蓋階段開始前的工作，僅用來界定起點。
        span = times[-1] - times[0]
        cost = Counter()
        elapsed = late = 0
        for stamp in times[1:]:
            _, ns, _, _, over4, _ = slices[stamp]
            elapsed += ns
            late += over4
            if stamp in calls:
                cost.update(calls[stamp])
        row = result[phase] = {
            "App CPU %": round(cpu * 100 / duration, 3),
            "相異畫格 FPS": round(unique / duration, 3),
            "桌面執行 CPU %": round(elapsed / span / 1e7, 3),
            "每秒超過 4 ms 的時間片": round(late / span, 3),
        }
        if phase in markers:
            row["相異位置"] = markers[phase]
        if cost:
            row["系統呼叫 CPU %"] = round(sum(cost.values()) / span / 1e7, 3)
            row["呼叫 CPU % 排名"] = {k: round(v / span / 1e7, 3) for k, v in cost.most_common()}
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    reports = {}
    for path in args.logs:
        with path.open(encoding="utf-8") as stream:
            report = analyze(stream)
        if reports:
            baseline = next(iter(reports.values()))
            if report.keys() != baseline.keys():
                parser.error(f"{path} 的測試階段與對照組不符")
            for phase, row in report.items():
                ref = baseline[phase]
                row["相對首組差值"] = {key: round(row[key] - ref[key], 3)
                                    for key in ("App CPU %", "相異畫格 FPS", "每秒超過 4 ms 的時間片")}
        reports[str(path)] = report
    print(json.dumps(reports, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
