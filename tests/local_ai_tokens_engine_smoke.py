"""在一次性容器內比對已啟動的 llama-server 與本機 CLI，不輸出憑證或測試原文。"""
import json
from pathlib import Path
import subprocess
import sys
import urllib.request

binary = sys.argv[1]
key = Path("/var/lib/agenticos-local-ai/api-key").read_text().strip()
http = urllib.request.build_opener(urllib.request.ProxyHandler({}))

def native(action, body):
    req = urllib.request.Request("http://127.0.0.1:17865/" + action, json.dumps(body).encode(),
                                 {"Authorization": "Bearer " + key, "Content-Type": "application/json"})
    with http.open(req, timeout=10) as response:
        return json.load(response)

def cli(body):
    data = subprocess.check_output([binary, "--local-ai-tokens"], input=json.dumps(body),
                                   text=True, timeout=35)
    return json.loads(data)

for text in ["", "Once upon a time", "桌面筆記 📝\n", " abc 測試" * 64]:
    for special in [True, False]:
        body = dict(content=text, add_special=special, parse_special=special)
        expected = native("tokenize", body)["tokens"]
        result = cli(dict(body, context_window=256, reserve_output=64))
        assert result["count"] == len(expected) and "tokens" not in result
        assert result["context"]["fits"] == (len(expected) <= 192)
        assert result["context"]["remaining"] == 192 - len(expected)
        ids = []
        while True:
            page = cli(dict(body, model=result["model"], offset=len(ids)))
            assert len(page["tokens"]) <= 128
            ids.extend(page["tokens"])
            if page["next_offset"] is None:
                break
            assert page["next_offset"] == len(ids) and page["tokens"]
        assert ids == expected
        if ids and len(ids) <= 1024:
            decode = dict(tokens=ids)
            assert cli(decode)["content"] == native("detokenize", decode)["content"]
print("原生分詞、特殊符號、繁中、空字串、跨頁重組、還原文字與預留空間比對通過")

# 由目前服務取得視窗，並以實際推論回報驗證模板和特殊符號的處理。
props = urllib.request.Request("http://127.0.0.1:17865/props", headers={"Authorization": "Bearer " + key})
with http.open(props, timeout=10) as response:
    window = json.load(response)["default_generation_settings"]["n_ctx"]
assert cli(dict(content="測試", context_window="auto"))["context"]["window"] == window
tools = [dict(type="function", function=dict(name="today", description="Get date",
              parameters=dict(type="object", properties={})))]
question = dict(role="user", content="Today?")
call = dict(id="call_1", type="function", function=dict(name="today", arguments="{}"))
cases = [
    dict(messages=[question]),
    dict(messages=[dict(role="system", content="請簡答"), question,
                   dict(role="assistant", content="週一"), dict(role="user", content="明天呢？")]),
    dict(messages=[question], tools=tools),
    dict(messages=[question, dict(role="assistant", content="", tool_calls=[call]),
                   dict(role="tool", tool_call_id="call_1", content="Monday")], tools=tools),
]
counts = []
records = []
for body in cases:
    formatted = native("apply-template", body)["prompt"]
    expected = native("tokenize", dict(content=formatted, add_special=True, parse_special=True))["tokens"]
    n = len(expected)
    counts.append(n)
    budget = dict(body, context_window="auto", reserve_output=32)
    answer = cli(budget)
    assert answer["scope"] == "messages" and answer["count"] == n
    assert set(answer) == {"scope", "count", "context", "model"}
    assert answer["context"] == dict(scope="messages", window=window, reserve_output=32,
                                     required=n + 32, remaining=window - n - 32, fits=n + 32 <= window)
    ids = []
    while True:
        page = cli(dict(body, offset=len(ids)))
        ids.extend(page["tokens"])
        if page["next_offset"] is None:
            break
        assert page["next_offset"] == len(ids) and len(page["tokens"]) == 128
    assert ids == expected
    for margin in [-1, 0, 1]:
        context = cli(dict(budget, context_window=n + 32 + margin))["context"]
        assert context["remaining"] == margin and context["fits"] == (margin >= 0)
    if n < window:
        actual = native("v1/chat/completions", dict(body, max_tokens=1, temperature=0))
        assert actual["usage"]["prompt_tokens"] == n, (n, actual["usage"])
        records.append(dict(preflight_tokens=answer["count"],usage=actual["usage"]))
    print(f"對話 {len(counts)}，視窗 {window}，預檢 {n}，實際輸入 " +
          (str(actual["usage"]["prompt_tokens"]) if n < window else "超過視窗，略過生成"))
if "--tool-template" in sys.argv:
    assert counts[2] > counts[0] and counts[3] > counts[2] and max(counts) < window
print("對話模板、工具宣告與歷史、視窗自動偵測、逐頁 ID、預算邊界通過")
assert records
report = json.loads(subprocess.check_output([binary, "--usage-report", "-"],
                    input=json.dumps(dict(records=records)), text=True, timeout=10))
check = report["preflight"]
assert check["checked"] == len(records) and check["max_absolute_delta"] == 0
assert check["actual"] == check["estimated"] == report["input_tokens"]
print(f"用量報表核對 {check['checked']} 筆，輸入 {check['actual']}，最大絕對差額 0")
