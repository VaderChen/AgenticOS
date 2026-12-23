"""以同一組權限交叉驗證 CLI、一般 MCP 和按需搜尋。支援 Linux 及 Mac 的本機工具。"""
import json
import subprocess
import sys

binary = sys.argv[1]
flags = ["--allow", "table_query,table_tools,table_mask,table_profile,calculate,text_stats",
         "--deny", "cli.table_mask"]


def run(*args, payload=""):
    return subprocess.run([binary, *args], input=payload.encode(), capture_output=True, timeout=20)


def cli(query):
    proc = run("--local-tool", "--search", *flags, payload=json.dumps(query, ensure_ascii=False))
    assert not proc.returncode, proc.stderr[:240]
    return json.loads(proc.stdout)


def session(deferred, requests):
    group = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized")]
    group += [dict(id=i, method="agenticos/searchTools", params=arg) for i, arg in enumerate(requests, 2)]
    if deferred:
        group += [dict(id=100+i, method="tools/call", params=dict(name="agenticos.search", arguments=arg))
                  for i, arg in enumerate(requests)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **item)) + "\n" for item in group)
    proc = run("--mcp", *flags, *(["--defer-tools"] if deferred else []), payload=wire)
    assert not proc.returncode, proc.stderr[:200]
    replies = {r['id']: r for r in map(json.loads, proc.stdout.splitlines())}
    assert len(replies) == len(group)-1
    assert replies[1]["result"]["capabilities"]["experimental"]["agenticos/searchTools"]["maxLimit"] == 128
    return replies


raw = run("--local-tool", "--list", *flags)
assert not raw.returncode
catalog = {t["name"]: t for t in json.loads(raw.stdout)["tools"]}
assert set(catalog) == {"table_query", "table_tools", "table_profile", "calculate", "text_stats"}
cases = [dict(query="ids: app:"+name) for name in ("表格資料品質", "Table Quality", "表データの品質", "표 데이터 품질")]
cases += [dict(query="ids: name:table_*", limit=2), dict(query="ids: name:table_*", offset=2, limit=2),
          dict(query="brief: param:to=csv", limit=128), dict(query="options: param:to=csv"),
          dict(query="schema: app:表格資料品質"), dict(query="app:office.table-profile"),
          dict(query="ids: first:文字統計 | 計算機"), dict(query="ids: app:office.table-mask"),
          dict(query="ids: name:host_*"), dict(query="ids:", limit=128), dict(query="ids: app:office.*"),
          dict(query="options:", names=["cli.calculate", "table_mask", "calculate", "unknown-private-field"])]
cases.append(dict(cases[-1],offset=3))
expected = [cli(arg) for arg in cases]
for entry in expected[:4]:
    assert entry["tools"] == ["cli.table_profile"]
assert expected[4]["next_offset"] == 2 and expected[5]["next_offset"] is None
assert expected[4]["tools"]+expected[5]["tools"] == ["cli.table_profile", "cli.table_query", "cli.table_tools"]
assert {tool["name"] for tool in expected[6]["tools"]} == {"table_query","table_tools"}
assert all("csv" in tool["options"]["to"] for tool in expected[7]["tools"])
assert expected[8]["tools"] == [{k:v for k,v in catalog["table_profile"].items() if k!="description"}]
assert expected[9]["tools"] == [catalog["table_profile"]]
assert expected[10]["tools"] == ["cli.text_stats","cli.calculate"]
assert not expected[11]["tools"] and not expected[12]["tools"]
assert set(expected[13]["tools"]) == {"cli."+name for name in catalog}
assert expected[14]["tools"] == ["cli.table_profile", "cli.text_stats"]
assert expected[15]["indexes"] == [0,None,0] and expected[15]["next_offset"] == 3
assert expected[16]["indexes"] == [None] and not expected[16]["tools"]
assert not any(secret in json.dumps(expected) for secret in ("table_mask","unknown-private-field"))
invalid = [None, [], {}, dict(query=False), dict(query="", execute=True), dict(query="",offset=-1),
           dict(query="",limit=129), dict(query="",limit=0), dict(query="字"*4097), dict(query="ids:",names=["calculate"])]
for arg in invalid:
    p = run("--local-tool","--search",*flags,payload=json.dumps(arg))
    assert p.returncode and not p.stdout
for deferred in (False,True):
    replies = session(deferred, cases+invalid)
    for i, result in enumerate(expected):
        assert replies[2+i]["result"] == result
        if deferred:
            assert replies[100+i]["result"]["structuredContent"] == result
    for i in range(len(cases),len(cases)+len(invalid)):
        assert replies[2+i]["error"]["code"] == -32602
        if deferred:
            assert replies[100+i]["result"]["isError"]
print(f"四語、應用程式、條件、欄位、翻頁、限權與拒絕無效請求通過。共 {len(cases)} 項查詢及 {len(invalid)} 項錯誤，三個入口相符。")
