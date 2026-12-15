"""核對 dispatch_psi_init.sh 在隔離 Linux 虛擬機輸出的序列埠紀錄。"""
import json
import sys


def check(lines):
    samples = [json.loads(line)["agent_dispatch"] for line in lines if line.startswith("{")]
    idle, busy, severe, moderate, recovered = samples
    assert all(item["capacity"] == 4 for item in samples), samples
    assert [item["workers"] for item in samples] == [4, 1, 1, 2, 4], samples
    assert busy["reason"] == "cpu", busy
    assert busy["load"]["cgroup_wait_pct"]["cpu"] >= 60, busy
    for item, low, high, threads in [(severe, 25, 60, 1), (moderate, 10, 25, 2)]:
        assert low <= item["load"]["cgroup_full_wait_pct"]["cpu"] < high, item
        assert item["load"]["cgroup_wait_pct"]["cpu"] < 60, item
        assert item["reason"] == "cgroup_cpu", item
        assert item["inference"]["threads"] == threads, item
    assert recovered["load"]["cgroup_full_wait_pct"]["cpu"] < 10, recovered
    assert recovered["load"]["cgroup_wait_pct"]["cpu"] < 25, recovered
    for item in samples:
        print(item["workers"], item["reason"], item["load"]["cgroup_full_wait_pct"], item["inference"]["threads"])


if __name__ == "__main__":
    check(sys.stdin)
