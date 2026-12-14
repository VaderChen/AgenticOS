"""核對 dispatch_psi_init.sh 在隔離 Linux 虛擬機輸出的序列埠紀錄。"""
import json
import sys


def check(lines):
    samples = [json.loads(line)["agent_dispatch"] for line in lines if line.startswith("{")]
    idle, busy, recovered = samples
    assert all(item["capacity"] == 4 for item in samples), samples
    assert [item["workers"] for item in samples] == [4, 1, 4], samples
    assert busy["reason"] == "cpu", busy
    assert busy["load"]["cgroup_wait_pct"]["cpu"] >= 60, busy
    assert recovered["load"]["cgroup_wait_pct"]["cpu"] < 25, recovered
    for item in samples:
        print(item["workers"], item["reason"], item["load"]["cgroup_wait_pct"])


if __name__ == "__main__":
    check(sys.stdin)
