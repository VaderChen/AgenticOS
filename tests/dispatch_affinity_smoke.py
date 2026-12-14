"""在有至少三個線上 CPU 的 Linux 測試容器內縮放親和性，核對各調度入口。"""
import json
import os
import subprocess
import sys

from dispatch_mcp_smoke import check as check_mcp


def read(*args):
    return json.loads(subprocess.check_output(args, timeout=15))


def check(binary):
    original = os.sched_getaffinity(0)
    ids = sorted(original)
    assert len(ids) >= 3, ids
    before = read(binary, "--local-tool", "system_pressure", "{}")["agent_dispatch"]
    try:
        for mask in [{ids[-1]}, {ids[0], ids[-1]}]:
            os.sched_setaffinity(0, mask)
            assert os.sched_getaffinity(0) == mask
            reports = [
                read("agenticos-monitor", "pressure", "--json")["agent_dispatch"],
                read(binary, "--local-tool", "system_pressure", "{}")["agent_dispatch"],
                check_mcp(binary, False),
                check_mcp(binary, True),
            ]
            for budget in reports:
                assert budget["load"]["affinity_cpu_slots"] == len(mask), budget
                limit = min(len(mask), budget["load"]["cgroup_cpu_slots"] or len(mask))
                assert 1 <= budget["workers"] <= limit, budget
                assert 1 <= budget["inference"]["threads"] <= limit, budget
                if limit < budget["ceiling"]:
                    assert budget["reason"] != "capacity", budget
            launcher = subprocess.check_output(
                [binary, "--local-ai-budget", "--launcher"], timeout=15, text=True)
            assert 1 <= int(launcher.split()[1]) <= limit, launcher
            print(f"親和性 {sorted(mask)}，推論上限 {limit}，各入口通過")
    finally:
        os.sched_setaffinity(0, original)
    after = read(binary, "--local-tool", "system_pressure", "{}")["agent_dispatch"]
    assert before["load"]["affinity_cpu_slots"] == after["load"]["affinity_cpu_slots"]
    assert before["capacity"] == after["capacity"]
    print("已恢復原始 CPU 親和性和取樣容量")


if __name__ == "__main__":
    check(sys.argv[1])
