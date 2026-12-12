#!/usr/bin/env python3
"""重播單次桌面問答，僅向本機 llama.cpp 傳送固定測試資料。"""
import argparse
import csv
import hashlib
import json
import time
import urllib.request
from pathlib import Path

FIXTURE = json.loads(Path(__file__).with_name("local-desktop-prompts.json").read_text(encoding="utf8"))
MODELS = {"Qwen4-35B-A3B": "low", "Inkling-2-Mini": "medium"}
HEADER = ("平台 設定 題號 輸入token 快取token 提示毫秒 生成token 生成token每秒 首字秒數 整題秒數 "
          "可見字數 答案SHA256 基本檢查通過 結束原因 思考模式 思考預算 輸出上限 模型檔 模板SHA256 "
          "請求SHA256 草稿token 接受token 要求草稿 暖機提示SHA256 思考串流").split()


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def payload(name, question):
    level = MODELS[name]
    return dict(model=name, input=[dict(role="user", content=question)], temperature=0,
                seed=112, max_output_tokens=2048, stream=True, store=False,
                instructions=FIXTURE["instructions"], tools=FIXTURE["tools"],
                chat_template_kwargs=dict(enable_thinking=True, reasoning_effort=level),
                reasoning=dict(effort=level))


def check(index, text, output):
    if index == 6:
        calls = [o for o in output if o.get("type") == "function_call"]
        try:
            return (len(calls) == 1 and calls[0].get("name") == "system__ls"
                    and json.loads(calls[0]["arguments"]) == {"path": "/"})
        except (TypeError, KeyError, ValueError):
            return False
    return (text.strip() == "4", "水" in text and ("凝" in text or "露點" in text),
            "光合作用" in text, "wednesday" in text.lower() and ("3" in text or "three" in text.lower()),
            "鹽" in text and ("岩" in text or "河" in text), "RAM" in text.upper() and "SSD" in text.upper())[index]


def read_stream(stream, start, index):
    text, first, reasoning, timing = "", None, False, {}
    begin_thought = last_thought = None
    result = None
    for line in stream:
        if not line.startswith(b"data:") or line[5:].strip() == b"[DONE]":
            continue
        event = json.loads(line[5:])
        kind = event.get("type", "")
        if "reasoning" in kind and kind.endswith(".delta") and event.get("delta"):
            last_thought = time.monotonic() - start
            if begin_thought is None:
                begin_thought = last_thought
            reasoning = True
        if kind == "response.output_text.delta" and event.get("delta"):
            if first is None:
                first = time.monotonic() - start
            text += event["delta"]
        timing = event.get("timings", timing)
        if kind in ("response.failed", "response.incomplete"):
            raise ValueError(f"第 {index} 題未完成")
        if kind == "response.completed":
            result = event["response"]
            timing = result.get("timings", timing)
    elapsed = time.monotonic() - start
    if not result or result.get("status") != "completed" or timing["predicted_n"] >= 2048:
        raise ValueError(f"第 {index} 題缺少完整計時或已達上限")
    if index != 6 and (not reasoning or not text.strip()):
        raise ValueError(f"第 {index} 題未觀察到思考或可見文字")
    return dict(case=index, reasoning=reasoning, timings=timing, first=first, elapsed=elapsed,
                begin_thought=begin_thought, last_thought=last_thought,
                visible=len(text), answer_hash=digest(text), ok=check(index, text, result.get("output", [])),
                finish="completed")


PHASE_HEADER = "平台 設定 題號 思考模式 請求SHA256 首段思考秒數 末段思考秒數 思考串流跨度秒數 首字秒數 整題秒數".split()


def phase_row(platform, row):
    """記錄用戶端收到各段訊息的時間，不保留思考文字。"""
    begin, last, first, elapsed = (row[key] for key in ("begin_thought", "last_thought", "first", "elapsed"))
    if (begin is None) != (last is None) or (begin is not None and not 0 <= begin <= last <= elapsed):
        raise ValueError("思考串流計時異常")
    if first is not None and not 0 <= first <= elapsed:
        raise ValueError("首字計時異常")
    span = last - begin if begin is not None else None
    return [platform, row["profile"], row["case"], row["mode"], row["request"],
            *("" if t is None else round(t, 6) for t in (begin, last, span, first, elapsed))]


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        raise ValueError("本地量測不允許轉址")


