"""以獨立的數值範圍判斷核對遷移報告，另測桌面、CLI、Agent 範本和 MCP。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]
tool = "schema_migration"
flag = "--schema-migration"


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    p = subprocess.run([binary, *args], text=True, input=data, capture_output=True, timeout=20)
    assert bool(p.returncode) == fail, (args[:2], p.returncode, p.stderr[:200])
    assert "私人測試資料" not in p.stdout+p.stderr
    return p.stdout


def schema(lo, hi):
    return {"type":"object","required":["a/b~"],"properties":{
        "a/b~":{"type":"integer","minimum":lo,"maximum":hi}}}


def compare(req, *args, fail=False):
    return json.loads(run(flag, "-", *args, data=encode(req), fail=fail))


values = list(range(-3,25)) + [0,0,12,1,5]
samples = "\r\n\r\n".join(encode({"a/b~":n, "name":"私人測試資料"}) for n in values)
request = dict(before=schema(0,10), after=schema(1,20), samples_jsonl=samples,limit=5)
expected = compare(request)
states = [{(True, True):"passed",(False, False):"rejected",(True, False):"regressed",
           (False, True):"accepted"}[0<=v<=10,1<=v<=20] for v in values]
summary = {k:states.count(k) for k in set(states)}
summary.update(total=len(states),before_passed=sum(0<=v<=10 for v in values),
               after_passed=sum(1<=v<=20 for v in values))
for status in ("all","passed","accepted","regressed","rejected"):
    seen, offset = [], 0
    while offset is not None:
        page = compare(dict(request,filter=status,offset=offset))
        assert page["summary"] == summary and page["offset"] == len(seen)
        for row in page["items"]:
            value = values[(row["line"]-1)//2]
            for key, (lo,hi) in [("before",(0,10)),("after",(1,20))]:
                problem = None if lo<=value<=hi else dict(keyword="minimum" if value<lo else "maximum",pointer="/a~1b~0")
                assert row[key] == problem
            seen.append((row["line"],row["status"]))
        offset = page["next_offset"]
        assert offset is None or offset>page["offset"]
    assert seen == [(i*2+1,s) for i,s in enumerate(states) if status in ("all",s)]
    assert len(seen)==page["matched"]
print("空白行、原始行號、四種狀態、兩版規則、JSON Pointer 與分頁通過")
for mode in ("regression","change","failure"):
    page = compare(dict(request,filter="passed",offset=200), "--fail-on",mode,fail=True)
    assert not page["items"] and page["summary"]==summary
    compare(dict(request,before=True,after=True),"--fail-on",mode)
compare(dict(request,before=False,after=True),"--fail-on","regression")
compare(dict(request,before=False,after=True),"--fail-on","change",fail=True)
compare(dict(request,before=False,after=False),"--fail-on","change")
compare(dict(request,before=False,after=False),"--fail-on","failure",fail=True)
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for k in ["before","after"]:
        (root/k).write_text(encode(request[k]))
    flags = [flag,"--after",root/"after","--before",root/"before","--limit","5","--samples"]
    (root/"data").write_text(samples)
    assert json.loads(run(*flags,root/"data")) == json.loads(run(*flags,"-",data=samples)) == expected
    (root/"before").write_text('true,"after":false')
    assert not run(*flags,root/"data",fail=True)
for bad in [dict(filter="missing"),dict(offset=-1),dict(limit=17),dict(limit=0),dict(path="x"),
            dict(before={"$ref":"foreign"}),dict(after={"type":"unknown"}),dict(samples_jsonl="\n\t"),
            dict(samples_jsonl='1\n\n{"qty":1,"qty":2}'),dict(samples_jsonl="18446744073709551616"),
            dict(samples_jsonl='1\ninvalid'),dict(samples_jsonl="0"*65536)]:
    assert not run(flag,"-",data=encode(dict(request,**bad)),fail=True)
precise=compare(dict(before=True,after={"const":9007199254740993},samples_jsonl="9007199254740993\n9007199254740992"))
assert precise["items"][1]["after"]==dict(keyword="const",pointer="") and precise["summary"]["passed"]==1
wide=dict(required=["\u0001"*200])
offset=0
while offset is not None:
    page=compare(dict(before=wide,after=wide,samples_jsonl="{}\n"*30,offset=offset,limit=16))
    assert 0<len(page["items"])<16 and len(encode(page))<12288
    offset=page["next_offset"]
assert page["offset"]+len(page["items"])==30
print("跨頁退出條件、分檔輸入、錯誤隔離、數字精度與長路徑分頁通過")
for query in ["規格遷移測試","Schema Migration Test","スキーマ移行テスト","스키마 이전 테스트","app:development.schema-migration"]:
    matches=json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"]
    assert matches[0]["tool"]["name"]==tool,query
args=dict(request=encode(request))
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
flow=dict(calls=[call],outputs={"新拒絕":{"from":0,"pointer":"/summary/regressed"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"]=={"新拒絕":summary["regressed"]}
prompt=json.loads(run("--local-tool","--run-prompt","schema-migration","-","--allow",tool,data=encode(args)))
assert prompt["results"][0]["result"]==expected
print("四語搜尋、桌面權限、直接與按需 MCP、桌面 Agent、工作流程和範本呼叫通過")
