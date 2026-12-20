"""用固定日期逐日核對帳齡，確認分頁、明細與桌面／MCP 共用同一份報告。"""
import json
import subprocess
import sys
from datetime import date, timedelta

binary = sys.argv[1]
private = "PRIVATE_INVALID_FIELD"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def call(*args, data=None, fail=False):
    process = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=15)
    assert bool(process.returncode) == fail, (args, process.stderr[:160])
    assert private not in process.stdout+process.stderr
    return process.stdout


base = date(2028, 3, 1)
days = [-1, 0, 1, 30, 31, 60, 61, 90, 91, 150]
lines = [f'甲,{i:04},{base-timedelta(days=age)},10.05,1.03' for i,age in enumerate(days)]
lines += ['"乙,丙",0001,2028-02-29,7.50', '丁,01,2027-01-01,1,1']
source = dict(as_of=str(base), data="\ufeff"+"\r\n".join(lines))


def report(fail=False, **opts):
    out = call("--aging-report", "-", data=encode(dict(source, **opts)), fail=fail)
    if not fail:
        return json.loads(out)


full = report()
assert full["summary"] == dict(billed="109.00", paid="11.30", outstanding="97.70", overdue="79.66",
                               max_days_overdue=150, earliest_due=str(base-timedelta(days=150)),
                               open_count=11, settled_count=1)
assert [b["count"] for b in full["buckets"]] == [2,3,2,2,2]
assert full["items"][0]["name"] == "甲" and full["items"][1]["name"] == "乙,丙"
assert all("invoice" not in item for item in full["items"])
for period in full["buckets"]:
    group = report(bucket=period["id"], group="invoice")
    assert group["summary"] == full["summary"] and group["buckets"] == full["buckets"]
    assert len(group["items"]) == period["count"]
assert report(group="invoice", bucket="current")["items"][0]["invoice"] == "0001"
page1 = report(limit=1)
assert page1["next_offset"] == 1 and page1["groups"] == 2
assert page1["items"] + report(offset=1)["items"] == full["items"]
assert report(data="甲\t01\t2028-02-29\t100.45\t100.45", format="tsv")["groups"] == 0
assert report(data="甲,1,2028-02-29,999999999.99,999999999.98")["summary"]["overdue"] == "0.01"
for row in ["A,1,2026-02-29,8","A,1,2028-02-20,3,4","A,1,2028-02-20,-3",
            "A,1,2028-02-20,3.444","A,1,2028-02-20,0", "A, ,2028-02-20,1",
            "A,1,2028-02-20,1\n A ,1,2028-03-01,8", "A,1,2028-02-20,1,0,extra", private]:
    report(fail=True, data=row)
for opts in [dict(as_of="2028-2-29"),dict(bucket="unknown"),dict(group="id"),dict(offset=3),
             dict(limit=0),dict(format="json"),dict(limit=51),dict(data="x"*65536)]:
    report(fail=True, **opts)
print("帳齡分界、跨閏日、金額、已結清、重複單號、期別篩選與分頁通過")
args = dict(request=encode(source))
job = dict(name="aging_report",arguments=args)
assert "cli.aging_report" in call("--find-tools","app:office.aging")
assert json.loads(call("--local-tool","aging_report",data=encode(args))) == full
assert json.loads(call("--local-tool","--run-prompt","aging-review","-",data=encode(args)))["results"][0]["result"] == full
call("--local-tool","aging_report","--deny","aging_report",data=encode(args),fail=True)
rpc = dict(method="tools/call", id=2, params=job, jsonrpc="2.0")
assert json.loads(call("--local-tool","--analysis-request",data=encode(rpc)))["result"]["structuredContent"] == full
plan = dict(calls=[dict(job,expect=[dict(pointer="/summary/overdue",equals="79.66")])],
            outputs=dict(amount={"from":0,"pointer":"/summary/outstanding"}),
            output_schema=dict(type="object",required=["amount"]))
assert json.loads(call("--local-tool","--calculate-flow",data=encode(plan)))["result"]==dict(amount="97.70")
for extra in [[],["--defer-tools"]]:
    target = dict(name="agenticos.call",arguments=job) if extra else job
    messages=[dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
              dict(method="notifications/initialized"),dict(rpc,params=target),
              dict(method="agenticos/calculateFlow",id=3,params=plan),
              dict(method="prompts/list",id=4,params={})]
    replies=call("--mcp","--allow","aging_report",*extra,data="".join(encode(dict(msg,jsonrpc="2.0"))+"\n" for msg in messages))
    data={r["id"]:r["result"] for r in map(json.loads,replies.splitlines())}
    assert data[2]["structuredContent"]==full
    assert data[3]["result"]==dict(amount="97.70")
    assert [p["name"] for p in data[4]["prompts"]]==["aging-review"]
print("帳齡桌面、CLI、範本、一般與按需 MCP、純計算流程與權限檢查通過")
