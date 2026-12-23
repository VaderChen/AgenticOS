"""在 Mac 比較兩版 agenticos-apple-tools 的十萬筆排名。標準輸出為 CSV，中位數印到標準錯誤。"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
import time


def measure(binary, folder, offset):
    command = ["/usr/bin/time", "-l", binary, "--storage-report", "--footprint", folder,
               "--sort", "logical", "--offset", str(offset), "--limit", "32"]
    start = time.perf_counter_ns()
    result = subprocess.run(command, capture_output=True, check=True, timeout=90)
    ms = (time.perf_counter_ns() - start) / 1_000_000
    peak = re.search(rb"(\d+)\s+peak memory footprint", result.stderr)
    if not peak:
        raise RuntimeError("無法讀取 macOS 的程序記憶體峰值")
    return round(ms, 3), int(peak[1]), result.stdout


def compare(folder, old, new, rounds):
    # 使用大量同分檔名與不同長度的稀疏檔，量測目錄掃描和分頁，不要求大量資料寫入。
    for i in range(100_000):
        name = f"results-{(i * 83333) % 100000:05d}-benchmark-set-{i % 38:02d}.csv"
        with (folder / name).open("xb") as stream:
            if i % 4 == 0:
                stream.truncate(i % 1003 + 20)
    out = csv.writer(sys.stdout)
    out.writerow(["輪次", "起點", "版本", "耗時毫秒", "程序峰值位元組", "回覆SHA256"])
    samples = {}
    positions = [0, 49984, 99000, 99968]
    versions = [("原版", old), ("新版", new)]
    for turn in range(rounds + 1):
        for offset in positions if turn % 2 else reversed(positions):
            previous = None
            for label, binary in versions if turn % 2 else reversed(versions):
                ms, peak, data = measure(binary, folder, offset)
                result = json.loads(data)
                if (result["summary"]["files"] != 100_000 or result["offset"] != offset
                        or len(result["items"]) != 32 or (previous is not None and previous != data)):
                    raise AssertionError(f"起點 {offset} 的分頁結果、順序或筆數不符")
                previous = data
                if turn:
                    out.writerow([turn, offset, label, ms, peak, hashlib.sha256(data).hexdigest()])
                    samples.setdefault((offset, label), []).append((ms, peak))
    for pos in positions:
        for name, _ in versions:
            ms, peak = map(statistics.median, zip(*samples[pos, name]))
            print(f"起點 {pos}　{name}　{ms:.3f} 毫秒　{peak:,} 位元組", file=sys.stderr)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("old", type=Path, help="修改前的工具執行檔")
    parser.add_argument("new", type=Path, help="修改後的工具執行檔")
    parser.add_argument("--rounds", type=int, default=9, help="暖機後的交替量測次數")
    args = parser.parse_args()
    if sys.platform != "darwin" or args.rounds < 1:
        parser.error("請在 Mac 執行，至少量測一輪")
    with tempfile.TemporaryDirectory(prefix="agenticos-footprint-") as temp:
        compare(Path(temp), args.old.resolve(strict=True), args.new.resolve(strict=True), args.rounds)
