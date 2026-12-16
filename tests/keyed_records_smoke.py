"""以同一組資料核對本機 CLI 和 MCP 服務，無須桌面或網路。"""
import json
import subprocess
import sys

binary = sys.argv[1]
name = "json_compare_records"
before = [{"id": n, "value": n} for n in range(7)]
after = [{"id": n, "value": n+1} for n in reversed(range(7))]
args = dict(before=json.dumps(before), after=json.dumps(after), pointer="", key="/id", offset="0")
local = json.loads(subprocess.check_output([binary, "--local-tool", name, json.dumps(args)], timeout=15))
requests = [
    dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
    dict(method="notifications/initialized"),
    dict(id=2, method="tools/list", params={}),
]
for i, change in enumerate([{}, {"offset": "4"}, {"after": json.dumps(after + after)}], 3):
    requests.append(dict(id=i, method="tools/call", params={"name": name, "arguments": args | change}))
data = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in requests)
lines = subprocess.check_output([binary, "--mcp", "--allow", name], input=data, text=True, timeout=15)
results = [json.loads(line)["result"] for line in lines.splitlines()]
assert [t["name"] for t in results[1]["tools"]] == [name]
assert results[2]["structuredContent"] == local
assert local["next_offset"] == 4
second = results[3]["structuredContent"]
assert second["next_offset"] is None and results[4]["isError"]
changes = local["changes"] + second["changes"]
assert len(changes) == len(before)
for n, change in enumerate(changes):
    assert change["row"] == dict(key=n, before_index=n, after_index=6-n)
    assert change["pointer"] == "/value"
    assert change["before"]["value"] == n and change["after"]["value"] == n+1
print("CLI、MCP 白名單、依識別值比對、分頁及重複鍵檢查通過")

# 同一 PID 有不同啟動時間時，舊程序退出和新程序啟動應分開列出。
old = [dict(pid=7, start_ticks=11, minflt=500), dict(pid=8, start_ticks=22, minflt=2**60)]
new = [dict(pid=8, start_ticks=22, minflt=2**60+3), dict(pid=7, start_ticks=33, minflt=1)]
params = dict(args, before=json.dumps(old), after=json.dumps(new), key='["/pid","/start_ticks"]')
expected = json.loads(subprocess.check_output([binary, "--local-tool", name, json.dumps(params)], timeout=15))
diff = expected["changes"]
assert [c["kind"] for c in diff] == ["removed", "changed", "added"], diff
assert [c["row"]["key"] for c in diff] == [[7, 11], [8, 22], [7, 33]]
assert diff[1]["integer_delta"] == "3"
assert all("integer_delta" not in diff[i] for i in [0, 2])
for deferred in [False, True]:
    argv = [binary, "--mcp", "--allow", name]
    call = dict(name=name, arguments=params)
    if deferred:
        argv.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    batch = requests[:2] + [dict(id=3, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in batch)
    replies = subprocess.check_output(argv, input=wire, text=True, timeout=15)
    assert json.loads(replies.splitlines()[-1])["result"]["structuredContent"] == expected, replies
print("複合鍵、PID 重用、64 位元差額、直接與按需 MCP 比對通過")
