"""核對本機 MCP、CLI 及對話快照的自動摘要試算，不需登入模型。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

binary = sys.argv[1]
name = "context_preview"


def packed(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def call(*args, text=""):
    return subprocess.check_output([binary, *args], input=text, text=True, timeout=30)


def entry(role, content):
    return dict(role=role, content=content)


def args(request):
    return dict(request=packed(request))


recent = [entry("user", "新問題"), entry("assistant", "保留"), entry("user", "再問"), entry("assistant", "回覆")]
older = [entry("user", "舊問題"), entry("assistant", "機密" * 2600)]
ready = dict(messages=older + recent, draft="草稿")
checkpoint = dict(through=2, summary="一段摘要")
cases = [
    (ready, "ready"),
    (dict(ready, checkpoint=checkpoint), "fits"),
    (dict(ready, budget_bytes=65536), "fits"),
    (dict(ready, messages=older), "no_history"),
    (dict(ready, draft="測" * 4100), "no_room"),
    (dict(ready, budget_bytes=4096, messages=[entry("user","前文"),entry("assistant","X"*24000)] + recent), "manual"),
    (dict(ready, messages=older + older + recent, checkpoint=checkpoint), "ready"),
    (dict(ready, budget_bytes=4096, messages=[entry("user","測試"),entry("assistant",'\n"\\😀'*810)] + recent), "ready"),
]
invalid = [dict(ready, budget_bytes=4095), dict(ready, messages=[entry("tool","機密")]),
           dict(ready, checkpoint=dict(through=1, summary="機密")), dict(ready, path="機密")]
messages = [dict(method="initialize", id=0, params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(method="tools/list", id=1, params={})]
for i, data in enumerate([case[0] for case in cases] + invalid, 2):
    messages.append(dict(id=i, method="tools/call", params=dict(name=name, arguments=args(data))))
raw = call("--mcp", "--allow", name, text="".join(packed(dict(item, jsonrpc="2.0")) + "\n" for item in messages))
assert all(text not in raw for text in ("機密", "舊問題", "一段摘要"))
rows = {row["id"]: row["result"] for row in map(json.loads, raw.splitlines()) if "id" in row}
assert [tool["name"] for tool in rows[1]["tools"]] == [name]
for i, (data, status) in enumerate(cases, 2):
    reply = rows[i]
    assert not reply["isError"], reply
    preview = reply["structuredContent"]
    assert preview == json.loads(reply["content"][0]["text"])
    assert preview["compaction_plan"]["status"] == status, preview
    assert preview["history_messages"] == sum(preview[k + "_history_messages"] for k in ("retained", "summarized", "omitted"))
    assert json.loads(call("--local-tool", name, "-", text=packed(args(data)))) == preview
for i in range(len(cases)+2, len(cases)+2+len(invalid)):
    assert rows[i]["isError"]
assert rows[2]["structuredContent"]["compaction_plan"] == dict(status="ready", first=1, through=2, batches=2)
assert rows[3]["structuredContent"]["summarized_history_messages"] == 2
assert rows[8]["structuredContent"]["compaction_plan"]["first"] == 3
# 同一份原始對話，逐個容量核對正式單次選取與比較結果。包含逃脫字元與摘要續接。
budgets = [65536,4096,8192,12288,16384,32768,8192]
def preview(data):
    return json.loads(call("--local-tool", name, "-", text=packed(args(data))))


for data, _ in cases:
    output = preview(dict(data, compare_bytes=budgets))
    result = output.pop("comparison")
    assert output == preview(data)
    assert [row["budget_bytes"] for row in result["items"]] == sorted(set(budgets))
    fits = []
    full = []
    for row in result["items"]:
        budget = row["budget_bytes"]
        single = preview(dict(data, budget_bytes=budget))
        for key in row.keys() - {"omitted_range", "remaining_bytes"}:
            assert row[key] == single[key], (key, row)
        assert row["remaining_bytes"] == budget - single["dialogue_bytes"]
        if single["compaction_plan"]["status"] == "fits":
            fits.append(budget)
            if not single["summarized_history_messages"]:
                full.append(budget)
        if row["omitted_history_messages"]:
            start, end = row["omitted_range"]
            assert end-start+1 == row["omitted_history_messages"]
            assert start > row["summarized_history_messages"]
        else:
            assert row["omitted_range"] is None
    assert result["smallest_fit_bytes"] == min(fits,default=None)
    assert result["smallest_full_bytes"] == min(full,default=None)
    assert not any(t in packed(result) for t in ["機密","一段摘要","舊問題"])
for bad in [[], [1], [65537], [4096]*8, [True], "8192"]:
    p = subprocess.run([binary,"--local-tool",name,"-"], text=True, capture_output=True,
                       input=packed(args(dict(ready,compare_bytes=bad))),timeout=20)
    assert p.returncode and "機密" not in p.stderr+p.stdout
# 以前兩則與近期兩輪夾住較長的第三、四則，不能把省略範圍一律當成從第一則開始。
middle = dict(messages=recent[:2]+older+recent,compare_bytes=[8192,32768])
assert preview(middle)["comparison"]["items"][0]["omitted_range"] == [3,4]
params = dict(name="context-review",arguments=args(ready))
for mode in ["agenticos/checkPrompt","agenticos/runPrompt"]:
    payload = packed(dict(jsonrpc="2.0",id=1,method=mode,params=params))
    passed = call("--local-tool","--prompt-request","--allow",name,text=payload)
    assert "機密" not in passed
    result = json.loads(passed)["result"]
    if mode.endswith("runPrompt"):
        assert result["results"][0]["result"] == preview(dict(ready,compare_bytes=sorted(set(budgets))))
    else:
        assert result["dispatched"] is False
    for invalid in ['{"messages":[],"messages":[]}', '{"messages":[{"role":"user","content":"機密","content":"hello"}]}', '{"messages":[],"compare_bytes":null}']:
        bad_params = dict(name="context-review",arguments=dict(request=invalid))
        bad_request = packed(dict(jsonrpc="2.0",id=2,method=mode,params=bad_params))
        rejected = call("--local-tool","--prompt-request","--allow",name,text=bad_request)
        assert "error" in json.loads(rejected) and "機密" not in rejected
    denied = call("--local-tool","--prompt-request","--deny",name,text=payload)
    assert "error" in json.loads(denied) and "機密" not in denied
print("多容量與逐次預檢、原文區間、摘要、重複容量、工作範本及權限核對通過。")
if "--snapshot" in sys.argv:
    with TemporaryDirectory() as tmp:
        file = Path(tmp) / "desktop.json"
        thread = dict(ID="t", Messages=ready["messages"])
        for index in (2,3):
            if index == 3:
                thread.update(AutoCompact=True, ContextCheckpoint=checkpoint)
            content = packed(dict(Current="t", Threads=[thread]))
            file.write_text(content)
            report = json.loads(call("--conversation-context", "--data-dir", tmp, "--stdin-draft", "--local", "--json", text=ready["draft"]))
            assert report["auto_compact"] == (index == 3)
            for key, value in rows[index]["structuredContent"].items():
                assert report[key] == value
            assert "機密" not in packed(report) and "一段摘要" not in packed(report)
            extra = ["--conversation-context", "--data-dir", tmp, "--stdin-draft", "--local", "--compare-bytes", "4096,8192,16384"]
            choices = dict(ready, compare_bytes=[4096,8192,16384])
            if index == 3:
                choices.update(checkpoint=checkpoint)
            assert json.loads(call(*extra, "--json", text=ready["draft"]))["comparison"] == preview(choices)["comparison"]
            assert "候選中" in call(*extra, text=ready["draft"])
            assert file.read_text() == content
    if sys.platform == "linux":
        assert "auto-on" in call("--conversation-compact", "--help")
print("CLI 與 MCP 八組上下文試算、四組無效輸入、摘要續接、批次上限及原文隔離通過。")

if "--isolated-control" in sys.argv:
    # 僅在獨立 Linux 網路命名空間內模擬可操作的桌面，避免連到日常使用環境。
    import os
    import socket
    assert os.geteuid() != 0
    with socket.socket(socket.AF_UNIX) as server:
        server.settimeout(5)
        server.bind(f"\0agenticos-open-v1-{os.geteuid()}")
        server.listen(1)
        for action, status in [("auto-on", "on"), ("auto-off", "off")]:
            with subprocess.Popen([binary, "--conversation-compact", action, "sample", "--json"],
                                  text=True, stdout=subprocess.PIPE) as proc:
                with server.accept()[0] as client:
                    assert client.makefile("rb").read() == f"Pauto-context-{status}\tsample".encode()
                    client.sendall(b"s")
                reply = proc.communicate(timeout=5)[0]
                assert proc.returncode == 0 and json.loads(reply) == dict(state=action, thread_id="sample")
    print("桌面命令 auto-on、auto-off 的通道、指令內容與回執通過。")
