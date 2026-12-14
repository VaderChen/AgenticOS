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
lines = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
out = subprocess.check_output([binary, "--mcp", "--defer-tools", "--page-size", "1",
                               "--allow", "json_keys,json_pointer,json_tools,table_query",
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
print("套件 ID 搜尋、命名空間、權限、分頁與 MCP 實際調用通過")
