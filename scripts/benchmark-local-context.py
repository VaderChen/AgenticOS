#!/usr/bin/env python3
"""逐級量測本機推論服務的實際輸入、冷預填、生成和三點檢索。"""
import argparse
import fcntl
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


def stage_keys(seed, stage):
    if seed is None:
        return secrets.token_hex(8), [secrets.token_hex(3).upper() for _ in range(3)]
    digest = hashlib.sha256(f"{stage}\0{seed}".encode("utf-8")).hexdigest()
    return digest[:16], [digest[offset:offset + 6].upper() for offset in (16, 22, 28)]


def passed(row, engine):
    return (row["input"] == row["stage"] and row["cached"] == 0 and row["correct"] is True
            and row["finish"] == "stop" and row["pp"] > 0 and row["tg"] > 0
            and (engine != "llama.cpp" or row.get("processed") == row["stage"]))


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
    with args.output.open("a+") as result_file:
        try:
            fcntl.flock(result_file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise SystemExit("另一個測試正在寫入相同結果檔") from None
        return measure(args, result_file)


def measure(args, result_file):
    engine = getattr(args, "engine", "strata")
    seed = getattr(args, "seed", None)
    direct = getattr(args, "direct_answer", False)
    if engine == "llama.cpp" and args.cold_reload:
        raise ValueError("llama.cpp 的冷讀使用 cache_prompt=false，請省略 --cold-reload")
    endpoint = f"http://127.0.0.1:{args.port}"
    headers = {"Content-Type": "application/json"}
    if args.key_file:
        headers["Authorization"] = "Bearer " + args.key_file.read_text().strip()
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    chat_settings = {}
    count_settings = {}
    if direct:
        chat_settings = {
            "reasoning_effort": "none",
            "chat_template_kwargs": {"reasoning_effort": "none", "enable_thinking": False},
        }
        if engine == "llama.cpp":
            count_settings = {"chat_template_kwargs": chat_settings["chat_template_kwargs"]}
        else:
            count_settings = {"thinking": {"type": "disabled"}}

    def post(path, data):
        request = urllib.request.Request(endpoint + path, json.dumps(data).encode(), headers)
        with client.open(request, timeout=args.timeout) as response:
            return json.load(response)

    def count(msg):
        if engine == "llama.cpp":
            prompt = post("/apply-template", {"messages": msg, **count_settings})["prompt"]
            return len(post("/tokenize", {"content": prompt, "add_special": True, "parse_special": True})["tokens"])
        return post("/v1/messages/count_tokens", {"model": args.model, "messages": msg, **count_settings})["input_tokens"]

    def prepare(stage, tag, codes, delta):
        desired = stage - delta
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
                return msg, measured
            padding += desired - measured
            if padding < 0:
                if blocks == 0:
                    break
                blocks -= 1
                padding = 0
        raise ValueError("無法校準至指定輸入長度")

    fingerprint = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    identity = {"model": args.model, "profile": args.profile, "capacity": args.capacity, "cold_reload": args.cold_reload, "seed": seed,
                "harness": fingerprint}
    if engine == "llama.cpp":
        identity["engine"] = engine
    if direct:
        identity["direct_answer"] = True
    completed = 0
    delta = 0

    def resume(rows):
        nonlocal completed, delta
        for row in rows:
            if completed >= len(STAGES) or row["stage"] != STAGES[completed]:
                raise ValueError("結果檔的級距順序不符")
            if row.get("seed") != seed or (seed is not None and row.get("nonce") != stage_keys(seed, row["stage"])[0]):
                raise ValueError("接續資料的測試種子或題目識別碼不符")
            if type(row["pass"]) is not bool:
                raise ValueError("結果檔的通過狀態有誤")
            if row["pass"]:
                if not passed(row, engine):
                    raise ValueError("先前級距未通過冷讀檢索")
                completed += 1
            if "input" in row and "counted" in row:
                delta = row["input"] - row["counted"]

    if args.prior_results:
        if args.prior_results.resolve() == args.output.resolve():
            raise ValueError("請以獨立輸出檔記錄修正後的測量")
        prior = args.prior_results.read_bytes()
        previous = [json.loads(line) for line in prior.splitlines()]
        if not previous:
            raise ValueError("接續資料沒有測量紀錄")
        for row in previous:
            if (row["model"] != args.model
                    or row["profile"] != args.profile or row.get("cold_reload", False) != args.cold_reload
                    or row.get("engine", "strata") != engine or row.get("direct_answer", False) != direct):
                raise ValueError("接續資料的模型或測試配置不符")
        resume(previous)
        identity["prior_sha256"] = hashlib.sha256(prior).hexdigest()
        if completed == len(STAGES):
            raise ValueError("接續資料已通過全部級距")
    result_file.seek(0)
    records = [json.loads(line) for line in result_file]
    for row in records:
        if (any(row.get(k) != v for k, v in identity.items())
                or row.get("engine", "strata") != engine or row.get("direct_answer", False) != direct):
            raise ValueError("結果檔的模型、設定或測試版本不同")
    resume(records)
    for stage in STAGES[completed:]:
        if stage > args.through:
            break
        if stage + OUTPUT_ROOM > args.capacity:
            raise ValueError(f"引擎容量 {args.capacity} 不足以讀入 {stage} 個 token 並保留 {OUTPUT_ROOM} 個輸出 token")
        tag, codes = stage_keys(seed, stage)
        row = dict(identity, stage=stage, nonce=tag)
        try:
            msg, measured = prepare(stage, tag, codes, delta)
            if args.cold_reload:
                post("/v1/unload?wait=1", {"model": args.model})
                post("/v1/load", {"model": args.model})
            payload = {"model": args.model, "messages": msg, "temperature": 0,
                       "max_tokens": OUTPUT_ROOM, "stream": False, **chat_settings}
            if engine == "llama.cpp":
                payload["cache_prompt"] = False
            start = time.monotonic()
            result = post("/v1/chat/completions", payload)
            seconds = time.monotonic() - start
            usage, timings, choice = result["usage"], result["timings"], result["choices"][0]
            cached = usage.get("prompt_tokens_details", {}).get("cached_tokens", timings.get("cache_n"))
            answer = choice["message"].get("content") or ""
            correct = re.findall(r"\b[0-9A-Fa-f]{6}\b", answer.upper()) == codes
            row.update(target=stage, counted=measured, input=usage["prompt_tokens"], cached=cached,
                       output=usage["completion_tokens"], finish=choice["finish_reason"], correct=correct,
                       pp=timings["prompt_per_second"], tg=timings["predicted_per_second"],
                       seconds=round(seconds, 2))
            if engine == "llama.cpp":
                row["processed"] = timings["prompt_n"]
            row["pass"] = passed(row, engine)
        except Exception as exc:
            row.update(error=f"{type(exc).__name__}: {exc}")
            row["pass"] = False
        result_file.write(json.dumps(row, ensure_ascii=False) + "\n")
        result_file.flush()
        os.fsync(result_file.fileno())
        print(json.dumps(row, ensure_ascii=False), flush=True)
        if not row["pass"]:
            return 1
        delta = row["input"] - row["counted"]
    return 0


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", type=int, required=True)
    p.add_argument("--model", required=True)
    p.add_argument("--engine", choices=("strata", "llama.cpp"), default="strata",
                   help="llama.cpp 以實際對話模板分詞，並逐次停用提示快取")
    p.add_argument("--profile", required=True, help="可識別站台和引擎配置的名稱")
    p.add_argument("--seed", help="指定可重現的題目種子，相同級距會使用相同識別碼與檢索碼")
    p.add_argument("--direct-answer", action="store_true", help="對支援的引擎與對話模板要求直答，例如 Inkling")
    p.add_argument("--capacity", type=int, required=True, help="實際引擎容量；兩站的 512K 實測設定為 526336")
    p.add_argument("--key-file", type=Path)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--timeout", type=int, default=10800)
    p.add_argument("--through", type=int, choices=STAGES, default=STAGES[-1], help="最後要檢查的級距，預設 524288")
    p.add_argument("--cold-reload", action="store_true", help="每級推論前重新載入模型，清除對話模板前綴快取")
    p.add_argument("--prior-results", type=Path, help="核對舊測量，以新輸出檔接續未完成的級距")
    raise SystemExit(run(p.parse_args()))
