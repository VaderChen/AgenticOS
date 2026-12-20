"""用桌面 Agent 連線核對時間轉換、檔案預覽的搜尋、預檢與規格。"""
import json
import subprocess
import sys

binary = sys.argv[1]
requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized")]


def call(method, **params):
    requests.append(dict(id=len(requests), method=method, params=params))


call("agenticos/describeTools", names=["timestamp_zoned", "host_file_present"])
call("tools/call", name="desktop.find_tools", arguments=dict(query="cli.host_file_present"))
call("agenticos/checkTools", calls=[
    dict(name="host_file_present", arguments=dict(action="reveal", path="/")),
])
call("tools/call", name="timestamp_zoned", arguments=dict(text="-1", zone="Asia/Taipei", **{"from":"ns"}))
call("tools/call", name="desktop.find_tools", arguments=dict(query="app:development.timestamp"))
call("agenticos/describeTools", names=["timestamp_zoned", "host_file_present"], detail="options")
call("tools/call", name="desktop.find_tools", arguments=dict(query="options:cli.host_file_present"))
data = "".join(json.dumps(dict(r, jsonrpc="2.0"))+"\n" for r in requests)
raw = subprocess.check_output([binary, "--mcp", "--desktop-agent"], input=data, text=True, timeout=15)
results = {r["id"]:r["result"] for r in map(json.loads, raw.splitlines())}
assert results[2]["indexes"][0] == 0
assert results[5]["structuredContent"]["local"] == "1970-01-01T07:59:59.999999999+08:00"
assert {m["mcp_name"] for m in results[6]["structuredContent"]["matches"]} == {"timestamp_convert","timestamp_zoned"}
assert results[7]["indexes"] == results[2]["indexes"]
for item, spec in zip(results[7]["tools"], results[2]["tools"]):
    assert item["name"] == spec["name"]
    assert item["options"] == {k:v.get("enum", []) for k,v in spec["inputSchema"]["properties"].items()}
print("桌面 Agent 時區搜尋、精簡選項及實際換算通過")
if sys.platform.startswith("linux"):
    spec = results[2]["tools"][1]
    tool = results[3]["structuredContent"]["matches"][0]["tool"]
    assert tool["parameters"] == spec["inputSchema"]
    assert tool["description"] == spec["description"]
    assert spec["inputSchema"]["properties"]["action"]["enum"] == ["preview"]
    assert results[7]["tools"][1]["options"]["action"] == ["preview"]
    assert results[8]["structuredContent"]["matches"][0]["options"]["action"] == ["preview"]
    report = results[4]["results"][0]
    assert report["argument_issues"]["invalid_choices"]["action"] == ["preview"]
    print("檔案預覽工具搜尋、規格與預檢均只允許 preview")
