"""容器的 /sys/class 以唯讀方式掛入假韌體，各 profile 指向 /tmp/mock-profile-N。"""
import json
from pathlib import Path
import select
import subprocess
import sys

from dispatch_mcp_smoke import check as mcp


def read(*args):
    return json.loads(subprocess.check_output(args, timeout=15))


def check(binary, first, second, expected):
    for index, value in enumerate((first, second)):
        Path(f"/tmp/mock-profile-{index}").write_text(value + "\n")
    profile = read("agenticos-monitor", "power-profile", "--json")
    assert profile["source"] == "platform" and profile["policy_count"] == 2
    assert profile["mixed"] == (first != second)
    assert profile["active"] == (None if first != second else first)
    local = read(binary, "--local-tool", "system_pressure", "{}")
    plain = subprocess.check_output(["agenticos-monitor", "pressure"], text=True, timeout=15)
    for output in (plain, local["stdout"]):
        flags = [s for s in output.splitlines() if s.startswith("host_low_power ")]
        assert flags == ([] if expected is None else [f"host_low_power {str(expected).lower()}"]), flags
    for budget in (read("agenticos-monitor", "pressure", "--json")["agent_dispatch"],
                   local["agent_dispatch"], mcp(binary, False), mcp(binary, True)):
        assert budget["load"]["host_low_power"] is expected, budget
        if expected:
            assert budget["workers"] <= (budget["capacity"] + 1) // 2
            assert 1 <= budget["inference"]["threads"] <= max(1, budget["cores"] // 2)
            assert budget["reason"] in {"low_power", "cpu", "io", "memory", "cgroup_memory", "cgroup_pids"}
        else:
            assert budget["reason"] != "low_power"
    if expected:
        threads = read(binary, "--local-ai-budget")["threads"]
        launch = subprocess.check_output([binary, "--local-ai-budget", "--launcher"], timeout=15).split()
        assert 1 <= threads <= max(1, budget["cores"] // 2)
        assert 1 <= int(launch[1]) <= max(1, budget["cores"] // 2)
    print("電源模式驗證通過", first, second, budget["workers"], budget["reason"])


def exchange(proc, method, params, rid=None):
    message = dict(jsonrpc="2.0", method=method, params=params)
    if rid is not None:
        message["id"] = rid
    proc.stdin.write(json.dumps(message) + "\n")
    proc.stdin.flush()
    if rid is not None:
        assert select.select([proc.stdout], [], [], 15)[0], "MCP 回應逾時"
        reply = json.loads(proc.stdout.readline())
        assert reply["id"] == rid and "result" in reply, reply
        return reply["result"]


def main(binary):
    # 僅在獨立容器的模擬掛載上執行。重用同一個 MCP 服務以檢查即時重新取樣。
    for index in range(2):
        link = Path(f"/sys/class/platform-profile/platform-profile-{index}/profile")
        assert link.readlink() == Path(f"/tmp/mock-profile-{index}")
    with subprocess.Popen([binary, "--mcp", "--allow", "system_pressure"],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
        try:
            exchange(proc, "initialize", dict(protocolVersion="2025-11-25"), 1)
            exchange(proc, "notifications/initialized", {})
            cases = [("balanced", "balanced", False), ("low-power", "low-power", True),
                     ("balanced", "low-power", None), ("performance", "performance", False)]
            for rid, (a, b, expected) in enumerate(cases, 2):
                check(binary, a, b, expected)
                result = exchange(proc, "tools/call", dict(name="system_pressure", arguments={}), rid)
                budget = result["structuredContent"]["agent_dispatch"]
                assert budget["load"]["host_low_power"] is expected, budget
                assert budget["reason"] != "low_power" or expected is True
                print("同一 MCP 程序", proc.pid, rid, budget["workers"], budget["reason"])
            proc.stdin.close()
            assert proc.wait(timeout=10) == 0
        finally:
            if proc.poll() is None:
                proc.kill()


if __name__ == "__main__":
    main(sys.argv[1])
