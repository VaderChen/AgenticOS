"""在 Linux 核對 Agent 直接與按需查詢的資源調度資料。"""
import json
import subprocess
import sys


def check(binary, deferred):
    command = [binary, "--mcp", "--allow", "system_pressure"]
    call = dict(name="system_pressure", arguments={})
    if deferred:
        command.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=call),
    ]
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
    output = subprocess.check_output(command, input=raw, text=True, timeout=30)
    reply = next(r for r in map(json.loads, output.splitlines()) if r.get("id") == 2)
    assert not reply["result"]["isError"], reply
    budget = reply["result"]["structuredContent"]["agent_dispatch"]
    policy = budget["inference"]
    mib = budget["load"]["effective_available_mib"]
    host = budget["load"]["host_available_mib"]
    group_mib = budget["load"]["cgroup_available_mib"]
    assert mib == (host if host is None or group_mib is None else min(host, group_mib)), budget
    assert policy["threads"] is None or 1 <= policy["threads"] <= budget["cores"]
    assert policy["cache_ram_mib"] in (128, 1536)
    throttled = budget["load"]["cgroup_throttled_periods_pct"]
    assert throttled is None or 0 <= throttled <= 100
    slots = budget["load"]["cgroup_cpu_slots"]
    if slots is not None:
        assert 1 <= budget["workers"] <= slots
        assert policy["threads"] is not None and 1 <= policy["threads"] <= slots
    if mib is None or mib < 24576:
        assert policy["cache_ram_mib"] == 128
    if len(sys.argv) > 2:
        assert group_mib is not None and 0 <= group_mib <= int(sys.argv[2]), budget
        assert mib is not None and 0 <= mib <= int(sys.argv[2]), budget
        assert policy["cache_ram_mib"] == 128
        cli = json.loads(subprocess.check_output([binary, "--local-ai-budget"], text=True))
        assert cli["cache_ram_mib"] == 128
        values = subprocess.check_output([binary, "--local-ai-budget", "--launcher"], text=True).split()
        assert len(values) == 2 and values[0] == "128" and 0 <= int(values[1]) <= budget["cores"]
    pct = budget["load"]["cgroup_headroom_pct"]
    assert pct is None or 0 <= pct <= 100
    assert 1 <= budget["workers"] <= budget["capacity"] <= budget["ceiling"]
    # 主機數值未知時仍須遵守群組本身的餘額上限。
    for available in (host, group_mib):
        if available is None or available >= 128:
            continue
        critical = available < 16
        assert budget["workers"] <= (1 if critical else (budget["capacity"] + 1) // 2)
        assert policy["cache_ram_mib"] == 128
        assert 1 <= policy["threads"] <= max(1, budget["cores"] // (4 if critical else 2))
        if critical:
            assert policy["host_offload_blocked"]
    if pct is not None and pct <= 12:
        limit = 1 if pct <= 5 else (budget["capacity"] + 1) // 2
        assert budget["workers"] <= limit
    group = budget["load"]["cgroup_wait_pct"]
    for resource, moderate, severe in (("cpu", 25, 60), ("memory", 2, 10), ("io", 10, 30)):
        value = group[resource]
        if value is not None:
            assert 0 <= value <= 100
            if value >= moderate:
                limit = 1 if value >= severe else (budget["capacity"] + 1) // 2
                assert budget["workers"] <= limit
    print("按需" if deferred else "直接", budget)
    return budget


if __name__ == "__main__":
    for mode in (False, True):
        check(sys.argv[1], mode)
