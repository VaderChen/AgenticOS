"""逐頁列舉校驗區間合併，並比對桌面 Agent 的直接與多步呼叫。"""
import json
import random
import subprocess
import sys

binary = sys.argv[1]
rng = random.Random(1218)
docs = []
for i in range(128):
    pages = rng.randint(1, 300)
    copies = rng.randint(1, 12)
    selected = set()
    fields = []
    for _ in range(i % 8):
        lo, hi = sorted([rng.randint(1, pages), rng.randint(1, pages)])
        fields.append(str(lo) if lo == hi else f"{lo}-{hi}")
        selected.update(range(lo, hi+1))
    if not fields:
        selected.update(range(1, pages+1))
    docs.append((f"{pages}\t{copies}\t" + ",".join(fields), copies, selected))

for parity in ["odd", "even", "all"]:
    for per in [1, 2, 4, 6, 9, 16]:
        for duplex in [False, True]:
            req = dict(rows="\n".join(d[0] for d in docs), parity=parity, per_side=per, duplex=duplex)
            raw = json.dumps(req)
            result = json.loads(subprocess.check_output([binary, "--print-plan"], input=raw, text=True, timeout=5))
            assert len(docs) == len(result["items"])
            for (_, copies, selected), row in zip(docs, result["items"]):
                n = sum(1 for x in selected if parity=="all" or x%2 == (parity=="odd"))
                sides = (n+per-1)//per
                sheets = (sides+1)//2 if duplex else sides
                assert row == [n*copies, sides*copies, sheets*copies, (n-sheets)*copies], row
print("128 份文件、36 種配置與逐頁列舉一致")
req = dict(rows="20 3 1-4,7,10-12", parity="odd", per_side=2, duplex=True)
call = dict(name="print_plan", arguments=dict(request=json.dumps(req)))
flow = dict(calls=[call], outputs={"sheets":{"from":0,"pointer":"/sheets"}})
msgs = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"), dict(id=2,method="tools/call",params=call),
        dict(id=3,method="tools/call",params=dict(name="desktop.calculate_flow",
             arguments=dict(request=json.dumps(flow))))]
wire = "".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in msgs)
data = subprocess.check_output([binary, "--mcp", "--desktop-agent"],input=wire,text=True,timeout=10)
answers = {m["id"]:m["result"]["structuredContent"] for m in map(json.loads,data.splitlines()) if m.get("id") in (2,3)}
assert answers[2]["items"] == [[12,6,3,9]]
assert answers[3]["result"] == {"sheets":3}
print("桌面 Agent 直接呼叫與多步估算一致")
