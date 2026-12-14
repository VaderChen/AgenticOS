"""在獨立、限制為兩顆 CPU 的 Linux 容器內，對同一 MCP 服務施加短暫負載並驗證恢復。"""
import json
from pathlib import Path
import subprocess
import sys
import time

root = Path("/sys/fs/cgroup")
assert (root / "cpu.max").read_text().strip().split() == ["200000", "100000"]
service = subprocess.Popen([sys.argv[1], "--mcp", "--allow", "system_pressure"],
                           text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
loads = []


def rpc(method, params, index=None):
    msg = dict(jsonrpc="2.0", method=method, params=params)
    if index is not None:
        msg["id"] = index
    print(json.dumps(msg), file=service.stdin, flush=True)
    if index is not None:
        reply = json.loads(service.stdout.readline())
        assert reply["id"] == index, reply
        return reply["result"]


def sample(index):
    result = rpc("tools/call", dict(name="system_pressure", arguments={}), index)
    budget = result["structuredContent"]["agent_dispatch"]
    load = budget["load"]
    assert load["cgroup_cpu_slots"] == 2, budget
    pct = load["cgroup_throttled_periods_pct"]
    print(index, pct, budget["workers"], budget["reason"], budget["inference"], flush=True)
    return pct, budget


def stop_load():
    for process in loads:
        process.terminate()
    for process in loads:
        process.wait(timeout=3)
    loads.clear()


try:
    rpc("initialize", {"protocolVersion": "2025-11-25"}, 1)
    rpc("notifications/initialized", {})
    sample(2)
    for _ in range(5):
        loads.append(subprocess.Popen([sys.executable, "-c", "while True: pass"]))
    for index in range(3, 8):
        time.sleep(.8)
        pct, busy = sample(index)
        if pct is not None and pct >= 75:
            break
    assert pct is not None and pct >= 75, busy
    assert busy["workers"] == busy["inference"]["threads"] == 1, busy
    stop_load()
    for index in range(8, 14):
        # 保持控制群組有少量活動，讓新的 CPU 週期持續計數。
        for _ in range(16):
            time.sleep(.05)
        pct, idle = sample(index)
        if pct == 0:
            break
    assert pct == 0, idle
    assert idle["reason"] != "cgroup_cpu" or idle["workers"] == 2, idle
finally:
    stop_load()
    service.stdin.close()
    service.wait(timeout=5)
