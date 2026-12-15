"""核對指定顯卡的 CLI、本機工具及 MCP。實機取樣時間不同，只比對穩定欄位。"""
import argparse
import json
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("adapter", help="gpu_status 清單中的裝置 ID")
parser.add_argument("--agent", default="agenticos")
parser.add_argument("--monitor", default="agenticos-monitor")
parser.add_argument("--expect-free", help="固定測試資料的顯存位元組數或 null")
options = parser.parse_args()
tool = "gpu_adapter_status"
arguments = {"adapter": options.adapter}


def run(cmd, data=""):
    return subprocess.check_output(cmd, text=True, input=data, timeout=20)


def status(result):
    assert result["exit_code"] == 0, result
    return json.loads(result["stdout"])


cli = json.loads(run([options.monitor, "gpu-status", "--adapter", options.adapter, "--json"]))
local = status(json.loads(run([options.agent, "--local-tool", tool, json.dumps(arguments)])))
messages = [
    {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
    {"method": "notifications/initialized"},
    {"id": 2, "method": "tools/call", "params": {"name": tool, "arguments": arguments}},
    {"id": 3, "method": "tools/call", "params": {"name": tool, "arguments": {"adapter": "../missing"}}},
]
data = "".join(json.dumps({"jsonrpc": "2.0", **msg}) + "\n" for msg in messages)
output = run([options.agent, "--mcp", "--allow", tool], data)
replies = {row["id"]: row for row in map(json.loads, output.splitlines()) if "id" in row}
mcp = status(replies[2]["result"]["structuredContent"])
assert "error" in replies[3] or replies[3]["result"]["isError"], replies[3]
for report in [cli, local, mcp]:
    assert report["id"] == options.adapter
    for field in ("driver", "pci_address", "nodes"):
        assert report[field] == cli[field]
    free = report["vram_free_bytes"]
    if options.expect_free is not None:
        assert free == json.loads(options.expect_free), report
    if free is None:
        assert report["vram_free_source"] is None
    else:
        assert free >= 0 and report["vram_free_source"] in ("estimated", "nvidia-smi")
print(options.adapter, "單卡查詢及無效 ID 處理通過")
