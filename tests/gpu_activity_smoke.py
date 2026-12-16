"""在隔離的 Linux 容器內，用固定的雙卡負載核對 CLI 和 MCP。"""
import json
import subprocess
from pathlib import Path

agent = "/opt/agenticos/agenticos"
counter = Path("/tmp/gpu-sample-count")
arguments = {"cursor": "0"}


def run(*args, data=""):
    return subprocess.check_output([agent, *args], input=data, text=True, timeout=15)


def verify(report):
    assert counter.read_text().strip() == "3", report
    assert report["sample_offsets_ms"][2] >= 500
    cards = {card["id"]: card for card in report["adapters"]}
    a, b = cards["0000:01:00.0"], cards["0000:02:00.0"]
    assert a["samples_percent"] == [0, 90, 0] and a["mean_percent"] == 30
    assert a["peak_percent"] == 90 and a["valid_samples"] == 3
    assert b["valid_samples"] == 0 and b["mean_percent"] is None and b["peak_percent"] is None
    assert report["busiest_on_page"] == [a["id"]]


counter.write_text("0")
verify(json.loads(run("--local-tool", "gpu_activity", json.dumps(arguments))))
for flags in (["--allow", "gpu_activity"], ["--desktop-agent"]):
    counter.write_text("0")
    messages = [
        {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"method": "notifications/initialized"},
        {"id": 2, "method": "tools/call", "params": {"name": "gpu_activity", "arguments": arguments}},
        {"id": 3, "method": "tools/call", "params": {"name": "gpu_activity", "arguments": {"cursor": "999"}}},
    ]
    data = "".join(json.dumps({"jsonrpc": "2.0", **msg}) + "\n" for msg in messages)
    replies = {r["id"]: r for r in map(json.loads, run("--mcp", *flags, data=data).splitlines()) if "id" in r}
    verify(replies[2]["result"]["structuredContent"])
    assert "error" in replies[3] or replies[3]["result"]["isError"]
print("雙卡取樣、批次查詢、缺值、分頁錯誤及桌面 MCP 測試通過")
