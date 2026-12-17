"""多件優惠在各入口應與按分計算的整組價一致。"""
import random
import json
import subprocess
import sys

def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=15)

def quote(req):
    return json.loads(run("--unit-price", "-", data=json.dumps(req)))

rng = random.Random(71)
for _ in range(24):
    items, grouped = [], []
    for name in ("甲", "乙"):
        cents, count, rate = rng.randint(100, 2000), rng.randint(2, 6), rng.randint(0, 10000)
        last = (cents * (10000 - rate) + 5000) // 10000
        common = dict(name=name, quantity="1", unit="pcs", packs=count, discount="10", rebate="0.25")
        items.append(dict(common, price=f"{cents/100:.2f}", last_discount=f"{rate/100:.2f}"))
        grouped.append(dict(common, price=f"{(cents*(count-1)+last)/100:.2f}"))
    req = dict(items=items, target="11", budget="120")
    assert quote(req) == quote(dict(req, items=grouped))

req = dict(items=[dict(name="A", price="10.01", quantity="1", unit="pcs", packs=2,
                       discount="10", rebate="0.52", last_discount="50"),
                  dict(name="B", price="11", quantity="1", unit="pcs", packs=3, last_discount="100")])
expected = quote(req)
assert expected == json.loads(run("--unit-price", "-", data="A\t10.01\t1\tpcs\t2\t10\t0.52\t50\nB\t11\t1\tpcs\t3\t0\t0\t100"))
assert quote(dict(req, target="5"))["basket"]["cost"] == "35.00"
for invalid in [dict(packs=1), dict(last_discount="100.01"), dict(last_discount="-1"), dict(last_discount="1.111")]:
    bad = dict(items=[dict(req["items"][0], **invalid), req["items"][1]])
    proc = subprocess.run([sys.argv[1], "--unit-price", "-"], input=json.dumps(bad), text=True,
                          capture_output=True, timeout=10)
    assert proc.returncode and not proc.stdout, invalid
name = "compare_unit_prices"
call = dict(name=name, arguments=dict(request=json.dumps(req)))
assert json.loads(run("--local-tool", name, json.dumps(call["arguments"]))) == expected
assert any(m["tool"]["name"] == name for m in json.loads(run("--find-tools", "第二件半價", "--json"))["matches"])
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
print("末件折扣、混搭、預算、匯入、本機工具與 MCP 通過")
