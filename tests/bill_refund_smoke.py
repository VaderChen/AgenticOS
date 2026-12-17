"""核對代墊退款、部分成員分攤及工具入口。"""
import json
import subprocess
import sys

def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=15)

tea = dict(name="茶", payer="甲", beneficiary="乙", amount="8", refund="3.20")
req = dict(decimals=2, people=[dict(name=n, paid="0") for n in "甲乙丙"],
           expenses=[tea, dict(name="車", payer="乙", amount="12", refund="3")],
           groups=[dict(name="餐", members=["甲","乙"], payer="丙", amount="10")])
expected = json.loads(run("--split-bill",data=json.dumps(req)))
assert expected["total"] == "23.80"
assert [p["balance"] for p in expected["people"]] == ["-3.20","-3.80","7.00"]
assert expected["expenses"][0] == dict(tea, gross="8.00", amount="4.80")
full = dict(req, expenses=[dict(tea, refund="8")])
assert json.loads(run("--split-bill",data=json.dumps(full)))["total"] == "10.00"
for invalid in ("-1","8.01","0.001","abc",5):
    bad = dict(req, expenses=[dict(tea,refund=invalid)])
    assert subprocess.run([sys.argv[1],"--split-bill"],input=json.dumps(bad),text=True,
                          capture_output=True,timeout=10).returncode
name = "split_bill"
call = dict(name=name, arguments=dict(request=json.dumps(req)))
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
print("逐筆退款、指定負擔、分組分攤、CLI、本機工具及兩種 MCP 模式通過")
