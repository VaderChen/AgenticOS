"""在 Linux 核對 CLI 與 MCP 的實際調度上限。"""
import json
import os
import subprocess
import sys

binary = sys.argv[1]
for ceiling in (1, 2, 4):
    env = dict(os.environ, AGENTICOS_MAX_PARALLEL_SAMPLES=str(ceiling))
    def invoke(*args, data=""):
        return subprocess.check_output([binary, *args], input=data, text=True, env=env, timeout=15)
    result = json.loads(invoke("--local-tool", "system_pressure", "{}"))
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name="system_pressure", arguments={})),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
    reply = invoke("--mcp", "--allow", "system_pressure", data=data)
    reports = [result, json.loads(reply.splitlines()[-1])["result"]["structuredContent"]]
    if len(sys.argv) > 2:
        monitor = sys.argv[2]
        reports.append(json.loads(subprocess.check_output([monitor,"pressure","--json"], env=env, timeout=12)))
        plain = subprocess.check_output([monitor,"pressure"], env=env, text=True, timeout=12)
        assert "agent_dispatch workers=" in plain
        for key in ("agent_ram", "agent_host_ram", "agent_group_ram", "agent_cpu_quota",
                    "agent_affinity", "agent_tasks", "agent_threads", "agent_cache", "agent_fds", "agent_as"):
            assert any(line.startswith(key + " ") for line in plain.splitlines()), plain
    for report in reports:
        dispatch = report["agent_dispatch"]
        assert dispatch["ceiling"] == ceiling
        assert dispatch["capacity"] == min(ceiling, dispatch["cores"])
        assert 1 <= dispatch["workers"] <= dispatch["capacity"]
        space = dispatch["load"]["process_as_left_mib"]
        if space is not None:
            assert dispatch["workers"] <= max(1, (space - 8) // 8)
        free = dispatch["load"]["process_fds_left"]
        if free is not None:
            assert dispatch["workers"] <= max(1, (free - 4) // 6)
        left = dispatch["load"]["cgroup_pids_left"]
        if left is not None:
            assert left >= 0 and dispatch["workers"] <= max(1, left - 1), dispatch
        if dispatch["reason"] == "cgroup_pids":
            assert dispatch["workers"] == max(1, left - 1) < dispatch["capacity"]
        pressure = report.get("pressure", report)
        for key in ("cpu","memory","io"):
            local = dispatch["load"]["cgroup_wait_pct"][key]
            assert local is None or 0 <= local <= 100
            stalled = (pressure.get(key) or {}).get("some") or {}
            assert dispatch["load"][key + "_wait_pct"] == stalled.get("avg10")
        assert "cpu" not in dispatch["load"]["full_wait_pct"]
        full_cpu = dispatch["load"]["cgroup_full_wait_pct"].get("cpu")
        if full_cpu is not None:
            assert 0 <= full_cpu <= 100
            if full_cpu >= 10:
                assert dispatch["workers"] <= (1 if full_cpu >= 25 else (dispatch["capacity"] + 1) // 2)
        for key, threshold in (("memory", 2), ("io", 10)):
            full = (pressure.get(key) or {}).get("full") or {}
            host = dispatch["load"]["full_wait_pct"][key]
            group = dispatch["load"]["cgroup_full_wait_pct"][key]
            assert host == full.get("avg10")
            assert group is None or 0 <= group <= 100
            if max(host or 0, group or 0) >= threshold:
                assert dispatch["workers"] == 1, dispatch
        assert dispatch["reason"] in {"cpu", "io", "memory", "contention", "low_power", "capacity", "cpu_affinity", "cgroup_cpu", "cgroup_memory", "cgroup_pids", "process_fds", "process_as", "thermal"}
    print(ceiling, dispatch["workers"], dispatch["reason"])

for term in ("Agent 並行上限","agent concurrency","エージェント並列数","에이전트 동시 작업"):
    hits = json.loads(invoke("--find-tools",term,"--limit","1","--json"))["matches"]
    assert hits and hits[0]["tool"]["name"] == "system_pressure", (term,hits)
