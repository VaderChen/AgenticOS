"""用逐日檢查獨立核對扣款排程，包含分頁、桌面橋接和 Agent 權限。"""
from calendar import monthrange
from datetime import date
from decimal import Decimal
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "subscription_calendar"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    if fail:
        assert not proc.stdout and "私人測試資料" not in proc.stderr
    return proc.stdout


def schedule(req):
    return json.loads(run("--subscriptions", "-", data=encode(req)))


def oracle(year, rows):
    result = []
    for month in range(1, 13):
        last = monthrange(year, month)[1]
        for day in range(1, last+1):
            current = date(year, month, day)
            for index, row in enumerate(rows, 1):
                start = date.fromisoformat(row["start"])
                if current < start or current.isoformat() > row.get("through", "9999-12-31"):
                    continue
                if row["cycle"] == "weekly":
                    due = start.weekday() == current.weekday()
                else:
                    period = {"monthly": 1, "quarterly": 3, "yearly": 12}[row["cycle"]]
                    due = (month-start.month) % period == 0 and day == min(start.day, last)
                if due:
                    result.append(dict(row=index, date=current.isoformat(), name=row["name"].strip(),
                                       amount=f'{Decimal(row["amount"]):.2f}'))
    return result


def total(rows):
    return f'{sum(Decimal(row["amount"]) for row in rows):.2f}'


rows = [dict(name=" 同名 ", amount="0.10", start="0001-01-31", cycle="monthly"),
        dict(name="同名", amount="11.2", start="0001-05-31", cycle="quarterly"),
        dict(name="閏年", amount="10", start="1600-02-29", cycle="yearly"),
        dict(name="週繳", amount="999999999.99", start="0001-01-01", cycle="weekly"),
        dict(name="只扣一次", amount="0.01", start="2028-02-29", through="2028-02-29", cycle="weekly"),
        dict(name="跨年", amount="3.01", start="2027-11-30", through="2028-05-29", cycle="quarterly")]
for year in [1, 1900, 2000, 2027, 2028, 2100, 9999]:
    expected = oracle(year, rows)
    req = dict(year=year, items=rows, limit=19)
    first = report = schedule(req)
    combined = []
    while True:
        assert report["annual_total"] == report["subtotal"] == total(expected)
        assert report["groups"] == len(expected) and report["offset"] == len(combined)
        combined.extend(report["items"])
        if report["next_offset"] is None:
            break
        assert report["next_offset"] == len(combined)
        report = schedule(dict(req, offset=len(combined)))
        assert report["months"] == first["months"]
    assert combined == expected
    for month in range(1, 13):
        subset = [r for r in expected if int(r["date"][5:7]) == month]
        assert report["months"][month-1] == dict(month=month, count=len(subset), amount=total(subset))
        if year == 2028:
            selected = schedule(dict(req, month=month))
            assert selected["items"] == subset and selected["subtotal"] == total(subset)
            assert selected["annual_total"] == report["annual_total"]
print("7 個年度逐日比對、週期、閏年、跨年、月底、截止日、同日排序和分頁通過")
full = schedule(dict(year=2024, items=[rows[3]]*24, limit=50))
assert full["groups"] == 53*24 and full["next_offset"] == 50
zero = schedule(dict(year=2024, items=[rows[-1]]))
assert zero["groups"] == 0 and zero["annual_total"] == "0.00"
request = dict(year=2028, items=rows, month=2)
expected = schedule(request)
for invalid in [dict(year=0), dict(year=10000), dict(month=0), dict(month=13), dict(items=[]),
                dict(items=rows*5), dict(limit=0), dict(limit=51), dict(offset=9999), dict(path="/")]:
    run("--subscriptions", data=encode(dict(request, **invalid)), fail=True)
for invalid in [dict(cycle="daily"), dict(amount=1), dict(amount="0"), dict(amount="1.234"),
                dict(amount="1e2"), dict(amount="-2"), dict(start="1900-02-29"), dict(through="0001-01-30"),
                dict(name="x"*49), dict(name="\t"), dict(name="   "), dict(key="私人測試資料")]:
    run("--subscriptions", data=encode(dict(request, items=[dict(rows[0], **invalid)])), fail=True)
run("--subscriptions", data=encode(request)+" "*65536, fail=True)
assert json.loads(run("--subscriptions", encode(request))) == expected
for query in ["訂閱行事曆", "Subscription Calendar", "サブスクカレンダー", "구독 달력", "app:utilities.subscriptions"]:
    matches = json.loads(run("--find-tools", query, "--json", "--limit", "1"))["matches"]
    assert matches[0]["tool"]["name"] == tool, query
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
print("上限、格式檢查、四語系搜尋、桌面權限、CLI、MCP、延遲載入與工作流程通過")
