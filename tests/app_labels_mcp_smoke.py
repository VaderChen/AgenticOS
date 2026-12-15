"""核對 CLI、按需 MCP 的應用名稱查詢與實際調用。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def lookup(query):
    output = subprocess.check_output([binary, "--find-tools", query, "--json"], timeout=15)
    return json.loads(output)["matches"]


calculator = lookup("app:system.calculator")
assert calculator
for label in ("計算機", "電卓", "계산기", "CALCULATOR"):
    assert lookup("app:" + label) == calculator, label
assert not lookup("app:計算")
query = "cli:param:mode=sort app:"
expected = lookup(query + "development.json")
assert expected and lookup(query + "JSON 工具") == expected

requests = [
    dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
    dict(method="notifications/initialized"),
]


def call(number, tool, **arguments):
    requests.append(dict(id=number, method="tools/call", params=dict(name=tool, arguments=arguments)))


call(2, "agenticos.search", query="app:計算機")
call(3, "agenticos.search", query="app:JSON ツール")
call(4, "agenticos.search", query=query + "json tools")
call(5, "agenticos.call", name="json_tools", arguments={"mode": "sort", "text": '{"b":2,"a":1}'})
call(6, "agenticos.search", query="name:json_* app:JSON 工具 param:mode=sort")
call(7, "agenticos.search", query="name:calc*")
call(8, "agenticos.search", query="列轉欄")
data = "".join(json.dumps(dict(jsonrpc="2.0", **req)) + "\n" for req in requests)
output = subprocess.check_output(
    [binary, "--mcp", "--defer-tools", "--allow", "calculate,json_tools,json_keys",
     "--deny", "cli.calculate"], input=data, text=True, timeout=20)
results = {r["id"]: r["result"] for r in map(json.loads, output.splitlines())}
assert not results[2]["structuredContent"]["tools"]
assert {t["name"] for t in results[3]["structuredContent"]["tools"]} == {"json_tools", "json_keys"}
assert [t["name"] for t in results[4]["structuredContent"]["tools"]] == ["json_tools"]
for number in (6, 8):
    assert results[number]["structuredContent"]["tools"][0]["name"] == "json_tools"
assert not results[7]["structuredContent"]["tools"]
assert not results[5]["isError"]
sorted_data = json.loads(results[5]["structuredContent"]["text"])
assert list(sorted_data.items()) == [("a", 1), ("b", 2)]
print("四語名稱、完整匹配、參數、MCP 權限篩選與 JSON 排序通過")
