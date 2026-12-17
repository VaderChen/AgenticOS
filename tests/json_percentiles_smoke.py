"""用獨立排序核對最近名次與工具輸出。"""
import json
import random
import subprocess
import sys

def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=15)

rng = random.Random(420)
for n in (1, 2, 3, 19, 20, 21, 99, 100, 101, 10001):
    values = [rng.randrange(-10**20, 10**20) for _ in range(n)]
    text = json.dumps(values)
    values.sort()
    result = dict(count=n)
    for p in (50, 90, 95, 99):
        result[f"p{p}"] = values[(n*p + 99)//100 - 1]
    output = run("--json-tools", "percentiles", data=text).strip()
    assert json.loads(output) == result
    if n == 101:
        call = dict(name="json_tools", arguments=dict(mode="percentiles", text=text))
        expected = dict(valid=True, text=output)

name = call["name"]
assert json.loads(run("--local-tool", name, json.dumps(call["arguments"]))) == expected
plan = dict(check_values=True, calls=[call])
checked = json.loads(run("--local-tool", "--check-batch", "--allow", name, data=json.dumps(plan)))
assert checked["results"][0]["value_check"]["status"] == "valid"
for deferred in (False, True):
    msgs = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call", params=dict(name="agenticos.call", arguments=call) if deferred else call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in msgs)
    result = run("--mcp", "--allow", name, *(["--defer-tools"] if deferred else []), data=wire)
    assert json.loads(result.splitlines()[-1])["result"]["structuredContent"] == expected
print("百分位數十組樣本、本機工具、預檢、直接與按需 MCP 通過")

secret = "private-input-do-not-echo"
batch = dict(check_values=True, calls=[
    dict(name=name, arguments=dict(mode="validate", text='{"a":true}')),
    dict(name=name, arguments=dict(mode="compact", text='{"a":')),
    dict(name=name, arguments=dict(mode="percentiles", text=json.dumps([secret]))),
    dict(call, steps=[dict(op="select", pointer="/text"),dict(op="select", pointer="/p95")]),
    dict(call, steps=[dict(op="select", pointer="/text"),dict(op="select", pointer="/p80")]),
])
report = run("--local-tool", "--check-batch", "--allow", name, data=json.dumps(batch))
assert secret not in report and "p95" not in report
checks = json.loads(report)
assert checks["dispatched"] is False
assert [r["value_check"]["status"] for r in checks["results"]] == [
    "valid", "invalid_input", "invalid_input", "valid", "invalid_step_input"
], checks
print("JSON 預檢、無效資料、欄位取值與隱私檢查通過")
