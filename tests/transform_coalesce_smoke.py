"""驗證備選欄位的路徑、精度、逐列輸出、錯誤與兩種 MCP 入口。"""
import json
import subprocess
import sys


def command(args, text, ok=True):
    proc = subprocess.run([sys.argv[1], *args], input=text, text=True, capture_output=True, timeout=10)
    if ok:
        assert proc.returncode == 0, proc.stderr
    else:
        assert proc.returncode and not proc.stdout, proc
    return proc.stdout


def choose(*paths, **options):
    return dict(op="coalesce", pointers=paths, **options)


def run(text, *steps, ok=True):
    return command(["--transform", json.dumps(steps)], text, ok).rstrip("\n")


step = choose("/old/name", "/rows/1", "/a~1b/~0", "/other", skip_empty=True)
source = '{"old":null,"rows":[],"a/b":{"~":900719925474099312345},"other":1}'
assert run(source, step) == "900719925474099312345"
assert run('{"old":null,"rows":[0,1.2300e+07]}', step) == "1.2300e+07"
for value in ("false", "0", '"007"', '" "'):
    assert run('{"other":' + value + '}', step) == value
for value in ('""', '[ ]', '{  }'):
    data = '{"rows":[0,' + value + '],"other":false}'
    assert run(data, step) == 'false'
    assert run(data, choose("/rows/1", "/other")) == value
assert run('{"a":"hello"}', choose("/a"), dict(op="select", pointer="")) == 'hello'
assert run("null", choose("", default_json='{"rows":[]}')) == '{"rows":[]}'
assert run("{}", choose("/n", default_json="null")) == "null"
rows = '{"items":[{"name":"甲"},{"alias":"乙"},{}]}'
for mode in ("array", "jsonl"):
    records = rows if mode == "array" else rows+"\n\n"+rows
    plan = choose("/name", "/alias", default_json='"未命名"', rows_pointer="/items", **{"from":mode})
    assert json.loads(run(records, plan)) == ["甲", "乙", "未命名"] * (1 if mode == "array" else 2)
assert run('{"rows":[],"backup":[3,1,2]}', choose("/rows","/backup",skip_empty=True),
           dict(op="rank",pointer="",limit=2)) == "[3,2]"
for invalid in (choose(), choose(*(["/v"]*17)), choose("/v", "bad"), choose("/v", "/~3"),
                choose("/v", rows_pointer="/a"), choose("/v", default_json="bad"),
                choose("/v", call_id="foreign"), choose("/missing")):
    run('{"v":0}',invalid,ok=False)
for bad in ('{"v":0,"v":1}', '{"v":0}x', '[]'):
    run(bad, choose("/v",default_json="0"),ok=False)
run('{"s":false}', choose("/s/v",default_json="0"),ok=False)
run('[{"v":1},{}]',choose("/v",**{"from":"array"}),ok=False)
run('[{}'+',{}'*1024+']',choose("/v",default_json=json.dumps("a"*260),**{"from":"array"}),ok=False)


def mcp(deferred, params):
    calls = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),dict(id=2,method="tools/list"),
             dict(id=3,method="tools/call",params=params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in calls)
    out = command(["--mcp","--allow","regex_test,data_pipeline"] + (["--defer-tools"] if deferred else []),wire)
    results = {msg["id"]:msg for msg in map(json.loads,out.splitlines())}
    if deferred:
        spec = next(t for t in results[2]["result"]["tools"] if t["name"]=="agenticos.call")
        assert "coalesce" in spec["inputSchema"]["properties"]["steps"]["items"]["properties"]["op"]["enum"]
    reply = results[3]["result"]
    assert not reply["isError"], reply
    return reply["structuredContent"]["text"]


assert mcp(False,dict(name="data_pipeline",arguments=dict(text=source,steps=json.dumps([step])))) == "900719925474099312345"
args = dict(name="regex_test",arguments=dict(request=json.dumps(dict(text="abc",pattern="xyz",records=True))),
            steps=[choose("/records/0","/count",skip_empty=True)])
assert mcp(True,dict(name="agenticos.call",arguments=args)) == "0"
print("CLI、直接與按需 MCP 的條件取值、JSONL、數值精度與錯誤處理通過")
