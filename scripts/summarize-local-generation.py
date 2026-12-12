#!/usr/bin/env python3
"""從同輪實測統計重建首頁比較資料，輸出至標準輸出。"""
import argparse
import csv
import math
from statistics import median
from pathlib import Path
import sys

HEADER = "顯示卡 模型 思考模式或生圖版本 輪次 設定 單位 基準值 實測值 生成速度增益百分比 基準整題秒數 實測整題秒數 整題速度增益百分比 來源".split()
DEVICES = {"nv": "RTX 4060 Ti", "amd": "Radeon 8060S"}
MODELS = {"qwen": ("Qwen4 35B A3B", "low"), "ink": ("Inkling 2 Mini", "medium")}


def read(path):
    with path.open(encoding="utf-8-sig", newline="") as source:
        return list(csv.DictReader(source))


def unique(rows, **keys):
    matches = [r for r in rows if all(r[k] == v for k, v in keys.items())]
    if len(matches) != 1:
        raise ValueError(f"需要唯一的測量值，找到 {len(matches)} 筆 {keys}")
    return matches[0]


def measurements(root, device, model):
    if device == "nv":
        path = root / "matched-engine-summary.csv"
        data = [r for r in read(path) if r["平台"] == device and r["模型"] == model]
        base = unique(data, 引擎="llama.cpp")
        profiles = ("Strata-root", "Strata-base", "Reverse-root", "Reverse-base") if model == "qwen" else ("Strata",)
        for profile in profiles:
            yield path.name, profile, base, unique(data, 引擎=profile)
    else:
        for group in (("qverify",) if model == "qwen" else ("icache", "mix")):
            path = root / f"matched-{group}-summary.csv"
            data = [r for r in read(path) if r["平台"] == device]
            if not any(r["設定"] != "base" for r in data):
                raise ValueError(f"{path} 缺少候選配置")
            for candidate in data:
                if candidate["設定"] == "base":
                    continue
                run = candidate["輪次"]
                unique(data, 輪次=run, 設定=candidate["設定"])
                yield path.name, candidate["設定"], unique(data, 輪次=run, 設定="base"), candidate


def phase_rows(root, device):
    source = "matched-phases-summary.csv"
    samples = read(root / "matched-phases.csv")
    summaries = read(root / source)
    for group in summaries:
        label = group["設定"]
        if group["平台"] != device or label.endswith("-base") or group["有效性"] != "有效":
            continue
        run, model, variant = label.split("-")
        name, effort = MODELS[model]
        unique(summaries, 平台=device, 設定=label)
        rows = [unique(samples, 平台=device, 設定=label, 題號=str(i)) for i in range(7)]
        if any(r["基本通過"] != "True" or r["思考模式"] != effort for r in rows):
            raise ValueError(f"{label} 基本檢查或思考模式不符")
        scored = rows[1:6]
        for r in scored:
            if not 0 <= float(r["首段思考秒數"]) <= float(r["末段思考秒數"]) <= float(r["整題秒數"]):
                raise ValueError(f"{label} 思考串流計時不完整")
        yield [DEVICES[device], name, effort, run, variant, "tokens/秒",
               round(median(float(r["基準生成token每秒"]) for r in scored), 4),
               group["生成token每秒"], group["生成增益百分比"],
               round(median(float(r["基準整題秒數"]) for r in scored), 4),
               group["整題秒數"], group["整題速度增益百分比"], source]


def text_rows(root, device):
    for model, (name, effort) in MODELS.items():
        for source, profile, base, sample in measurements(root, device, model):
            for row in (base, sample):
                if row.get("題數", row.get("基本檢查通過")) != "5":
                    raise ValueError(f"{source} 未完成五題")
            yield [DEVICES[device], name, effort, sample.get("輪次", "跨引擎"), profile, "tokens/秒",
                   base["生成token每秒"], sample["生成token每秒"], sample["生成增益百分比"],
                   base["整題秒數"], sample["整題秒數"], sample["整題速度增益百分比"], source]
    yield from phase_rows(root, device)


def image_rows(root, device):
    source, run, engine = (("cuda-int8.csv", "fastcheck", "INT8") if device == "nv"
                           else ("rocm-fast.csv", "rocfast", "ROCm EasyCache"))
    data = [r for r in read(root / source) if r["輪次"] == run]
    for suffix, edition in (("", "原版 512×512"), ("-alt", "越獄版 512×512"), ("-large", "原版 1024×1024")):
        for key, name in (("image", "Qwen-Image 2.1 Turbo"), ("z-image", "Z-Image Turbo")):
            for warm, stage in (("False", "首張"), ("True", "第二張")):
                fast = unique(data, 版本=key+suffix, 設定="fast", 已暖機=warm)
                base = unique(data, 版本=key+suffix, 設定="cli", 種子=fast["種子"])
                before, after = base["整張秒數"], fast["整張秒數"]
                gain = fast["速度增益百分比"]
                if float(after) <= 0 or not math.isclose((float(before)/float(after)-1)*100, float(gain), abs_tol=.02):
                    raise ValueError(f"{source} 的計時與增益不符")
                yield [DEVICES[device], name, edition, stage, engine, "秒", before, after, gain, "", "", "", source]


def summarize(root):
    for device in DEVICES:
        for row in (*text_rows(root, device), *image_rows(root, device)):
            for i in range(6, 12 if row[5] == "tokens/秒" else 9):
                value = float(row[i])
                if not math.isfinite(value) or (i not in (8, 11) and value <= 0):
                    raise ValueError(f"{row[-1]} 的{HEADER[i]}無效")
            yield row


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="存放各輪測試 CSV 的資料夾")
    rows = list(summarize(parser.parse_args().directory))
    sys.stdout.write("\ufeff")
    csv.writer(sys.stdout, lineterminator="\n").writerows([HEADER, *rows])
