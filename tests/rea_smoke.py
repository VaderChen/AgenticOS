"""離線測試自製加法範例、資料尾端、位址、分頁和 MCP。"""
import json
from pathlib import Path
import subprocess
import sys

binary = sys.argv[1]


def run(*args, data=None):
    return subprocess.check_output([binary, *args], input=data, text=True, timeout=15)


def decode(**query):
    return json.loads(run("--rea", data=json.dumps(query)))


for arch, code, op in [
    ("x64", "8d0437c3", "lea"), ("x86", "8B 44 24 04 03 44 24 08 C3", "mov"),
    ("arm64", "2000000Bc0035fd6", "add"), ("arm", "010080e01eff2fe1", "add"),
    ("thumb", "40187047", "adds")
]:
    rows = decode(arch=arch, hex=code)["rows"]
    assert rows[0]["mnemonic"] == op and not rows[0]["data"], rows
    assert "".join(r["bytes"].replace(" ", "") for r in rows) == code.replace(" ", "").upper()
query = dict(arch="x64", hex="8d0437c3", limit=1, address="0x1000000000000000")
result = decode(**query)
assert result["next_offset"] == 3
last = decode(**query, offset=3)
assert last["next_offset"] is None and last["rows"][0]["address"] == "0x1000000000000003"
assert decode(arch="arm64", hex="ff")["rows"][0]["data"]
for invalid in [dict(limit=0), dict(limit=257), dict(offset=4), dict(hex="f"),
                dict(hex="GG"), dict(path="/tmp"), dict(address="ffffffffffffffff")]:
    r = subprocess.run([binary, "--rea", json.dumps(query | invalid)], capture_output=True, timeout=10)
    assert r.returncode != 0 and not r.stdout, invalid
for file in sys.argv[2:]:
    row = json.loads(run("--rea", "--file", file))
    assert [r["mnemonic"] for r in row["rows"]] == (["add", "ret"] if row["arch"] == "arm64" else ["lea", "ret"]), row
name = "rea_disassemble"
assert name in run("--find-tools", "app:development.rea", "--limit", "1")
assert name in run("--find-tools", "反組譯", "--limit", "1")
params = dict(name=name, arguments=dict(request=json.dumps(query)))
assert json.loads(run("--local-tool", name, json.dumps(params["arguments"]))) == result
for deferred in [False, True]:
    calls = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),
             dict(method="tools/call", id=2, params=dict(name="agenticos.call", arguments=params) if deferred else params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in calls)
    output = run("--mcp", "--allow", name, *(["--defer-tools"] if deferred else []), data=wire)
    assert json.loads(output.splitlines()[-1])["result"]["structuredContent"] == result
print("REA 五種指令集、位址、分頁、錯誤、檔案、本機工具與 MCP 通過")
