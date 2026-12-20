"""網路效能報表。比對 CLI、Agent、MCP、流程與錯誤處理，不連線。"""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

binary = sys.argv[1]
tool = "har_report"
flag = "--har-report"


def encode(x):
    return json.dumps(x, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    p = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=40)
    assert bool(p.returncode) == fail, (args[:2], p.stderr[:200])
    assert "PRIVATE" not in p.stdout + p.stderr
    return p.stdout


def row(start, ms, url="/v1/responses", method="POST", status=200, size=512):
    return dict(startedDateTime=f"2026-01-01T00:00:00.{start:03d}+08:00", time=ms,
                request=dict(method=method, url="https://user:PRIVATE@demo.test"+url+"?key=PRIVATE#PRIVATE",
                             headers=[{"name":"Cookie","value":"PRIVATE"}]),
                response=dict(status=status, bodySize=size, content={"text":"PRIVATE"}),
                timings=dict(blocked=-1, dns=0, connect=20, ssl=12, send=5, wait=ms-55, receive=30) if ms>55 else {})


def har(entries):
    return encode(dict(log=dict(version="1.2", entries=entries)))


def check(**kwargs):
    return json.loads(run(flag, "-", data=encode(kwargs)))


entries=[row(100,920.125),row(0,380,status=429),row(900,-1,"/test","GET",0,-1),
         row(110,700,"/v1/chat/completions"), row(20,90,"/v1/responses","GET",304,0)]
ignored=row(250,100)
ignored["request"]["url"]="data:text/plain,PRIVATE"
current=har([*entries,ignored])
baseline=har([row(200,820.125),row(0,850,"/v1/chat/completions"),row(0,20,"/missing","GET")])
req=dict(current=current,baseline=baseline,view="endpoints",slow_ms=800)
expected=check(**req)
s=expected["summary"]
assert s==dict(total=5,ignored=1,timed=4,p95_ms=920.125,span_ms=1020.125,span_partial=True,body_bytes="1536",
               unknown_sizes=1,failed=2,slow=1,ai=3,endpoints=4,regressed=1,added=2,missing=1,
               baseline_total=3,baseline_ignored=0,baseline_p95_ms=850),s
assert "demo.test" not in encode(expected) and "/v1/" not in encode(expected)
assert expected["items"][0]["delta_ms"]==100 and expected["items"][1]["delta_ms"]==-150
assert check(**req,increase_ms=101)["summary"]["regressed"]==0
assert check(**req,filter="missing")["items"][0]["baseline_total"]==1
assert check(**req,filter="failed")["matched"]==2
assert check(**req,filter="regressed")["items"]==expected["items"][:1]
result=check(current=current,show_paths=True)
assert result["items"][0]["target"]=="https://demo.test/v1/responses"
assert [x["index"] for x in result["items"]]==[2,5,1,4,3]
assert result["items"][2]["timings"]==dict(connect=20,tls=12,blocked=None,dns=0,send=5,wait=865.125,receive=30)
assert result["items"][-1]["ms"] is None and result["items"][-1]["body_bytes"] is None
assert result["items"][0]["endpoint"]==result["items"][2]["endpoint"]==1
assert check(current=current,endpoint=1)["matched"]==2
assert check(current=current,query="demo.test")["matched"]==0
assert check(current=current,query="demo.test",show_paths=True)["matched"]==5
assert check(current=current,filter="ai")["matched"]==3
assert check(current=har([]))["summary"]["p95_ms"] is None
assert check(current=har([row(n,n) for n in range(1,21)]))["summary"]["p95_ms"]==19
assert check(current=har([row(0,50),row(3,20)]))["summary"]["span_ms"]==50
assert check(current=har([row(0,100,"/v1/responses-PRIVATE")]))["summary"]["ai"]==0
for patch in [dict(time=-2),dict(timings=dict(ssl=-3)),dict(response={"bodySize":-50,"status":200}),
              dict(startedDateTime="PRIVATE"),dict(request=dict(method="!",url="http://PRIVATE"))]:
    assert not run(flag,data=encode(dict(current=har([{**row(1,20),**patch}]))),fail=True)
for more in [dict(slow_ms=0),dict(increase_ms=0),dict(filter="regressed"),dict(limit=21),dict(filter="missing"),
             dict(view="x"),dict(offset=8),dict(endpoint=0),dict(path="/PRIVATE")]:
    assert not run(flag,data=encode(dict(current=current,**more)),fail=True)
with tempfile.TemporaryDirectory() as tmp:
    base=Path(tmp,"base.har")
    base.write_text(baseline)
    for mode in ["regression","failure","missing","slow"]:
        r=run(flag,"--current","-","--baseline",str(base),"--fail-on",mode,"--slow-ms","800",
              "--filter","all","--query","unmatched",data=current,fail=True)
        assert json.loads(r)["summary"]==s and not json.loads(r)["items"]
    assert not run(flag,"--current","-","--fail-on","regression",data=current,fail=True)
    assert not run(flag,"--current","-","--baseline","-",data=current,fail=True)
    large=har([row(i,500) for i in range(900)])
    assert not run(flag,data=encode(dict(current=large)),fail=True)
    assert json.loads(run(flag,"--current","-","--offset","898",data=large))["items"][1]["index"]==900
long=har([row(i,1100,"/"+"a"*700+str(i)) for i in range(36)])
offset,indices=0,[]
while offset is not None:
    page=check(current=long,show_paths=True,offset=offset,limit=20)
    assert len(encode(page).encode())<12288 and all(x["truncated"] for x in page["items"])
    indices.extend(x["index"] for x in page["items"])
    offset=page["next_offset"]
assert indices==list(range(1,37))
print("請求時間軸、重疊、精度、缺值、P95、指定方法與端點、匿名、長路徑續頁、大檔及退出條件通過")
for query in ["網路效能分析","Network Performance","ネットワーク性能分析","네트워크 성능 분석","app:development.har-report"]:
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
flow=dict(calls=[call],outputs={"P95變慢":{"from":0,"pointer":"/summary/regressed"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"]=={"P95變慢":1}
prompt=json.loads(run("--local-tool","--run-prompt","har-review","-","--allow",tool,data=encode(args)))
assert prompt["results"][0]["result"]==expected
print("四語搜尋、桌面授權、MCP、按需工具、桌面 Agent、流程和工作範本通過")
