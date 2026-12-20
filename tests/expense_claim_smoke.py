"""以獨立的十進位計算驗證代墊費用、缺憑證、預支款及本機介面。"""
from decimal import Decimal
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "expense_claim"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    if fail:
        assert not proc.stdout and "測試私人資料" not in proc.stderr
    return proc.stdout


def calculate(req):
    return json.loads(run("--expense-claim", "-", data=encode(req)))


rows = []
company = eligible = pending = Decimal(0)
for n in range(128):
    amount = Decimal(12345*n+17)/100
    payer = "company" if n % 4 == 1 else "personal"
    receipt = f"T{n:03d}" if n % 3 else ""
    rows.append(f"2028-02-29\t車票{n}\t{amount}\t{payer}\t{receipt}")
    if payer == "company":
        company += amount
    elif receipt:
        eligible += amount
    else:
        pending += amount
for advance in [Decimal("0"), eligible, eligible + Decimal("0.01")]:
    items = []
    while True:
        report = calculate(dict(rows="\r\n".join(rows), advance=str(advance), limit=17, offset=len(items)))
        for key, amount in dict(total=company+eligible+pending,personal=eligible+pending,company=company,
                                pending=pending,eligible=eligible,due=max(0,eligible-advance),
                                refund=max(0,advance-eligible)).items():
            assert report[key] == f"{amount:.2f}", (key, report)
        assert report["missing"] == 43 and report["groups"] == 128
        items.extend(report["items"])
        if report["next_offset"] is None:
            break
        assert report["next_offset"] == len(items)
    assert [v["row"] for v in items] == list(range(1,129))
request = dict(rows="2028-02-29\t高鐵車票\t650\tpersonal\tA-001\n2028-02-29\t住宿\t1800\tcompany\tH-007\n2028-03-01\t計程車\t180\tpersonal",
               claimant="小林", project="展場勘查", advance="500", currency="twd")
expected = calculate(request)
assert expected["due"] == "150.00" and expected["currency"] == "TWD"
assert expected["items"][2]["status"] == "pending"
assert calculate(dict(request, rows=request["rows"]+"\tB"))["due"] == "330.00"
assert json.loads(run("--expense-claim", encode(request))) == expected
for invalid in ["", "2026-02-29\tA\t1\tpersonal", "2028-02-29\t\t1\tcompany",
                "2028-02-29\tA\t1\tpersonal\tX\tY", "2028-02-29\tA\t1\tunknown",
                "2028-02-29\tA\t1\tpersonal\n"*129,
                request["rows"]+"\t h-007 ", " " * 65536]:
    run("--expense-claim", "-", data=encode(dict(rows=invalid)), fail=True)
for amount in ["0", "0.001", "-3", "1e3", "1000000000"]:
    run("--expense-claim", "-", data=encode(dict(rows=f"2028-01-01\t測試私人資料\t{amount}\tpersonal")), fail=True)
for extra in [dict(advance="-0.01"),dict(currency="美元"),dict(offset=4),dict(limit=0),
              dict(limit=51),dict(claimant="A\nB"),dict(測試私人資料=True)]:
    run("--expense-claim", "-", data=encode(dict(request,**extra)), fail=True)
for query in ["費用報銷","Expense Claim","reimbursement","経費精算","경비 정산","app:office.expense-claim"]:
    assert json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"][0]["tool"]["name"] == tool, query
print("128 筆跨頁、預支款三種結算、缺件、重複憑證及無效輸入通過")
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
flow = dict(calls=[call],outputs={"應補":{"from":0,"pointer":"/due"}})
report = json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))
assert report["result"] == {"應補":expected["due"]}
print("四語系搜尋、桌面權限、CLI、MCP、延遲載入與工作流程通過")
