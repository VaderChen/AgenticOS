#!/usr/bin/env python3
"""彙整單題派送測試 CSV，僅比較同檔、同輪、同平台與同輸入的設定。"""
import argparse
import csv
import math
import re
import sys
from collections import defaultdict
from pathlib import Path
from statistics import median


MATCH_FIELDS = ("思考模式", "思考預算", "輸出上限", "模型檔", "模板SHA256", "暖機提示SHA256", "請求SHA256")


def summarize(path, *, require_matched=False):
    reference = {}
    groups = defaultdict(lambda: defaultdict(dict))
    with path.open(encoding="utf-8-sig", newline="") as source:
        reader = csv.DictReader(source)
        headers = set(reader.fieldnames or ())
        matched = require_matched or bool(headers.intersection(MATCH_FIELDS))
        if matched and not headers.issuperset(MATCH_FIELDS):
            raise ValueError(f"{path} 缺少思考模式或請求比對欄位")
        for row in reader:
            series, variant = row["設定"].rsplit("-", 1)
            case = int(row["題號"])
            if case == 0:
                continue
            if "基本檢查通過" in headers and row["基本檢查通過"] != "True":
                raise ValueError(f"{series} 第 {case} 題未通過基本檢查")
            if matched:
                # 同一輪跨平台也要使用同一份題目、模板及思考設定。
                paired = reference.setdefault((series, case), row)
                for field in MATCH_FIELDS:
                    if row[field] != paired[field]:
                        raise ValueError(f"{series} 第 {case} 題的{field}不一致")
            cases = groups[row["平台"], series][variant]
            if case in cases:
                raise ValueError(f"{path} 重複題號 {row['設定']} {case}")
            cases[case] = row
    for (platform, series), variants in groups.items():
        baseline = variants.get("base")
        if not baseline:
            raise ValueError(f"{path} 缺少 {platform} {series} 基準")
        for variant, cases in variants.items():
            if cases.keys() != baseline.keys():
                raise ValueError(f"{variant} 題目不完整")
            # 引擎可能在草稿載入失敗後繼續回覆。短答可以沒有草稿，整組須有實際證據。
            modes = {r.get("要求草稿") or "" for r in cases.values()}
            if len(modes) != 1 or not modes <= {"", "是", "否"}:
                raise ValueError(f"{variant} 草稿設定不一致")
            if modes == {"是"}:
                proposed = 0
                for r in cases.values():
                    count = int(r.get("草稿token") or 0)
                    accepted = int(r.get("接受token") or 0)
                    if not 0 <= accepted <= count:
                        raise ValueError(f"{variant} 草稿計數異常")
                    proposed += count
                if not proposed:
                    raise ValueError(f"{variant} 未觀察到草稿，請檢查引擎是否已停用草稿")
            rates, times, decode, overall = [], [], [], []
            same = 0
            for case, row in cases.items():
                ref = baseline[case]
                if matched:
                    if row["思考模式"] not in {"none", "minimal", "low", "medium", "high", "xhigh", "max"}:
                        raise ValueError(f"{variant} 第 {case} 題的思考模式無法辨識")
                    if row["思考模式"] != "none" and row.get("思考串流") != "是":
                        raise ValueError(f"{variant} 第 {case} 題缺少思考串流證據")
                    for field in MATCH_FIELDS:
                        value = row[field]
                        if not value or not value.strip():
                            raise ValueError(f"{variant} 第 {case} 題的{field}缺漏或不一致")
                        if field.endswith("SHA256") and not re.fullmatch("[0-9a-f]{64}", value):
                            raise ValueError(f"{variant} 第 {case} 題的{field}格式不符")
                if ref["輸入token"] != row["輸入token"] or row["結束原因"] != "stop":
                    raise ValueError(f"{variant} 第 {case} 題無法配對或未正常結束")
                rate, elapsed = float(row["生成token每秒"]), float(row["整題秒數"])
                if not all(math.isfinite(x) and x > 0 for x in (rate, elapsed)):
                    raise ValueError(f"{variant} 第 {case} 題計時無效")
                rates.append(rate)
                times.append(elapsed)
                decode.append(rate / float(ref["生成token每秒"]))
                overall.append(float(ref["整題秒數"]) / elapsed)
                same += row["答案SHA256"] == ref["答案SHA256"]
            yield [platform, series, variant, len(cases), same,
                   round(median(rates), 2), round((median(decode) - 1) * 100, 2),
                   round(median(times), 3), round((median(overall) - 1) * 100, 2),
                   sum(x >= 1.3 for x in decode), sum(x >= 1.3 for x in overall)]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path)
    parser.add_argument("--require-matched", action="store_true", help="拒絕缺少思考模式或請求比對欄位的舊紀錄")
    args = parser.parse_args()
    results = [row for path in args.files for row in summarize(path, require_matched=args.require_matched)]
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow("平台 輪次 設定 題數 答案相同 生成token每秒 生成增益百分比 整題秒數 整題速度增益百分比 生成達三成題數 整題達三成題數".split())
    writer.writerows(results)
