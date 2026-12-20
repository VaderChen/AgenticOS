"""以固定案例交叉檢查 JUnit 報告、CI 退出狀態、桌面授權、MCP 和工作流程。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary=sys.argv[1]
tool="junit_report"
flag="--junit-report"

def encode(value):
    return json.dumps(value,ensure_ascii=False,separators=(",",":"))

def run(*args,data="",fail=False):
    proc=subprocess.run([binary,*args],input=data,text=True,capture_output=True,timeout=30)
    assert bool(proc.returncode)==fail,(args[:2],proc.stderr[:150])
    assert "私人測試資料" not in proc.stdout+proc.stderr
    return proc.stdout

def suite(text):
    return '<testsuites xmlns="urn:junit"><testsuite name="A"><testsuite name="內層">\n'+text+'\n</testsuite></testsuite></testsuites>'

def case(name,body="",t=""):
    return f'<testcase name="{name}" classname="Store" time="{t}">{body}</testcase>'

def check(req):
    return json.loads(run(flag,"-",data=encode(req)))

baseline=suite("\n".join([case("pay","","0.1"),case("buy","<failure/>"),case("same","","0.156"),
    case("omit"),case("dup"),case("dup","<error/>"),case("skip"),case("untimed")]))
current=suite("\n".join([case("pay",'<failure message="409 &amp; 404">私人測試資料</failure>',"1.2"),
    case("buy"),case("same","","0.256"),case("dup"),case("dup","<failure/><error>中斷</error>"),
    case("skip","<skipped/>"),case("untimed","","100"),case("new","<failure/>")]))
req=dict(current=current,baseline=baseline)
expected=check(req)
summary=expected["summary"]
assert summary==dict(total=8,passed=4,failed=3,errors=1,skipped=1,baseline_total=8,regressed=1,
                     fixed=1,missing=1,added=1,slower=1),summary
items=expected["items"]
assert [it["name"] for it in items]==["pay","buy","same","dup","dup","skip","untimed","new","omit"]
assert all("message" not in it for it in items)
assert items[0]["line"]==2 and items[-1]["before_line"]==5
assert items[4]["occurrence"]==2 and items[4]["status"]=="error" and items[4]["before"]=="error"
assert items[2]["slower"] and items[2]["delta_ms"]==100
assert items[-1]["line"] is None and items[-1]["status"] is None
assert check(dict(req,slow_ms=101))["summary"]["slower"]==0
assert check(dict(req,filter="regressed",details=True))["items"][0]["message"]=="409 & 404"
assert [x["name"] for x in check(dict(req,query="PAY"))["items"]]==["pay"]
assert check(dict(req,query="內層"))==expected
assert check(dict(current=current))["summary"]["added"]==0
for f in ["regressed","fixed","missing","added","slower","skipped","failed"]:
    page=check(dict(req,filter=f,limit=1))
    assert page["summary"]==summary and page["matched"]==summary[f]
assert check(dict(current=suite(""),baseline=baseline))["summary"]["missing"]==8
for invalid in ["<!DOCTYPE testsuite><testsuite/>","<other/>","<testsuite><testcase/></testsuite>",
                suite(case("neg","","-1")),suite(case("nan","","NaN")),suite("<failure/>"),"<testsuite>"]:
    run(flag,"-",data=encode(dict(current=invalid)),fail=True)
for invalid in [dict(req,slow_ms=0),dict(req,limit=31),dict(req,unknown=True),dict(req,query="pay",offset=2)]:
    run(flag,"-",data=encode(invalid),fail=True)
with tempfile.TemporaryDirectory() as folder:
    base=Path(folder)/"before.xml"
    base.write_text(baseline)
    for condition in ["failure","regression","slower","missing"]:
        result=json.loads(run(flag,"--current","-","--baseline",str(base),"--query","absent",
                              "--fail-on",condition,data=current,fail=True))
        assert result["summary"]==summary and result["items"]==[]
    large=suite("".join(case(str(i)) for i in range(3500)))
    page=json.loads(run(flag,"--current","-","--offset","3498",data=large))
    assert [x["name"] for x in page["items"]]==["3498","3499"]
    run(flag,"--current","-","--fail-on","regression",data=large,fail=True)
large=suite("".join(case("大"*300+str(i)) for i in range(29)))
offset=0
collected=[]
while offset is not None:
    page=check(dict(current=large,offset=offset,limit=30))
    assert 0<len(page["items"])<29 and len(encode(page).encode())<12288
    collected.extend(x["name"] for x in page["items"])
    offset=page["next_offset"]
assert collected==["大"*300+str(i) for i in range(29)]
print("套件、同名案例、錯誤優先、時間、略過、缺少、長列、自動分頁與 CI 條件通過")
for query in ["測試報告","JUnit Test Report","JUnit テストレポート","JUnit 테스트 보고서","app:development.junit-report"]:
    result=json.loads(run("--find-tools",query,"--json","--limit","1"))
    assert result["matches"][0]["tool"]["name"]==tool,query
args=dict(request=encode(req))
call=dict(name=tool,arguments=args)
assert json.loads(run("--local-tool",tool,data=encode(args)))==expected
for perm in ["--allow","--deny"]:
    msg=dict(jsonrpc="2.0",id=1,method="tools/call",params=call)
    result=json.loads(run("--local-tool","--analysis-request",perm,tool,data=encode(msg)))["result"]
    if perm=="--allow":
        assert result["structuredContent"]==expected
    else:
        assert result["isError"] and "structuredContent" not in result
for mode in [["--allow",tool],["--allow",tool,"--defer-tools"],["--desktop-agent"]]:
    params=dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire=[dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
          dict(method="notifications/initialized"),dict(method="tools/call",id=2,params=params)]
    reply=run("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"]==expected
flow=dict(calls=[call],outputs={"新失敗":{"from":0,"pointer":"/summary/regressed"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"]=={"新失敗":1}
prompt=json.loads(run("--local-tool","--run-prompt","junit-review","-","--allow",tool,data=encode(args)))
assert prompt["results"][0]["result"]==expected
print("四語搜尋、桌面授權、MCP、按需工具、桌面 Agent、流程和工作範本通過")
