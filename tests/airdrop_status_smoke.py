"""核對唯讀 AirDrop 診斷、工具探索和 MCP 權限，不開啟無線通道。"""
import json
import subprocess
import sys

cli = sys.argv[1]
tool = "desktop_airdrop_status"


def run(*args, data=None):
    return subprocess.run([cli, *args], input=data, text=True, capture_output=True,
                          check=True, timeout=20).stdout


def call(defer, denied=False):
    params = {"name": tool, "arguments": {}}
    opts = ["--allow", tool + ",desktop_focus_timer"]
    if defer:
        params = {"name": "agenticos.call", "arguments": params}
        opts.append("--defer-tools")
    if denied:
        opts.extend(["--deny", tool])
    messages = [
        {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"method": "notifications/initialized"},
        {"id": 2, "method": "tools/call", "params": params},
    ]
    data = "".join(json.dumps(dict(m, jsonrpc="2.0")) + "\n" for m in messages)
    reply = json.loads(run("--mcp", *opts, data=data).splitlines()[-1])
    if denied:
        assert "error" in reply or reply["result"].get("isError"), reply
    else:
        assert reply["result"]["structuredContent"] == status, reply


status = json.loads(run("--airdrop", "status"))["diagnosis"]
assert status["transfer_tested"] is False and status["discovery_tested"] is False
assert status["preflight_passed"] == (not status["blockers"])
if not status["engine_installed"]:
    assert status["blockers"] == ["engine"]
assert "本次未搜尋裝置" in run("--airdrop", "check")
for query in ("隔空投送狀態", "AirDrop diagnostics", "AirDropの状態", "AirDrop 상태"):
    first = json.loads(run("--find-tools", query, "--limit", "1", "--json"))["matches"][0]
    assert first["tool"]["name"] == tool, query
for deferred in (False, True):
    call(deferred)
    call(deferred, True)
assert json.loads(run("--airdrop", "status"))["awdl"] == status["awdl"]
print("AirDrop 唯讀診斷、四語系探索、直接與延遲 MCP、拒絕規則通過")
