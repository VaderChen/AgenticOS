"""限獨立 Linux cgroup v2 測試容器使用，設定 --pids-limit 24 並提供至少四個 CPU。"""
import json
from pathlib import Path
import subprocess
import threading
import sys

from dispatch_mcp_smoke import check as check_mcp


def read_budget():
    result = subprocess.check_output(["agenticos-monitor", "pressure", "--json"], timeout=10)
    budget = json.loads(result)["agent_dispatch"]
    print(budget["load"]["cgroup_pids_left"], budget["workers"], budget["reason"])
    assert_inference(budget)
    return budget


def assert_inference(budget):
    remaining = budget["load"]["cgroup_pids_left"]
    threads = budget["inference"]["threads"]
    if remaining < budget["cores"] + 2:
        assert threads is not None and 1 <= threads <= max(1, remaining - 2), budget


def launch_threads(binary):
    cache, threads = subprocess.check_output(
        [binary, "--local-ai-budget", "--launcher"], timeout=15, text=True
    ).split()
    assert int(cache) in (128, 1536)
    print("推論啟動執行緒", threads, "（0 表示引擎預設）")
    return int(threads)


def check():
    group = Path("/sys/fs/cgroup")
    assert (group / "pids.max").read_text().strip() == "24"
    idle = read_budget()
    assert idle["workers"] == 4, idle
    room = idle["load"]["cgroup_pids_left"]
    assert 5 <= room <= 23
    binary = sys.argv[1] if len(sys.argv) == 2 else None
    if binary:
        initial_threads = launch_threads(binary)
    stop = threading.Event()
    threads = []
    try:
        for count in range(room - 2):
            if count == room - 4 and binary:
                cli = subprocess.check_output([binary, "--local-tool", "system_pressure", "{}"], timeout=15)
                reports = [json.loads(cli)["agent_dispatch"], check_mcp(binary, False), check_mcp(binary, True)]
                for report in reports:
                    assert_inference(report)
                    left = report["load"]["cgroup_pids_left"]
                    assert 0 <= left <= 4 and report["reason"] == "cgroup_pids", report
                    assert report["workers"] == max(1, left - 1), report
            worker = threading.Thread(target=stop.wait, args=(30,))
            worker.start()
            threads.append(worker)
        busy = read_budget()
        assert busy["load"]["cgroup_pids_left"] == 2, busy
        assert busy["reason"] == "cgroup_pids" and busy["workers"] == 1, busy
        if binary:
            assert launch_threads(binary) == 1
            policy = json.loads(subprocess.check_output([binary, "--local-ai-budget"], timeout=15))
            assert policy["threads"] == 1, policy
    finally:
        stop.set()
        for worker in threads:
            worker.join()
    recovered = read_budget()
    if binary:
        assert launch_threads(binary) == initial_threads
    assert recovered["workers"] == 4, recovered
    assert recovered["load"]["cgroup_pids_left"] == room, recovered


if __name__ == "__main__":
    check()
