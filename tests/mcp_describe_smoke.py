"""比對 CLI 與 MCP 工具描述，確認不執行工具、不越過連線政策。"""
import json
import os
import subprocess
import sys

binary = sys.argv[1]
cli = [binary, "--local-tool"]


def output(*args):
    return subprocess.check_output([*cli, *args])


catalog = output("--list")
tools = {t["name"]: t for t in json.loads(catalog)["tools"]}
names = output("--list", "--names")
assert names.decode().splitlines() == list(tools)
assert output("--list", "--names", "--allow", "calculate", "--deny", "calculate") == b""
for name in ("text_stats", "desktop.local_time", "desktop.find_tools"):
    assert json.loads(output("--describe", name)) == tools[name]
    denied = subprocess.run([*cli, "--describe", name, "--deny", name], capture_output=True)
    assert denied.returncode and not denied.stdout

# 啟動時管線已沒有讀取者，確保測試不受作業系統管線緩衝大小影響。
r, w = os.pipe()
os.close(r)
with os.fdopen(w, "wb") as dest:
    closed = subprocess.run([*cli, "--list"], stdout=dest, stderr=subprocess.PIPE)
    assert closed.returncode == 0 and not closed.stderr, closed.stderr

prefix = "agenticos://mcp/tools/"
for deferred in (False, True):
    flags = ["--allow", "text_stats,calculate,desktop.local_time", "--deny", "calculate"]
    if deferred:
        flags.append("--defer-tools")
    exposed = json.loads(output("--list", *flags))["tools"]
    assert output("--list", "--names", *flags).decode().splitlines() == [t["name"] for t in exposed]
    wanted = {t["name"]: t for t in exposed}
    wanted.update({k: tools[k] for k in ("text_stats", "desktop.local_time")})
    requests = [
        dict(method="initialize", id=1, params=dict(protocolVersion="2025-06-18")),
        dict(method="notifications/initialized"),
        dict(method="resources/templates/list", id=2),
    ]
    hidden = ["calculate", "text_lines", "cli.text_stats", "../queue", "", "text_stats?raw"]
    for key in [*wanted, *hidden]:
        requests.append(dict(method="resources/read", id="read:"+key, params=dict(uri=prefix+key)))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **req))+"\n" for req in requests)
    raw = subprocess.check_output([binary, "--mcp", *flags], input=data.encode(), timeout=15)
    replies = {row["id"]: row for row in map(json.loads, raw.splitlines())}
    template, = replies[2]["result"]["resourceTemplates"]
    assert template["uriTemplate"] == prefix+"{name}"
    for key, expected in wanted.items():
        item, = replies["read:"+key]["result"]["contents"]
        assert item["uri"] == prefix+key and item["mimeType"] == "application/json"
        assert json.loads(item["text"]) == expected
    for key in hidden:
        assert replies["read:"+key]["error"]["code"] == -32002
print(f"通過直接與按需查詢、權限篩選及管線測試。{len(tools)} 項工具，完整目錄 {len(catalog)} 位元組，名稱清單 {len(names)} 位元組。")

# 同一次查詢重複工具與 CLI 別名只需傳送一份規格，不回顯拒絕的名稱。
method = "agenticos/describeTools"
secret = "hidden-private-query"
requested = ["cli.text_stats", "calculate", "desktop.local_time", secret, "text_stats",
             "cli.calculate", "text_lines", "agenticos.call", "system.offline"]
expected = dict(next_offset=None,indexes=[0, None, 1, None, 0, None, None, None, None],
                tools=[tools["text_stats"], tools["desktop.local_time"]],
                transformable=["text_stats"])
invalid = [{"names":[]}, {"names": ["text_stats"]*17}, {"names": [""]},
           {"names": ["a"*65]}, {"names": [False]}, {"names": ["text_stats"], "execute":True}]
for deferred in (False, True):
    flags = ["--allow", "text_stats,calculate,desktop.local_time,system.offline", "--deny", "calculate"]
    if deferred:
        flags.append("--defer-tools")
    command = [*cli, "--describe-batch", *flags]
    payload = dict(names=requested)
    assert json.loads(subprocess.check_output(command, input=json.dumps(payload).encode())) == expected
    for params in invalid:
        failure = subprocess.run(command, input=json.dumps(params).encode(), capture_output=True)
        assert failure.returncode and not failure.stdout
    for parallel in (False, True):
        options = flags + (["--parallel-queries"] if parallel else [])
        messages = [dict(id=1,method="initialize",params={"protocolVersion":"2025-11-25"}),
                    dict(method="notifications/initialized")]
        groups = [payload, dict(names=["text_stats"]*16), *invalid]
        messages.extend(dict(id=i,method=method,params=p) for i,p in enumerate(groups,2))
        wire = "".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in messages)
        raw = subprocess.check_output([binary,"--mcp",*options],input=wire,text=True,timeout=15)
        assert secret not in raw
        answers = {r["id"]:r for r in map(json.loads,raw.splitlines())}
        assert answers[1]["result"]["capabilities"]["experimental"][method]["maxNames"]==16
        assert answers[2]["result"]==expected
        assert answers[3]["result"]==dict(next_offset=None,tools=[tools["text_stats"]], indexes=[0]*16,
                                          transformable=["text_stats"])
        assert all(answers[i]["error"]["code"]==-32602 for i in range(4,4+len(invalid)))
print("批次規格查詢、重複索引、未授權與離線工具、筆數限制及平行模式通過。")
