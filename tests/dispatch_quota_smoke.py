"""在獨立的 cgroup v2 容器測試，如 --cpus=0.75 或 --cpus=2.75。"""
import json
import os
from pathlib import Path
import subprocess
import sys

from dispatch_mcp_smoke import check as check_mcp


def check(binary):
    raw, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
    slots = max(1, int(raw) // int(period))
    monitor = json.loads(subprocess.check_output(["agenticos-monitor", "pressure", "--json"], timeout=15))
    local = json.loads(subprocess.check_output([binary, "--local-tool", "system_pressure", "{}"], timeout=15))
    for budget in [monitor["agent_dispatch"], local["agent_dispatch"],
                   check_mcp(binary, False), check_mcp(binary, True)]:
        assert budget["load"]["cgroup_cpu_slots"] == slots, budget
        assert 1 <= budget["workers"] <= min(budget["capacity"], slots), budget
        assert 1 <= budget["inference"]["threads"] <= min(budget["cores"], slots), budget
        if slots < budget["ceiling"] and slots <= budget["cores"]:
            assert budget["reason"] != "capacity", budget
    for ceiling in [1, 4]:
        cache, threads = subprocess.check_output(
            [binary, "--local-ai-budget", "--launcher"], timeout=10, text=True,
            env=dict(os.environ, AGENTICOS_MAX_PARALLEL_SAMPLES=str(ceiling))).split()
        assert 1 <= int(threads) <= slots
        assert int(cache) in (128, 1536)
    print(f"CPU 額度 {raw}/{period}，取樣與推論最多 {slots} 個槽位，CLI 與 MCP 均通過")


if __name__ == "__main__":
    check(sys.argv[1])
