"""驗證版本比較的 CLI、工具搜尋、MCP 與預檢。"""
import json
import subprocess
import sys

def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=15)

def compare(**kw):
    return json.loads(run("--compare-versions", "-", data=json.dumps(kw)))

versions = ["1.9.0+linux", "1.9.0+arm", "v1.10.0", "2.0.0-rc.2", "2.0.0-rc.10", "1.9.0-beta"]
request = dict(current="1.9.0", versions=versions)
expected = compare(**request)
assert [i["index"] for i in expected["items"]] == [4, 3, 2, 0, 1, 5]
assert [i["relation"] for i in expected["items"]] == ["newer"]*3+["equal"]*2+["older"]
assert compare(**request, stable_only=True)["latest"] == "1.10.0"
assert compare(versions=["2.0.0-rc"], stable_only=True)["latest"] is None
assert compare(versions=["9007199254740992.0.0","9007199254740993.0.0"])["items"][0]["index"] == 1
for bad in (["1.0"], ["1.0.0-01"], ["01.0.0"], ["1.0.0+"], ["18446744073709551616.0.0"], ["1.0.0"]*49, []):
    assert subprocess.run([sys.argv[1],"--compare-versions",json.dumps(dict(versions=bad))],capture_output=True,timeout=5).returncode
assert "current_matches" not in expected
for requirement in ["1.*.3", ">=1.0 <2", "^01", "1.2.x-rc", "1 || 2", "1,"*32+"1", "1"*257]:
    assert subprocess.run([sys.argv[1],"--compare-versions",json.dumps(dict(versions=versions,requirement=requirement))],
                          capture_output=True,timeout=5).returncode
assert subprocess.run([sys.argv[1],"--compare-versions",json.dumps(dict(versions=versions,newer_only=True))],
                      capture_output=True,timeout=5).returncode
assert compare(versions=versions,requirement="*")["current_matches"] is None
assert compare(versions=versions,requirement="=1.9.0+abc")["excluded"] == 4
assert compare(versions=versions,requirement=">=2.0.0-rc.2, <2.0.0")["latest"] == "2.0.0-rc.10"
assert compare(versions=versions,requirement=">=2.0.0-rc.2, <2.0.0",stable_only=True)["latest"] is None
assert compare(versions=["0.0.4","0.0.5","0.1.0"],requirement="^0.0.4")["latest"]=="0.0.4"
request.update(requirement=">=1.9, <2",newer_only=True)
expected=compare(**request)
assert expected["current_matches"] and expected["latest"]=="1.10.0"
assert [item["index"] for item in expected["items"]]==[2]
name = "compare_versions"
for query in ("app:版本比較","semver","版本範圍","semver range"):
    assert name in [m["tool"]["name"] for m in json.loads(run("--find-tools",query,"--json"))["matches"]]
call = dict(name=name, arguments=dict(request=json.dumps(request)))
assert json.loads(run("--local-tool",name,json.dumps(call["arguments"]))) == expected
for deferred in (False, True):
    msgs = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2,method="agenticos/checkTools",params=dict(calls=[call],check_values=True)),
            dict(id=3,method="tools/call",params=dict(name="agenticos.call",arguments=call) if deferred else call)]
    data = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in msgs)
    out = run("--mcp","--allow",name,*(["--defer-tools"] if deferred else []),data=data)
    replies = {r["id"]:r["result"] for r in map(json.loads,out.splitlines())}
    assert replies[2]["results"][0]["value_check"]["status"] == "valid"
    assert replies[3]["structuredContent"] == expected
print("版本排序、正式版篩選、輸入邊界、CLI、搜尋、MCP 與數值預檢通過")
