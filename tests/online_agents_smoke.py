"""核對線上 Agent 命令盤點與直接、按需 MCP 輸出。"""
import json
import subprocess
import sys

binary = sys.argv[1]
name = "online_agent_status"


def run(*args, data=None):
    return subprocess.check_output([binary, *args], input=data, text=True, timeout=10)


value = json.loads(run("--online-agents", "--json"))
assert value == json.loads(run("--local-tool", name, "{}"))
assert value["authentication_checked"] is False
assert {r["command"] for r in value["agents"]} == {"codex", "claude", "agy"}
for row in value["agents"]:
    assert type(row["executable_found"]) is bool
    match = json.loads(run("--find-tools", row["name"], "--limit", "1", "--json"))
    assert match["matches"][0]["tool"]["name"] == name

for options in ([], ["--defer-tools"]):
    call = dict(name=name, arguments={})
    if options:
        call = dict(name="agenticos.call", arguments=call)
    requests = [
        dict(method="initialize", id=1, params=dict(protocolVersion="2025-06-18")),
        dict(method="notifications/initialized"),
        dict(method="tools/call", id=2, params=call),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **item))+"\n" for item in requests)
    replies = run("--mcp", "--allow", name, *options, data=data)
    result = json.loads(replies.splitlines()[-1])["result"]
    assert not result["isError"] and result["structuredContent"] == value
print("三家命令的工具搜尋、CLI、直接與按需 MCP 核對通過。")
