#!/usr/bin/env python3
"""逐級量測本機推論服務的實際輸入、冷預填、生成和三點檢索。"""
import argparse
import hashlib
import json
import os
import re
import secrets
import time
import urllib.request
from pathlib import Path

STAGES = (512, 1024, 2048, 4096, 16384, 65536, 131072, 262144, 524288)
OUTPUT_ROOM = 512
# 重複的是背景資料，檢索碼和每一級的開頭均獨立產生。
BLOCK = "".join(f"Parcel {n} contains {('rice', 'oats', 'wheat')[n % 3]}.\n" for n in range(1, 65))


def messages(tag, codes, blocks, padding):
    middle, odd = divmod(blocks, 2)
    lines = BLOCK.splitlines(keepends=True)
    left = "".join(lines[:len(lines) // 2]) if odd else ""
    right = "".join(lines[len(lines) // 2:]) if odd else ""
    content = (f"{tag} Warehouse audit. The seal at ENTRY is {codes[0]}.\n" +
               BLOCK * middle + left + " x" * (padding // 2) +
               f"\nThe seal at MIDPOINT is {codes[1]}.\n" +
               right + BLOCK * middle + " x" * (padding - padding // 2) +
               f"\nThe seal at EXIT is {codes[2]}.\n"
               "Reply with the ENTRY, MIDPOINT and EXIT seal codes in that order, separated by spaces. "
               "Give only the three codes.")
    return [{"role": "user", "content": content}]


def run(args):
    endpoint = f"http://127.0.0.1:{args.port}"
    headers = {"Content-Type": "application/json"}
    if args.key_file:
        headers["Authorization"] = "Bearer " + args.key_file.read_text().strip()
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def post(path, data):
        request = urllib.request.Request(endpoint + path, json.dumps(data).encode(), headers)
        with client.open(request, timeout=args.timeout) as response:
            return json.load(response)

    def count(msg):
        return post("/v1/messages/count_tokens", {"model": args.model, "messages": msg})["input_tokens"]

    def prepare(stage, tag, codes, delta):
        target = min(stage, args.capacity - OUTPUT_ROOM)
        desired = target - delta
        base = count(messages(tag, codes, 0, 0))
        unit = count(messages(tag, codes, 1, 0)) - base
        if unit <= 0 or desired < base:
            raise ValueError("可用輸入空間不足，或分詞計數無效")
        blocks = max(0, (desired - base) // unit - 1)
        padding = 0
        for _ in range(6):
            msg = messages(tag, codes, blocks, padding)
            measured = count(msg)
            if measured == desired:
                return msg, target, measured
            padding += desired - measured
            if padding < 0:
                if blocks == 0:
                    break
                blocks -= 1
                padding = 0
        raise ValueError("無法校準至指定輸入長度")

    fingerprint = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    identity = {"model": args.model, "profile": args.profile, "capacity": args.capacity,
                "harness": fingerprint}
    records = [json.loads(s) for s in args.output.read_text().splitlines()] if args.output.exists() else []
    completed = 0
    delta = 0
    for row in records:
        if any(row.get(k) != v for k, v in identity.items()):
            raise ValueError("結果檔的模型、設定或測試版本不同")
        if completed >= len(STAGES) or row["stage"] != STAGES[completed]:
            raise ValueError("結果檔的級距順序不符")
        if row["pass"]:
            completed += 1
            delta = row["input"] - row["counted"]
    for stage in STAGES[completed:]:
        if stage > args.capacity:
            raise ValueError(f"引擎容量 {args.capacity} 小於下一級 {stage}")
        tag = secrets.token_hex(8)
        codes = [secrets.token_hex(3).upper() for _ in range(3)]
        row = dict(identity, stage=stage, nonce=tag)
        try:
            msg, target, measured = prepare(stage, tag, codes, delta)
            start = time.monotonic()
            result = post("/v1/chat/completions", {"model": args.model, "messages": msg,
                          "temperature": 0, "max_tokens": OUTPUT_ROOM, "stream": False})
            seconds = time.monotonic() - start
            usage, timings, choice = result["usage"], result["timings"], result["choices"][0]
            cached = usage.get("prompt_tokens_details", {}).get("cached_tokens", timings.get("cache_n"))
            answer = choice["message"].get("content") or ""
            correct = re.findall(r"\b[0-9A-Fa-f]{6}\b", answer.upper()) == codes
            row.update(target=target, counted=measured, input=usage["prompt_tokens"], cached=cached,
                       output=usage["completion_tokens"], finish=choice["finish_reason"], correct=correct,
                       pp=timings["prompt_per_second"], tg=timings["predicted_per_second"],
                       seconds=round(seconds, 2))
            row["pass"] = (abs(row["input"] - target) <= 8 and cached == 0 and correct and
                           row["finish"] == "stop" and row["pp"] > 0 and row["tg"] > 0)
        except Exception as exc:
            row.update(error=f"{type(exc).__name__}: {exc}")
            row["pass"] = False
        with args.output.open("a") as out:
            out.write(json.dumps(row, ensure_ascii=False) + "\n")
            out.flush()
            os.fsync(out.fileno())
        print(json.dumps(row, ensure_ascii=False), flush=True)
        if not row["pass"]:
            return 1
        delta = row["input"] - row["counted"]
    return 0


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", type=int, required=True)
    p.add_argument("--model", required=True)
    p.add_argument("--profile", required=True, help="可識別站台和引擎配置的名稱")
    p.add_argument("--capacity", type=int, default=524288)
    p.add_argument("--key-file", type=Path)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--timeout", type=int, default=10800)
    raise SystemExit(run(p.parse_args()))
