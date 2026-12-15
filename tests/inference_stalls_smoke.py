"""依每次實際取樣的壓力讀值，核對 CLI、直接與按需 MCP 的推論預算。"""
import contextlib
import io
import json
import subprocess
import sys

from dispatch_mcp_smoke import check

binary = sys.argv[1]


def report(*args):
    return json.loads(subprocess.check_output(args, timeout=15))


def verify(budget):
    load = budget["load"]
    advice = budget["inference"]
    full = lambda key: max(load[s][key] or 0 for s in ("full_wait_pct", "cgroup_full_wait_pct"))
    partial = lambda key: max(load[key + "_wait_pct"] or 0, load["cgroup_wait_pct"][key] or 0)
    critical = (any(load[key] is not None and load[key] <= 5
                    for key in ("available_pct", "cgroup_headroom_pct"))
                or partial("memory") >= 10 or load.get("cgroup_memory_event") == "oom"
                or load["host_memory_pressure"] == "critical")
    blocked = critical or full("memory") >= 2
    assert advice["host_offload_blocked"] is blocked, budget
    available = load["effective_available_mib"] or 0
    limit = 0 if blocked else max(0, min(available // 2, available - 2048))
    assert advice["image_offload_limit_mib"] == limit, budget
    if blocked:
        assert advice["cache_ram_mib"] == 128
    cpu_full = load["cgroup_full_wait_pct"].get("cpu", 0)
    capped = (cpu_full >= 10 or blocked or full("io") >= 10 or partial("io") >= 30
              or load["host_memory_pressure"] == "warning"
              or load.get("cgroup_memory_event") == "reclaim")
    if capped:
        cores = min(v for v in (budget["cores"], load["cgroup_cpu_slots"],
                                load["affinity_cpu_slots"]) if v is not None)
        assert 1 <= advice["threads"] <= max(1, cores // (4 if critical or cpu_full >= 25 else 2)), budget
    print(budget["reason"], advice)


verify(report("agenticos-monitor", "pressure", "--json")["agent_dispatch"])
for deferred in (False, True):
    with contextlib.redirect_stdout(io.StringIO()):
        sample = check(binary, deferred)
    verify(sample)
launch = report(binary, "--local-ai-budget")
assert isinstance(launch["host_offload_blocked"], bool)
cache, threads = map(int, subprocess.check_output([binary, "--local-ai-budget", "--launcher"],
                                                  timeout=15).split())
assert cache in (128, 1536) and threads >= 0
print("啟動器", cache, threads)
