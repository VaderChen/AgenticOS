"""用獨立的十進位運算核對報價、捨入與本機 Agent 入口。"""
from decimal import Decimal, ROUND_HALF_UP, getcontext
from random import Random
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "sales_quote"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    if fail:
        assert not proc.stdout and "私人測試資料" not in proc.stderr
    return proc.stdout


def calculate(req):
    return json.loads(run("--sales-quote", "-", data=encode(req)))



getcontext().prec = 50
def cents(n):
    return n.quantize(Decimal("0.01"), rounding=ROUND_HALF_UP)


rng = Random(352)
lines, expected_items = [], []
for i in range(128):
    quantity = Decimal(rng.randrange(1, 10**12)) / 1000
    price = Decimal(rng.randrange(10**11)) / 100
    rate = Decimal(rng.randrange(10001)) / 100
    label = ["設計", "印刷", "裝訂"][i%3]
    lines.append(f"{label}\t{quantity}\t{price}\t{rate}")
    value = cents(quantity * price)
    reduction = cents(value * rate / 100)
    expected_items.append(dict(row=i+1, name=label, quantity=f"{quantity:.3f}", unit_price=f"{price:.2f}",
                               discount_rate=f"{rate:.2f}", base=str(value), discount=str(reduction),
                               amount=str(value-reduction)))
subtotal = sum(Decimal(r["base"]) for r in expected_items)
discount = sum(Decimal(r["discount"]) for r in expected_items)
amount = subtotal - discount
for inclusive in [False, True]:
    for percent in ["0", "7.25", "100"]:
        rate = Decimal(percent)
        tax = cents(amount * rate / (100 + rate if inclusive else 100))
        total = amount if inclusive else amount + tax
        items = []
        while True:
            report = calculate(dict(rows="\r\n".join(lines), currency="usd", tax_rate=percent,
                                    inclusive=inclusive, offset=len(items), limit=29))
            assert report["currency"] == "USD" and report["groups"] == 128
            for key, val in dict(subtotal=subtotal, discount=discount, net=total-tax, tax=tax, total=total).items():
                assert report[key] == f"{val:.2f}", (key,report[key],val)
            items.extend(report["items"])
            if report["next_offset"] is None:
                break
            assert report["next_offset"] == len(items)
        assert items == expected_items
request = dict(rows="排版設計\t2.5\t800\t10\n手冊印刷\t100\t3\n裝訂\t1\t420\t", tax_rate="5",
               customer="杉林工作室", reference="Q-001", currency="TWD")
expected = calculate(request)
assert expected["total"] == "2646.00" and expected["net"] == "2520.00"
assert calculate(dict(request, inclusive=True))["tax"] == "120.00"
assert calculate(dict(rows="A\t1\t0.05\t50\n\nB\t1\t81\t100"))["total"] == "0.02"
assert calculate(dict(rows="A\t1\t0.01\nB\t1\t0.01",tax_rate="25"))["tax"] == "0.01"
assert calculate(dict(rows="A\t1\t0.01\n\nB\t1\t0.01"))["items"][1]["row"] == 3
assert json.loads(run("--sales-quote",encode(request))) == expected
for invalid in ["", "\t1\t1", "A\t2\t", "B\t1.0010\t4", "A\t2\t1e4",
                "A\t-1\t1", "A\t1\t1\t0.00\textra", "A\t0.2\t1\t101",
                "A"*65+"\t1\t1", "A\t1\t1\n"*129, " " * 65536]:
    run("--sales-quote", data=encode(dict(rows=invalid)), fail=True)
for extra in [dict(inclusive=1), dict(tax_rate="100.01"), dict(currency="$$$"), dict(offset=4),
              dict(limit=51),dict(limit=0),dict(customer="A\nB"),dict(私人測試資料=True)]:
    run("--sales-quote", data=encode(dict(request,**extra)), fail=True)
for query in ["報價單","Sales Quote","quotation","見積書","견적서","app:office.sales-quote"]:
    assert json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"][0]["tool"]["name"] == tool, query
print("128 筆六組跨頁試算、折扣進位、含稅拆分、精度與錯誤輸入通過")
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
flow = dict(calls=[call],outputs={"合計":{"from":0,"pointer":"/total"}})
report = json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))
assert report["result"] == {"合計":expected["total"]}
print("四語系搜尋、桌面權限、CLI、MCP、延遲載入與工作流程通過")
