"""驗證以套件 ID 探索工具，並確保 MCP 分頁只回傳已允許的介面。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def run(*args):
    return json.loads(subprocess.check_output([binary, *args], text=True, timeout=15))


def search(query, offset=0):
    return run("--find-tools", query, "--json", "--offset", str(offset), "--limit", "2")


def local(query):
    return run("--local-tool", "desktop.list_tools", json.dumps({"query": query, "offset": "0"}))


assert search("is:core desktop.create_plan")["matches"][0]["tool"]["name"] == "create_plan"
assert not search("is:transformable cli.unicode_character")["matches"]
assert not search("is:invalid")["matches"]
assert local("is:transformable app:JSON 工具 name:json_* param:mode=sort")["mcp_names"] == ["json_tools"]

for scoped, expected in [
    ("app:development.json rank","json_rank"),
    ("app:JSON Tools compare records","json_compare_records"),
    ("app:JSON 工具 列出鍵名","json_keys"),
    ("app:JSON ツール キー一覧","json_keys"),
    ("app:JSON 도구 키 목록","json_keys"),
    ("app:development.table JOIN","table_join"),
    ("app:development.uuid inspect","uuid_inspect"),
    ("app:development.json find_key","json_find_key"),
]:
    assert [m["tool"]["name"] for m in search(scoped)["matches"]] == [expected], scoped
    assert local(scoped)["mcp_names"] == [expected], scoped
for rejected in ["app:development.json param:mode=sort list keys",
                 "app:JSON Tools name:json_tools compare records",
                 "system:app:development.json list keys"]:
    assert not search(rejected)["matches"], rejected
actions = "app:development.json multi:rank|list keys|compare records|rank"
assert search(actions)["task_offsets"] == [0,1,2,0]
assert [m["tool"]["name"] for m in search(actions,2)["matches"]] == ["json_compare_records"]

batch = "cli:app:development.json name:json_keys,JSON_TOOL*,json_tools"
assert local(batch + " exclude:*keys")["mcp_names"] == ["json_tools"]
assert local("exclude:JSON_TOOLS " + batch[4:])["mcp_names"] == ["json_keys"]
assert not search("app:development.json exclude:json_compare_records compare records")["matches"]
assert local(batch)["mcp_names"] == ["json_tools", "json_keys"]
assert local(batch + " param:mode=sort")["mcp_names"] == ["json_tools"]
assert local("name:" + ",".join(["json_tools"] * 16))["mcp_names"] == ["json_tools"]
for invalid in ["json_tools,", ",json_keys", "json_tools,,json_keys", "json_tools,*", "json_tools,a**", ",".join(["json_tools"] * 17)]:
    assert not search("exclude:" + invalid)["matches"]
    assert not search("name:" + invalid)["matches"]
query = "app:development.json"
first = search(query)
assert [t["tool"]["name"] for t in first["matches"]] == ["json_tools", "json_pointer"]
assert first["next_offset"] == 2
second = search(query, first["next_offset"])
assert [t["tool"]["name"] for t in second["matches"]] == ["json_keys", "json_patch"]
assert search(query, 6)["matches"][0]["tool"]["name"] == "json_merge"
assert not search("app:development.unknown")["matches"]
assert not search("system:app:development.json")["matches"]
assert local("cli:app:development.table")["mcp_names"][:3] == ["table_query", "table_join", "table_tools"]
assert local("app:development.checksums")["mcp_names"][0] == "data_checksums"
assert local("app:utilities.units")["mcp_names"][0] == "calculate"

for app in ["development.json", "JSON Tools", "JSON 工具", "JSON ツール", "JSON 도구"]:
    query_sort = f"app:{app} param:mode=sort"
    page = search(query_sort)
    assert [m["tool"]["name"] for m in page["matches"]] == ["json_tools"], (app, page)
    assert page["next_offset"] is None
    assert local(f"cli:param:text app:{app} args:mode=sort,text")["mcp_names"] == ["json_tools"]
assert search("app:development.json JSON Pointer")["matches"][0]["tool"]["name"] == "json_pointer"
assert local("app:development.json cli.json_keys")["mcp_names"] == ["json_keys"]
for invalid in ["app:development.json cli.table_query","app:development.json param:mode=unknown",
                "app:development.json app:development.table","args:text app:development.json args:text",
                "app:development.unknown cli.json_tools","system:app:development.json cli.json_keys"]:
    assert not search(invalid)["matches"], invalid
tasks = [("十六進位傾印","data_codec"), ("聚餐均分","split_bill")]
if sys.platform.startswith("linux"):
    tasks.extend([("向上填滿","spreadsheet_update"), ("檔名篩選","host_filtered_search")])
else:
    tasks.append(("向上填滿","table_tools"))
    assert not search("cli.host_filtered_search")["matches"]
for task, expected in tasks:
    assert search(task)["matches"][0]["tool"]["name"] == expected, task

# 圍棋和五子棋共用兩個工具。分頁後不應重複，也不能漏掉其他遊戲。
games = "cli:app:games.*"
names = []
offset = 0
while offset is not None:
    page = search(games, offset)
    names.extend(m["tool"]["name"] for m in page["matches"])
    offset = page["next_offset"]
    assert offset is None or offset == len(names) <= 10
assert names == ["board_replay", "board_variation", "mines_hint", "starlight_hint", "starlight_play", "tide_drop", "tide_hint"], names
for prefix in ["DEVELOPMENT.JS*", "json*", "星光*"]:
    expected = "starlight_play" if prefix == "星光*" else "json_tools"
    assert local(f"app:{prefix} cli.{expected}")["mcp_names"] == [expected]
assert local("param:mode=from-entries app:development.*")["mcp_names"] == ["json_tools"]
for invalid in ["app:*", "app:dev**", "app:ga*es", "app:games.* app:JSON*", "app:games.* cli.json_tools"]:
    assert not search(invalid)["matches"], invalid

messages = [
    dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
    dict(method="notifications/initialized"),
]
for i, (q, offset) in enumerate([(query, 0), (query, 1), ("app:development.uuid", 0),
                                 ("app:development.unknown", 0)], 2):
    messages.append(dict(id=i, method="tools/call", params={"name": "agenticos.search",
                         "arguments": {"query": q, "offset": offset}}))
messages.append(dict(id=6, method="tools/call", params={"name": "agenticos.call",
                     "arguments": {"name": "json_tools", "arguments": {"mode":"compact","text":"[ 1 ]"}}}))
for i, (q, offset) in enumerate([
    ("app:JSON 工具 param:text", 0), ("app:JSON 工具 param:text", 1),
    ("app:development.json cli.json_pointer", 0), ("app:development.json cli.table_query", 0),
    ("app:JSON Tools param:mode=sort sort JSON keys", 0),
    ("app:development.*", 0), ("app:development.*", 1), ("app:development.*", 2),
    ("app:json* cli.json_pointer", 0), ("app:games.*", 0),
    ("is:transformable app:development.json name:json_*", 0), ("is:transformable app:development.json name:json_*", 1),
    ("is:transformable cli.unicode_character", 0), ("is:core", 0),
    ("is:transformable cli.json_pointer", 0), ("cli.unicode_character", 0),
], 7):
    messages.append(dict(id=i, method="tools/call", params={"name": "agenticos.search",
                         "arguments": {"query": q, "offset": offset}}))
messages.append(dict(id=23, method="tools/call", params={"name": "agenticos.call",
                     "arguments": {"name": "json_tools", "arguments": {"mode":"compact","text":"[ 1 ]"},
                                   "steps": [{"op":"sha256"}]}}))
for offset in [0, 1]:
    messages.append(dict(id=24+offset,method="tools/call",params={"name":"agenticos.search",
        "arguments":{"query":"app:development.json name:json_pointer,json_tools,json_k*,json_keys","offset":offset}}))
lines = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
out = subprocess.check_output([binary, "--mcp", "--defer-tools", "--page-size", "1",
                               "--allow", "json_keys,json_pointer,json_tools,table_query,unicode_character",
                               "--deny", "json_pointer"], input=lines, text=True, timeout=20)
results = [json.loads(line)["result"]["structuredContent"] for line in out.splitlines()[1:]]
for i, name in enumerate(["json_tools", "json_keys"]):
    page = results[i]
    assert [t["name"] for t in page["tools"]] == [name]
    assert page["tools"][0]["inputSchema"]["properties"]
    assert page["transformable"] == [name]
    assert page["next_offset"] == (1 if i == 0 else None)
assert not results[2]["tools"] and not results[3]["tools"]
assert results[4]["text"] == "[1]"
assert results[5:7] == results[0:2]
assert not results[7]["tools"] and not results[8]["tools"]
assert [tool["name"] for tool in results[9]["tools"]] == ["json_tools"]
assert [p["tools"][0]["name"] for p in results[10:13]] == ["json_tools","json_keys","table_query"]
assert [p["next_offset"] for p in results[10:13]] == [1,2,None]
assert not results[13]["tools"] and not results[14]["tools"]
assert results[15:17] == results[0:2]
assert all(not page["tools"] for page in results[17:20])
assert results[20]["tools"][0]["name"] == "unicode_character" and not results[20]["transformable"]
assert results[22:24] == results[0:2]
assert results[21]["bytes"] == len(results[21]["text"]) == 64
print("能力篩選與結果轉換、套件前綴、多語名稱、共用工具去重、參數交叉查詢、權限、分頁與 MCP 呼叫通過")
