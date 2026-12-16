"""比對 CLI 與 MCP 工具描述，確認不執行工具、不越過連線政策。"""
import json
import os
import subprocess
import sys

binary = sys.argv[1]
cli = [binary, "--local-tool"]


def output(*args):
    return subprocess.check_output([*cli, *args])


catalog = output("--list")
tools = {t["name"]: t for t in json.loads(catalog)["tools"]}
names = output("--list", "--names")
assert names.decode().splitlines() == list(tools)
assert output("--list", "--names", "--allow", "calculate", "--deny", "calculate") == b""
for name in ("text_stats", "desktop.local_time", "desktop.find_tools"):
    assert json.loads(output("--describe", name)) == tools[name]
    denied = subprocess.run([*cli, "--describe", name, "--deny", name], capture_output=True)
    assert denied.returncode and not denied.stdout

# 啟動時管線已沒有讀取者，確保測試不受作業系統管線緩衝大小影響。
r, w = os.pipe()
os.close(r)
with os.fdopen(w, "wb") as dest:
    closed = subprocess.run([*cli, "--list"], stdout=dest, stderr=subprocess.PIPE)
    assert closed.returncode == 0 and not closed.stderr, closed.stderr

prefix = "agenticos://mcp/tools/"
for deferred in (False, True):
    flags = ["--allow", "text_stats,calculate,desktop.local_time", "--deny", "calculate"]
    if deferred:
        flags.append("--defer-tools")
    exposed = json.loads(output("--list", *flags))["tools"]
    assert output("--list", "--names", *flags).decode().splitlines() == [t["name"] for t in exposed]
    wanted = {t["name"]: t for t in exposed}
    wanted.update({k: tools[k] for k in ("text_stats", "desktop.local_time")})
    requests = [
        dict(method="initialize", id=1, params=dict(protocolVersion="2025-06-18")),
        dict(method="notifications/initialized"),
        dict(method="resources/templates/list", id=2),
    ]
    hidden = ["calculate", "text_lines", "cli.text_stats", "../queue", "", "text_stats?raw"]
    for key in [*wanted, *hidden]:
        requests.append(dict(method="resources/read", id="read:"+key, params=dict(uri=prefix+key)))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **req))+"\n" for req in requests)
    raw = subprocess.check_output([binary, "--mcp", *flags], input=data.encode(), timeout=15)
    replies = {row["id"]: row for row in map(json.loads, raw.splitlines())}
    template, = replies[2]["result"]["resourceTemplates"]
    assert template["uriTemplate"] == prefix+"{name}"
    for key, expected in wanted.items():
        item, = replies["read:"+key]["result"]["contents"]
        assert item["uri"] == prefix+key and item["mimeType"] == "application/json"
        assert json.loads(item["text"]) == expected
    for key in hidden:
        assert replies["read:"+key]["error"]["code"] == -32002
print(f"通過直接與按需查詢、權限篩選及管線測試。{len(tools)} 項工具，完整目錄 {len(catalog)} 位元組，名稱清單 {len(names)} 位元組。")
