"""用獨立的十進位運算核對整箱採購、篩選與本機 Agent 入口。"""
from decimal import Decimal
from random import Random
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "purchase_plan"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    if fail:
        assert not proc.stdout and "私人測試資料" not in proc.stderr
    return proc.stdout


def calculate(req):
    return json.loads(run("--purchase-plan", "-", data=encode(req)))


rng = Random(345)
lines, expected_items = [], []
for i in range(128):
    supplier = ["文具行", "包材行", "A & B"][i % 3]
    sku = f"{i:04d}"
    on_hand, inbound, reserved, target = (rng.randrange(300) for _ in range(4))
    pack, min_boxes = rng.randrange(1, 20), rng.randrange(8)
    price = Decimal(rng.randrange(1, 50000)) / 100
    lines.append("\t".join(map(str, [supplier, sku, on_hand, inbound, reserved, target, pack, min_boxes, price])))
    available = on_hand + inbound - reserved
    gap = max(0, target - available)
    boxes = 0 if gap == 0 else max(min_boxes, (gap + pack - 1) // pack)
    units = boxes * pack
    expected_items.append(dict(row=i+1, supplier=supplier, sku=sku, shortfall=gap, boxes=boxes,
                               order_units=units, projected_units=available+units, unit_price=f"{price:.2f}",
                               amount=f"{price * units:.2f}"))
all_rows = "\r\n".join(lines)
summary = calculate(dict(rows=all_rows))["suppliers"]
for supplier in [None, "文具行", "包材行", "A & B"]:
    for only in [False, True]:
        query = dict(rows=all_rows, limit=17, orders_only=only, supplier=supplier)
        wanted = [r for r in expected_items if (not only or r["boxes"]) and
                  (supplier is None or r["supplier"] == supplier)]
        items = []
        while True:
            report = calculate(dict(query, offset=len(items)))
            assert report["subtotal"] == f'{sum(Decimal(r["amount"]) for r in wanted):.2f}'
            assert report["groups"] == len(wanted)
            assert report["suppliers"] == summary
            if supplier:
                group = next(s for s in summary if s["supplier"] == supplier)
                assert group["amount"] == report["subtotal"]
            for k in ["boxes", "order_units"]:
                assert report[k] == sum(r[k] for r in wanted) and (not supplier or group[k] == report[k])
            items.extend(report["items"])
            if report["next_offset"] is None:
                break
            assert report["next_offset"] == len(items)
        assert items == wanted
row = "文具行\tA4\t5\t2\t3\t20\t6\t4\t1.25"
request = dict(rows=row + "\n\n文具行\tB\t20\t0\t0\t10\t5\t3\t1.10")
expected = calculate(request)
assert expected["subtotal"] == "30.00" and expected["items"][1]["row"] == 3
assert calculate(dict(rows="甲\tA\t10\t0\t0\t1\t10\t10\t1", orders_only=True))["items"] == []
assert json.loads(run("--purchase-plan", encode(request))) == expected
assert json.loads(run("--restock", encode(dict(rows="5\t2\t20\t6"))))["items"] == [[13,3,18,25]]
for bad in ["", row+"\tx", row+"\n"+row, row+"\n 文具行 \tA4\t1\t0\t0\t5\t2\t1\t1",
            row.replace("\t6\t", "\t0\t"), row.replace("\t5\t","\t1000001\t"),
            row.replace("1.25","1.001"), row.replace("1.25","-1.10"), row.replace("1.25","1e4"),
            row.replace("A4", "Z"*49), all_rows+"\n"+row, " " * 65536]:
    run("--purchase-plan", data=encode(dict(rows=bad)), fail=True)
for extra in [dict(supplier="未知"), dict(limit=51), dict(limit=0), dict(offset=3),
              dict(orders_only="yes"), dict(私人測試資料=True)]:
    run("--purchase-plan", data=encode(dict(request, **extra)), fail=True)
for query in ["採購清單","Purchase Planner","仕入計画","구매 계획","app:office.purchase-plan"]:
    assert json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"][0]["tool"]["name"] == tool, query
print("128 筆跨頁查詢、十進位單價、供應商彙總、預留量、最低箱數、錯誤輸入及舊版相容通過")
args = dict(request=encode(request))
call = dict(name=tool, arguments=args)
assert json.loads(run("--local-tool",tool,data=encode(args))) == expected
msg = dict(jsonrpc="2.0",id=3,method="tools/call",params=call)
for flag in ["--allow","--deny"]:
    result = json.loads(run("--local-tool","--analysis-request",flag,tool,data=encode(msg)))["result"]
    if flag == "--allow":
        assert result["structuredContent"] == expected
    else:
        assert result["isError"] and "structuredContent" not in result
for mode in [["--allow",tool], ["--allow",tool,"--defer-tools"], ["--desktop-agent"]]:
    params = dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire = [dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),dict(method="tools/list",id=2),
            dict(method="tools/call",id=3,params=params)]
    reply = run("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    listing, report = [json.loads(line)["result"] for line in reply.splitlines()[-2:]]
    if mode == ["--allow",tool]:
        assert [t["name"] for t in listing["tools"]] == [tool]
    assert report["structuredContent"] == expected
flow = dict(calls=[call],outputs={"合計":{"from":0,"pointer":"/subtotal"}})
report = json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))
assert report["result"] == {"合計":expected["subtotal"]}
print("四語系搜尋、桌面權限、CLI、MCP、延遲載入與工作流程通過")
