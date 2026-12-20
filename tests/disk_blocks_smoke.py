"""以補齊餘數的方式核對磁碟配置比較。"""
import json
import subprocess
import sys

binary = sys.argv[1]
sizes = [(i**3, i+1) for i in range(128)]
rows = "\n".join(f"{x}\t{n}" for x,n in sizes)
def run(req, valid=True):
    p = subprocess.run([binary, "--disk-allocation"], input=json.dumps(req),
                       text=True, capture_output=True, timeout=5)
    assert (p.returncode == 0) == valid, p.stderr
    if valid:
        return json.loads(p.stdout)

base = run(dict(rows=rows))
assert "comparison" not in base
for i in range(9,21):
    block = 1 << i
    req = dict(rows=rows, compare_block=block)
    result = run(req)
    slack = sum((-x % block)*n for x,n in sizes)
    assert result.pop("comparison") == dict(block=block, slack_bytes=slack,
        allocated_bytes=base["logical_bytes"]+slack, delta_bytes=slack-base["slack_bytes"])
    assert result == base
for bad in [0,513,2097152,-1,"512"]:
    run(dict(rows=rows,compare_block=bad),False)
run(dict(rows="1\t8589934592",compare_block=1048576),False)
print("128 筆、12 種配置與異常輸入通過")
call = dict(name="disk_allocation", arguments=dict(request=json.dumps(req)))
flow = dict(calls=[call], outputs={"delta":{"from":0,"pointer":"/comparison/delta_bytes"}})
msgs = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"), dict(id=2,method="tools/call",params=call),
        dict(id=3,method="tools/call",params=dict(name="desktop.calculate_flow",
             arguments=dict(request=json.dumps(flow))))]
wire = "".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in msgs)
data = subprocess.check_output([binary, "--mcp", "--desktop-agent"],input=wire,text=True,timeout=10)
answers = {m["id"]:m["result"]["structuredContent"] for m in map(json.loads,data.splitlines()) if m.get("id") in (2,3)}
assert answers[2] == run(req)
assert answers[3]["result"] == {"delta":slack-base["slack_bytes"]}
print("桌面 Agent 直接呼叫與多步估算一致")
