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
