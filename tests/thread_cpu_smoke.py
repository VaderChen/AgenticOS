"""以第一頁以外的忙碌執行緒驗證 Linux CPU 排名。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time


def main():
    stop = threading.Event()
    ready = threading.Event()

    def work():
        until = time.thread_time() + .35
        while time.thread_time() < until:
            pass
        ready.set()
        stop.wait()

    pool = [threading.Thread(target=stop.wait) for _ in range(35)]
    pool.append(threading.Thread(target=work))
    try:
        for worker in pool:
            worker.start()
        assert ready.wait(10)
        # 讓主執行緒也休眠，避免查詢本身增加目標的 CPU 時間。
        subprocess.run([sys.executable, __file__, str(os.getpid()), str(pool[-1].native_id)],
                       timeout=30, check=True)
        def busy():
            while not stop.is_set():
                pass

        current = threading.Thread(target=busy)
        current.start()
        pool.append(current)
        check_live(str(os.getpid()), current.native_id)
    finally:
        stop.set()
        for worker in pool:
            if worker.ident:
                worker.join()


def check(pid, hot):
    def monitor(*args):
        return subprocess.check_output(["agenticos-monitor", *args], text=True, timeout=5)

    def ticks(task):
        fields = (task / "stat").read_text().rsplit(")", 1)[1].split()
        return (-(int(fields[11]) + int(fields[12])), int(task.name))

    tasks = Path("/proc") / pid / "task"
    expected = [tid for _, tid in sorted(map(ticks, tasks.iterdir()))][:32]
    assert expected[0] == int(hot)
    page = json.loads(monitor("threads", pid, "--json"))
    assert page["next_cursor"] and int(hot) not in [t["tid"] for t in page["entries"]]
    ranked = json.loads(monitor("threads", pid, "cpu", "--json"))
    assert ranked["next_cursor"] is None
    assert [t["tid"] for t in ranked["entries"]] == expected
    start = (tasks / pid / "stat").read_text().rsplit(")", 1)[1].split()[19]
    rows = monitor("process-resources", pid, start, "threads-cpu", "--ui").splitlines()
    assert [int(r.split("\t")[1]) for r in rows if r.startswith("T\t")] == expected
    assert mcp(pid, "cpu") == ranked
    print("跨頁 CPU 排名與核心、CLI、桌面及 MCP 一致")


def mcp(pid, cursor):
    requests = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params={"name": "process_threads",
             "arguments": {"pid": pid, "cursor": cursor}}),
    ]
    lines = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in requests)
    out = subprocess.check_output(["agenticos", "--mcp", "--allow", "process_threads"],
                                  text=True, input=lines, timeout=10)
    response = json.loads(out.splitlines()[-1])["result"]
    assert not response["isError"], response
    return json.loads(response["structuredContent"]["stdout"])


def check_live(pid, hot):
    def monitor(*args):
        return subprocess.check_output(["agenticos-monitor", *args], text=True, timeout=8)

    for page in (json.loads(monitor("threads", pid, "live", "--json")), mcp(pid, "live")):
        entries = page["entries"]
        assert page["next_cursor"] is None and len(entries) == 32
        assert entries[0]["tid"] == hot and entries[0]["cpu_percent"] > 0, entries[0]
        assert all(0 <= t["cpu_percent"] <= 100 and t["sample_seconds"] >= 1 for t in entries)
        assert entries == sorted(entries, key=lambda t: (-t["cpu_percent"], t["tid"]))
    output = monitor("threads", pid, "live").splitlines()
    assert "CPU%" in output[0] and int(output[1].split()[0]) == hot
    start = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[19]
    rows = monitor("process-resources", pid, start, "threads-live", "--ui").splitlines()
    first = next(row for row in rows if row.startswith("T\t")).split("\t")
    assert int(first[1]) == hot and 0 < float(first[4]) <= 100
    print("即時 CPU 使用率排名與已知負載一致")


if __name__ == "__main__":
    main() if len(sys.argv) == 1 else check(*sys.argv[1:])