def measure(args):
    key = args.key_file.read_text().strip()
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())

    def send(path, body=None):
        req = urllib.request.Request(f"http://127.0.0.1:{args.port}/{path}",
            data=json.dumps(body).encode() if body is not None else None,
            headers={"Authorization": "Bearer " + key, "Content-Type": "application/json",
                     "Accept": "text/event-stream" if path == "v1/responses" else "application/json"})
        return client.open(req, timeout=150)

    def fetch(*params):
        with send(*params) as response:
            return json.load(response)

    props = fetch("props")
    model_file = Path(props["model_path"]).name
    if not model_file or not props["chat_template"]:
        raise ValueError("引擎未提供模型或模板")
    name = args.model
    if not model_file.lower().startswith(name.lower()):
        raise ValueError("執行中的模型和指定模型不同")
    level = MODELS[name]
    first_request = payload(name, FIXTURE["questions"][0])

    def render(effort):
        messages = [dict(role="system", content=FIXTURE["instructions"])] + first_request["input"]
        tools = [dict(type="function", function={k: v for k, v in fn.items() if k != "type"})
                 for fn in FIXTURE["tools"]]
        return fetch("apply-template", dict(messages=messages, tools=tools, reasoning_effort=effort,
                     chat_template_kwargs=dict(enable_thinking=True, reasoning_effort=effort)))["prompt"]

    rendered = render(level)
    marker = "Thinking effort level: 0.7" if level == "medium" else "low"
    if rendered == render("high") or marker.lower() not in rendered.lower():
        raise ValueError("無法驗證模板的思考強度")
    for i, question in enumerate(FIXTURE["questions"]):
        body = payload(name, question)
        start = time.monotonic()
        with send("v1/responses", body) as stream:
            row = read_stream(stream, start, i)
        yield dict(row, profile=args.profile, mode=level, enable=True, cap=2048, model_file=model_file,
                   template=digest(props["chat_template"]), render_hash=digest(rendered),
                   request=digest(json.dumps(body, sort_keys=True)))


def csv_row(platform, row, draft):
    t, i = row["timings"], row["case"]
    if row["finish"] != "completed" or not row["enable"] or t["predicted_n"] >= row["cap"]:
        raise ValueError("量測未完成或思考未開啟")
    return [platform, row["profile"], i, t["cache_n"] + t["prompt_n"], t["cache_n"], t["prompt_ms"],
            t["predicted_n"], round(t["predicted_per_second"], 5),
            round(row["first"], 6) if row["first"] is not None else "", round(row["elapsed"], 6),
            row["visible"], row["answer_hash"] if i != 6 else "", row["ok"], "stop", row["mode"],
            "未指定", row["cap"], row["model_file"], row["template"], row["request"],
            t.get("draft_n", ""), t.get("draft_n_accepted", ""), "是" if draft else "否",
            row["render_hash"], "是" if row["reasoning"] else "否"]


def load_baseline(path, platform, profile):
    with path.open(encoding="utf-8-sig", newline="") as source:
        reader = csv.DictReader(source)
        rows = list(reader)
        if reader.fieldnames != HEADER or [r["題號"] for r in rows] != list("12345"):
            raise ValueError("基準檔須為完整的五題量測")
    expected = profile.rsplit("-", 1)[0] + "-base"
    if profile == expected or any(r["平台"] != platform or r["設定"] != expected for r in rows):
        raise ValueError("平台或輪次與基準檔不符")
    return rows


def pair_rows(baseline, samples):
    for ref, row in zip(baseline, samples):
        current = dict(zip(HEADER, row))
        for field in ("輸入token", "思考模式", "思考預算", "輸出上限", "模型檔", "模板SHA256",
                      "請求SHA256", "暖機提示SHA256", "思考串流", "結束原因"):
            if ref[field] != str(current[field]):
                raise ValueError(f"第 {ref['題號']} 題的{field}與基準不符")
    return [[row[k] for k in HEADER] for row in baseline] + samples


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=17865)
    parser.add_argument("--key-file", type=Path, default=Path("/var/lib/agenticos-local-ai/api-key"))
    parser.add_argument("--model", required=True, choices=MODELS)
    parser.add_argument("--platform", required=True, choices=("amd", "nv"))
    parser.add_argument("--profile", required=True, help="同輪共用前綴，基準以 -base 結尾")
    parser.add_argument("--draft", action="store_true", help="要求實際出現草稿計數")
    parser.add_argument("--baseline", type=Path, help="同一輪的基準 CSV，核對設定後合併輸出")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--phase-output", type=Path, help="另存串流計時，含暖機與工具檢查")
    args = parser.parse_args()
    if "-" not in args.profile or not all(x.strip() for x in args.profile.rsplit("-", 1)):
        parser.error("請指定輪次與設定名稱，例如 trial-base")
    if args.output.exists():
        parser.error("輸出檔已存在")
    if args.phase_output and (args.phase_output.exists() or args.phase_output.resolve() == args.output.resolve()):
        parser.error("串流計時必須使用另一個新檔案")
    baseline = load_baseline(args.baseline, args.platform, args.profile) if args.baseline else []
    records = list(measure(args))
    if not records[0]["ok"] or not records[-1]["ok"]:
        parser.error("暖機或模擬工具選擇未通過")
    samples = pair_rows(baseline, [csv_row(args.platform, r, args.draft) for r in records[1:6]])
    if args.draft and not any(r["timings"].get("draft_n", 0) for r in records[1:6]):
        parser.error("未觀察到草稿")
    phases = [phase_row(args.platform, r) for r in records] if args.phase_output else []
    with args.output.open("x", encoding="utf-8-sig", newline="") as out:
        writer = csv.writer(out, lineterminator="\n")
        writer.writerow(HEADER)
        writer.writerows(samples)
    if args.phase_output:
        with args.phase_output.open("x", encoding="utf-8-sig", newline="") as out:
            csv.writer(out, lineterminator="\n").writerows([PHASE_HEADER, *phases])
