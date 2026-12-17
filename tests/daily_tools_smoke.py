"""檢查生活試算入口與舊工具的相容性。"""
import json
import subprocess
import sys

tools = {
    "utilities.bill-split": "split_bill",
    "utilities.unit-price": "compare_unit_prices",
    "office.percentage": "percentage_calc",
    "utilities.trip-cost": "trip_cost",
    "utilities.energy-cost": "energy_cost",
    "utilities.recipe": "recipe_scale",
}


def run(*args, stdin=""):
    return subprocess.check_output([sys.argv[1], *args], input=stdin, text=True, timeout=25)


def lookup(name):
    data = json.loads(run("--find-tools", "app:" + name, "--limit", "10", "--json"))
    return {item["tool"]["name"] for item in data["matches"]}


for key in ("生活試算", "utilities.daily"):
    found = lookup(key)
    assert found - {"describe_app"} == set(tools.values()), found
for key, name in tools.items():
    assert name in lookup(key), key

messages = [
    dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
    dict(method="notifications/initialized"),
    dict(id=2, method="tools/call", params=dict(name="agenticos.search",
         arguments=dict(query="app:生活試算", limit=3))),
    dict(id=4, method="tools/call", params=dict(name="agenticos.search",
         arguments=dict(query="app:生活試算", offset=3, limit=3))),
    dict(id=3, method="tools/call", params=dict(name="agenticos.call",
         arguments=dict(name="percentage_calc", arguments=dict(
             request=json.dumps(dict(mode="reverse", a="960", b="-20", digits=2)))))),
]
wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
out = run("--mcp", "--allow", ",".join(tools.values()), "--defer-tools", stdin=wire)
responses = [json.loads(line)["result"]["structuredContent"] for line in out.splitlines()[1:]]
assert {item["name"] for page in responses[:2] for item in page["tools"]} == set(tools.values())
assert responses[2]["value"] == "1200.00"
pkg = next(app for app in json.loads(run("--bundled-apps-json")) if app["id"] == "utilities.daily")
assert all(key in json.loads(pkg["package"])["view"]["script"] for key in tools)
print("生活試算套件、六項 CLI 搜尋、舊入口與 MCP 搜尋及呼叫通過")
