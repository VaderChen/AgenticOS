"""執行時間軸。比對 CLI、Agent、MCP、流程與錯誤處理，不連線。"""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

binary = sys.argv[1]
tool = "trace_report"
flag = "--trace-report"


def encode(x):
    return json.dumps(x, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    p = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=40)
    assert bool(p.returncode) == fail, (args[:2], p.stderr[:200])
    assert "PRIVATE" not in p.stdout + p.stderr
    return p.stdout



def x(name, start, duration, tid=1, pid=1):
    return dict(ph="X", ts=start, dur=duration, pid=pid, tid=tid, name=name, cat="UI",args=dict(secret="PRIVATE"))


def check(**args):
    return json.loads(run(flag, "-", data=encode(args)))


events=[dict(ph="B",ts=2500000000,pid=1,tid=1,name="Frame",cat="UI"),
        x("Paint",2500001000,17000), x("Layout",2500001500,2500.5),
        x("Paint",2500002000,6000,1,2), x("Paint",2500003000,1000,2),
        dict(ph="E", ts=2500020000,tid=1,pid=1), dict(ph="M",args=dict(secret="PRIVATE")),
        x("Save",2500025000,5000)]
now=encode(dict(traceEvents=events))
old=encode([x("Paint",0,14000),x("Frame",25000,20000),x("Old",50000,200)])
req=dict(current=now,baseline=old)
expected=check(**req)
s=expected["summary"]
assert [s[k] for k in ("total","groups","threads","ignored","slow","unpaired","regressed","missing")]==[6,4,3,1,2,0,1,1],s
assert (s["span_us"],s["busy_us"],s["thread_us"])==(30000,25000,32000)
items=expected["items"]
assert [v["self_us"] for v in items]==[3000,14499.5,2500.5,6000,1000,5000],items
assert [v["parent"] for v in items]==[None,1,2,None,None,None]
assert [v["depth"] for v in items]==[0,1,2,0,0,0]
assert check(**req,view="threads")["items"][0]["busy_us"]==25000
assert check(**req,track=2)["items"]==items[3:4]
group,=check(**req,view="groups",filter="regressed")["items"]
assert (group["name"],group["total"],group["delta_us"],group["self_us"])==("Paint",3,3000,21499.5)
assert check(**req,group=group["group"])["matched"]==3
assert check(**req,view="groups",filter="missing")["items"][0]["name"]=="Old"
assert check(**req,filter="slow")["matched"]==2
assert check(**req,filter="regressed")["matched"]==3
assert check(**req,query="LAYOUT")["items"]==items[2:3]
assert "Paint" not in encode(check(**req,redact=True))
assert check(**req,view="groups",increase_us=3001)["summary"]["regressed"]==0
assert check(current=encode([x("A",v*100,v) for v in range(1,21)]),view="groups")["items"][0]["p95_us"]==19
assert check(current=encode([x("外",0,10),x("內",0,10),x("零",5,0)]))["items"][0]["self_us"]==0
cross=encode([x("A",0,400),x("B",200,400),x("C",100,100,2),dict(ph="E",pid=1,tid=2,ts=500),
              dict(ph="B",name="unpaired",pid=1,tid=2,ts=600)])
bad=check(current=cross)
assert bad["summary"]["ambiguous_threads"]==1 and bad["summary"]["unpaired"]==2
assert bad["summary"]["busy_us"]==600 and bad["summary"]["thread_us"]==700
assert [row["self_us"] for row in bad["items"]]==[None,100,None]
assert check(current=cross,view="groups")["items"][0]["self_us"] is None
assert check(current=encode({"profile":[{"elapsed_us":8},{"elapsed_us":25}],"result":"PRIVATE"}))["items"][1]["start_us"]==8
large_start=1_700_000_000_000_000
assert check(current=encode([x("A",large_start,1),x("B",large_start+1,1)]))["summary"]["span_us"]==2
assert check(current=old,baseline=cross)["summary"]["incomplete"]
for invalid in (dict(current=encode([x("A","PRIVATE",2)])),dict(current="[]"),dict(current=encode([x("negative",1,-1)])),dict(current='{"traceEvents":[{}]}'),
                dict(current="!"),dict(current=encode([dict(ph="B",pid=0,tid=0,ts=1,name="oops")])),
                dict(current=now,filter="regressed"),dict(current=now,view="threads",group=1),
                dict(current=now,filter="missing"),dict(current=now,redact=True,query="Paint"),
                dict(current=now,group=0),dict(current=now,track=999),dict(current=now,limit=21),
                dict(current=now,offset=20),dict(current=now,slow_us=0),dict(current=now,typo=True)):
    run(flag,"-",data=encode(invalid),fail=True)
offset=0
seen=[]
long=encode([dict(ph="X",name="時間"*119,pid=1,tid=1,ts=i,dur=1) for i in range(52)])
while offset is not None:
    page=check(current=long,offset=offset,limit=20)
    assert len(encode(page).encode())<12288 and page["items"] and all(v["truncated"] for v in page["items"])
    seen.extend(x["index"] for x in page["items"])
    offset=page["next_offset"]
assert seen==list(range(1,53))
with tempfile.TemporaryDirectory() as folder:
    path=Path(folder)/"current.json"
    path.write_text(now)
    for reason in ["regression","slow","missing"]:
        out=run(flag,"--current",str(path),"--baseline","-","--query","absent","--fail-on",reason,data=old,fail=True)
        assert json.loads(out)["summary"]==s and not json.loads(out)["items"]
    assert json.loads(run(flag,"--current","-","--fail-on","incomplete",data=cross,fail=True))==bad
    run(flag,"--current","-","--baseline","-",data=old,fail=True)
    run(flag,"--current","-","--fail-on","regression",data=old,fail=True)
    assert json.loads(run(flag,"--current","-","--view","threads","--filter","slow",data=now))["matched"]==1
    large=encode([x("same",i*10,8) for i in range(10000)])
    path.write_text(large)
    assert json.loads(run(flag,"--current",str(path)))["summary"]["busy_us"]==80000
    run(flag,"-",data=encode(dict(current=large)),fail=True)
    path.write_text("["+','.join(['{"ph":"I"}']*65537)+"]")
    run(flag,"--current",str(path),fail=True)
print("巢狀、重疊、交錯、時間精度、分頁、隱私、P95、基準缺漏、檔案大小、退出條件通過")
if sys.argv[2:]==["--apple"]:
    assert json.loads(run("--local-tool",tool,data=encode(dict(request=encode(req)))))==expected
    print("Mac App 直接命令與本機工具通過")
    sys.exit(0)
for query in ["執行時間軸","Execution Timeline","実行タイムライン","실행 타임라인","app:development.trace-report"]:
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
flow=dict(profile=True,calls=[call],outputs={"P95變慢":{"from":0,"pointer":"/summary/regressed"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"]=={"P95變慢":1}
prompt=json.loads(run("--local-tool","--run-prompt","trace-review","-","--allow",tool,data=encode(args)))
assert prompt["results"][0]["result"]==expected
print("四語搜尋、桌面授權、MCP、按需工具、桌面 Agent、流程和工作範本通過")

flow_result=run("--local-tool","--calculate-flow",data=encode(flow))
profile=check(current=flow_result)
assert profile["summary"]["format"]=="profile" and profile["summary"]["total"]==1
assert profile["summary"]["busy_us"]==json.loads(flow_result)["profile"][0]["elapsed_us"]
print("實際純計算流程的 profile 匯入通過")
