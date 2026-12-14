"""核對世界時鐘的桌面協定、終端機、Agent 與 MCP。"""
import json
import subprocess
import sys


def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], text=True, input=data, timeout=30)


clock = "--world-clock"
at = "2026-11-01T05:30:00Z"
before = run(clock, "list", "--at", at, "--json")
args = {"local": "2026-11-01T01:30", "from": "紐約", "to": "臺北,東京"}
result = json.loads(run(clock, "convert", args["local"], args["from"], "臺北", "東京", "--json"))
assert result["status"] == "ambiguous"
assert [m["utc"] for m in result["matches"]] == [at, "2026-11-01T06:30:00Z"]
assert [m["source_offset"] for m in result["matches"]] == ["-04:00", "-05:00"]
for m in result["matches"]:
    for row in m["destinations"]:
        assert row == json.loads(run(clock, "now", row["zone"], "--at", m["utc"], "--json"))
tool = "convert_world_time"
assert json.loads(run("--local-tool", tool, json.dumps(args))) == result
calls = [
    dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
    dict(method="notifications/initialized"),
    dict(id=2, method="tools/call", params=dict(name=tool, arguments=args)),
]
payload = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
reply = run("--mcp", "--allow", tool, data=payload)
assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"] == result
assert before == run(clock, "list", "--at", at, "--json")
rows = run(clock, "--ui", "0", "list", "--at", at).splitlines()
assert rows[0] == "v1"
assert rows[1:] == ["\t".join(r[k] for k in ["zone", "name", "time", "date", "offset"])
                    for r in json.loads(before)]
print("世界時鐘桌面協定、CLI、Agent 和 MCP 通過")
