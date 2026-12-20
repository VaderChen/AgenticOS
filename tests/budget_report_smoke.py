"""核對預算執行分析各入口、金額邊界與權限。"""
import json
import subprocess
import sys

binary = sys.argv[1]
private = "PRIVATE_INVALID_FIELD"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def call(*args, data=None, fail=False):
    process = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=15)
    assert bool(process.returncode) == fail, (args, process.stderr[:160])
    assert private not in process.stdout+process.stderr
    return process.stdout


source = dict(data='\ufeff"甲,乙",100,120,30\r\n丙,250,170,30\r\n丁,400,350,50')


def report(fail=False, **opts):
    out = call("--budget-report", "-", data=encode(dict(source, **opts)), fail=fail)
    if not fail:
        return json.loads(out)


full = report()
assert full["summary"] == dict(budget="750.00", actual="640.00", committed="110.00",
    remaining="0.00", status="exact", utilization="100.00", groups=3, over_amount="50.00", over_count=1)
for i, status in enumerate(["over", "exact", "under"]):
    filtered = report(status=status)
    assert filtered["summary"] == full["summary"]
    assert filtered["items"] == [full["items"][i]]
first = report(limit=1)
assert first["items"] + report(offset=first["next_offset"])["items"] == full["items"]
assert report(data="甲\t0\t0.01\n 甲\t0.02\t0.01",format="tsv")["items"][0]["status"] == "exact"
assert report(data="甲,0,1")["summary"]["utilization"] is None
assert report(data="甲,0.01,999999999.99,999999999.99")["summary"]["utilization"] == "19999999999800.00"
for row in ["甲,1,1,1,1", "甲,1", " ,1,0", "甲,-1,0", "甲,0,0.001", "甲,1,0,x", private]:
    report(fail=True, data=row)
for opts in [dict(format="xml"),dict(status="any"),dict(offset=4),dict(limit=0),
             dict(limit=51),dict(extra=1),dict(data="x"*65536),dict(data="a,1,1\n"*4097)]:
    report(fail=True, **opts)
print("預算金額、分組、排序、篩選與分頁通過")
args = dict(request=encode(source))
job = dict(name="budget_report",arguments=args)
assert "cli.budget_report" in call("--find-tools","app:office.budget")
assert json.loads(call("--local-tool","budget_report",data=encode(args))) == full
assert json.loads(call("--local-tool","--run-prompt","budget-review","-",data=encode(args)))["results"][0]["result"] == full
call("--local-tool","budget_report","--deny","budget_report",data=encode(args),fail=True)
rpc = dict(method="tools/call", id=2, params=job, jsonrpc="2.0")
assert json.loads(call("--local-tool","--analysis-request",data=encode(rpc)))["result"]["structuredContent"] == full
plan = dict(calls=[dict(job,expect=[dict(pointer="/summary/over_amount",equals="50.00")])],
            outputs=dict(amount={"from":0,"pointer":"/summary/remaining"}),
            output_schema=dict(type="object",required=["amount"]))
assert json.loads(call("--local-tool","--calculate-flow",data=encode(plan)))["result"]==dict(amount="0.00")
for extra in [[],["--defer-tools"]]:
    target = dict(name="agenticos.call",arguments=job) if extra else job
    messages=[dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
              dict(method="notifications/initialized"),dict(rpc,params=target),
              dict(method="agenticos/calculateFlow",id=3,params=plan),
              dict(method="prompts/list",id=4,params={})]
    replies=call("--mcp","--allow","budget_report",*extra,data="".join(encode(dict(msg,jsonrpc="2.0"))+"\n" for msg in messages))
    data={r["id"]:r["result"] for r in map(json.loads,replies.splitlines())}
    assert data[2]["structuredContent"]==full
    assert data[3]["result"]==dict(amount="0.00")
    assert [p["name"] for p in data[4]["prompts"]]==["budget-review"]
print("預算桌面、CLI、範本、一般與按需 MCP、純計算流程與權限檢查通過")
