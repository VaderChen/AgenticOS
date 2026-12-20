"""比對 .env 報表、檔案模式、MCP、預檢及工作流程，不使用真實環境值。"""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import subprocess
import sys

exe = sys.argv[1]
mac = "--mac" in sys.argv
tool = "env_compare"
marker = "不得外洩的測試值"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([exe, *args], input=data, capture_output=True, text=True, timeout=30)
    assert marker not in proc.stdout + proc.stderr
    assert bool(proc.returncode) == fail, (args[0], proc.returncode, proc.stderr[:200])
    return proc.stdout


def compare(**args):
    return json.loads(run("--env-compare", "-", data=encode(args)))


base = "\ufeff# demo\r\n export A = 'xx#yy' # 1\r\nB=10\nC=2\nexport D=one\nE=on\nF=''\nG=3"
target = 'A=xx#yy\nB=11  # 2\nD="one"\nE=off\nF= # blank\nZ=' + marker + '\n  export E=on\nG=""'
request = dict(base=base, target=target)
expected = compare(**request)
assert expected["summary"] == dict(missing=1,extra=1,same=4,changed=2,duplicates=1,empty=2,review=6,total=8)
items = expected["items"]
assert items[4] == dict(name="E",status="same",base_lines=[6],target_lines=[4,7],target_empty=False,duplicate=True)
assert items[0]["base_lines"] == [2]
assert [r["name"] for r in compare(**request,filter="review")["items"]] == list("BCEFGZ")
for state, keys in {"same":"ADEF","missing":"C","extra":"Z","changed":"BG","empty":"FG","duplicates":"E"}.items():
    filtered = compare(**request, filter=state)
    assert filtered["summary"] == expected["summary"]
    assert [r["name"] for r in filtered["items"]] == list(keys)
assert compare(base='V="1=2 #x"\nQ="a\\"b"\nD=$HOME\nexport=1',target="V='1=2 #x'\nQ=a\"b\nD='$HOME'\nexport = 1")["summary"]["same"] == 4
assert compare(base="V=' x '\nKey=1",target="V=x\nKEY=1")["summary"]["review"] == 3
assert compare(base="X=1")["summary"]["missing"] == 1
assert compare(target="X=1")["summary"]["extra"] == 1
for bad in [dict(base=marker),dict(base="X='"+marker),dict(base="X=1\0"),dict(base="9X=1"),
            dict(base="X='ok' "+marker),dict(base="Y=1\n"*513),dict(target="X="+"a"*65536),
            dict(base=None),dict(limit=0),dict(limit=51),dict(offset=9),dict(filter=marker),
            {marker:"invalid"},dict(base="A"*65+"=1"),dict(target="",base=" # empty\n")]:
    assert not run("--env-compare",data=encode(dict(request,**bad)),fail=True)
with TemporaryDirectory() as tmp:
    a,b = Path(tmp)/".env.base",Path(tmp)/".env.target"
    a.write_text(base, encoding="utf-8")
    b.write_text(target, encoding="utf-8")
    assert json.loads(run("--env-compare","--files",a,b)) == expected
    # 即使畫面只篩選相同項，命令的退出狀態仍應反映整組資料。
    blocked = json.loads(run("--env-compare","--files",a,b,"same","1","--fail-on","missing", fail=True))
    assert blocked["offset"] == 1 and blocked["summary"] == expected["summary"]
    assert json.loads(run("--env-compare","--files",a,a,"--fail-on","missing"))["summary"]["same"] == 7
    assert not run("--env-compare","--files",tmp,b,fail=True)
dense = "A=1\n"*450 + "".join("K%02d"%i + "x"*61 + "=x\n" for i in range(62))
offset = 0
seen = []
while offset is not None:
    result = compare(base=dense, target=dense, offset=offset, limit=50)
    assert len(encode(result).encode()) + 38 <= 16384
    seen.extend(r["name"] for r in result["items"])
    if not offset:
        assert result["items"][0]["base_lines"] == list(range(1,451))
    offset = result["next_offset"]
assert len(seen) == len(set(seen)) == 63
print("引號、註解、重複定義、空值、檔案、檢查退出狀態、輸入邊界及分頁通過")
if not mac:
    for query in ["環境設定比對","Compare .env Files","環境設定の比較","환경 설정 비교","app:development.env-compare","dotenv"]:
        assert json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"][0]["tool"]["name"] == tool, query
call = dict(name=tool, arguments=dict(request=encode(request)))
assert json.loads(run("--local-tool",tool,data=encode(call["arguments"]))) == expected
if not mac:
    msg = dict(jsonrpc="2.0",id=3,method="tools/call",params=call)
    for flag in ["--allow","--deny"]:
        result = json.loads(run("--local-tool","--analysis-request",flag,tool,data=encode(msg)))["result"]
        if flag == "--allow":
            assert result["structuredContent"] == expected
        else:
            assert result["isError"] and "structuredContent" not in result
for mode in [["--allow",tool], ["--allow",tool,"--defer-tools"]] + ([] if mac else [["--desktop-agent"]]):
    params = dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire = [dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(method="agenticos/checkTools",id=2,params=dict(calls=[call],check_values=True)),
            dict(method="tools/call",id=3,params=params)]
    replies = run("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    results = {m["id"]:m for m in map(json.loads,replies.splitlines())}
    assert results[2]["result"]["results"][0]["value_check"]["status"] == "valid"
    assert results[3]["result"]["structuredContent"] == expected
flow = dict(calls=[call],outputs={"待檢查":{"from":0,"pointer":"/summary/review"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"] == {"待檢查":6}
print("CLI、本機工具、MCP、預檢、延遲載入及工作流程結果一致")
