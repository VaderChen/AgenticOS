"""對照世界時鐘、Agent 和本機 MCP 的共同時段。"""
import json
import subprocess
import sys

def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], text=True, input=data, timeout=15)

def meet(at, minutes, *zones):
    return json.loads(run("--world-clock", "meeting", at, minutes, *zones, "--json"))

at = "2026-03-07T08:00:00Z"
zones = ["Europe/London", "America/New_York"]
result = meet(at, "30", *zones)
slot = result["slot"]
assert slot["start"] == "2026-03-09T13:00:00Z" and slot["end"] == "2026-03-09T13:30:00Z", slot
assert [city["start"]["time"] for city in slot["cities"]] == ["13:00", "09:00"]
assert meet(at, "30", "台北", "紐約")["slot"] is None
assert meet(at, "30", "Asia/Kathmandu", "Asia/Tokyo")["slot"]["start"] == "2026-03-09T03:15:00Z"
assert meet("2026-03-09T17:30:00Z", "30", *zones)["slot"]["end"] == "2026-03-09T18:00:00Z"
assert meet("2026-03-09T17:30:00.001Z", "30", *zones)["slot"]["start"] == "2026-03-10T13:00:00Z"
args = dict(at=at, minutes="30", cities=",".join(zones))
tool = "find_meeting_time"
assert json.loads(run("--local-tool", tool, json.dumps(args))) == result
calls = [
    dict(id=1, method="initialize", params={"protocolVersion":"2025-11-25"}),
    dict(method="notifications/initialized"),
    dict(id=2, method="tools/call", params=dict(name=tool, arguments=args)),
]
wire = "".join(json.dumps(dict(jsonrpc="2.0", **c))+"\n" for c in calls)
reply = run("--mcp","--allow",tool,data=wire)
assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"] == result
print("跨夏令時間、無交集、45 分鐘偏移、結束邊界及 MCP 比對通過")
