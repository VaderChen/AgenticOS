"""以測試程序核對活動監視器 CLI、本機工具與兩種 MCP 入口的資源搜尋。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import time

root = Path(sys.argv[1]).resolve()
agent = root / "agenticos"
monitor = root / "agenticos-monitor"
pid = os.getpid()
nice = os.getpriority(os.PRIO_PROCESS, pid)
query = f"UID:{os.geteuid()} Nice>=-20 nice<=19 AGE>=0s age<=5M threads>=1 threads<=64 RSS>=1024KiB rss<=4GiB time>=0 time<=1d VIRT>=1MiB virt<=64gIb pid:{pid}"
args = dict(query=query, filter="all", cursor="0")


def run(*command, data=""):
    return subprocess.check_output(command, input=data, text=True, timeout=12)


def search(text):
    return json.loads(run(monitor, "processes", "--state", "all", "--search", text, "--json"))


def mcp(deferred):
    command = [agent, "--mcp", "--allow", "process_search"]
    call = dict(name="process_search", arguments=args)
    if deferred:
        command.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    requests = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=call),
    ]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **message))+"\n" for message in requests)
    reply = next(r for r in map(json.loads, run(*command, data=wire).splitlines()) if r.get("id") == 2)
    assert not reply["result"]["isError"], reply
    return json.loads(reply["result"]["structuredContent"]["stdout"])


for report in (search(query), json.loads(json.loads(run(agent, "--local-tool", "process_search",
                                                       json.dumps(args)))["stdout"]), mcp(False), mcp(True)):
    assert report["total"] == sum(report["counts"].values()) == 1
    row, = report["entries"]
    assert row["pid"] == pid
    resources = row["resources"]
    assert resources["nice"] == nice
    assert resources["rss_kib"] >= 1024 and resources["virtual_kib"] >= 1024
    assert resources["cpu_seconds"] >= 0 and resources["threads"] >= 1
    assert "cpu_percent" not in resources
    assert 0 <= resources["age_seconds"] <= 300
    elapsed = time.clock_gettime(time.CLOCK_BOOTTIME) - row["start_ticks"] / os.sysconf("SC_CLK_TCK")
    assert 0 <= elapsed - resources["age_seconds"] < 3

assert "resources" not in search(str(pid))["entries"][0]
assert "nice" not in search(f"threads>=1 pid:{pid}")["entries"][0]["resources"]
assert "NICE" in run(monitor, "processes", "--state", "all", "--search", query)
assert search(f"nice>={nice:+d} nice<={nice} pid:{pid}")["total"] == 1
if nice < 19:
    assert not search(f"nice>={nice+1} pid:{pid}")["entries"]
if nice > -20:
    assert not search(f"nice<={nice-1} pid:{pid}")["entries"]
assert "RSS_KIB" in run(monitor, "processes", "--state", "all", "--search", query)
assert "AGE_S" in run(monitor, "processes", "--state", "all", "--search", query)
assert "age_seconds" not in search(f"time>=0 pid:{pid}")["entries"][0]["resources"]
with subprocess.Popen(["sleep","15"]) as sleeping:
    try:
        time.sleep(1.1)
        query_age = f"age>=1 time<=0 pid:{sleeping.pid}"
        assert search(query_age)["entries"][0]["resources"]["age_seconds"] >= 1
        assert not search(f"age<=0 pid:{sleeping.pid}")["entries"]
    finally:
        sleeping.terminate()
for field in ("rss", "threads", "virt", "time", "age"):
    assert search(f"{field}>=4294967295 pid:{pid}")["total"] == 0
    assert search(f"{field}<=4294967295 pid:{pid}")["total"] == 1
    if field not in ("time", "age"):
        assert search(f"{field}<=0 pid:{pid}")["total"] == 0
threads = len(os.listdir("/proc/self/task"))
assert search(f"threads<={threads} threads>={threads} pid:{pid}")["total"] == 1
assert search(f"cpu<=4294967295 pid:{pid}")["entries"][0]["resources"]["cpu_percent"] >= 0
assert search(f"time<=24h age<=1d virt<=1TiB pid:{pid}")["total"] == 1
assert search(f"age>=1h pid:{pid}")["total"] == 0
assert search(f"rss>=4294967295TiB pid:{pid}")["total"] == 0
for bad in ("nice<=-21","nice>=20","nice>=1s","nice>=0 nice<=-1","nice>=-",
            "nice<=+","nice>=--1","nice>=0 NICE>=0","age>=1h age<=59m", "rss>=1GiB rss<=1023MiB", "time>=1ms", "age>=m",
            "threads<=4s", "cpu>=2%%", "virt>=1GB", "rss>=4294967296KiB", "age>=1h30m",
            "time>=1.5h", "cpu>=1GiB", "age>=2 age<=1", "age<=-1", "age>=1 AGE>=2", "threads>=-1", "cpu>=", "rss>=4294967296", "time>=0 TIME>=2", "virt>=2.5",
            "threads<=1 THREADS<=2", "rss<=4294967296", "cpu<=-1", "time<=",
            "virt>=9 virt<=8", "threads<=2 threads>=3"):
    proc = subprocess.run([monitor, "processes", "--state", "all", "--search", bad, "--json"],
                          capture_output=True, timeout=5)
    assert proc.returncode and not proc.stdout
assert search(f"cpu>=0 pid:{pid}")["entries"][0]["resources"]["cpu_percent"] >= 0
# 僅在容器內短暫運行單一工作程序，核對正值門檻及混合條件。
with subprocess.Popen([sys.executable, "-c", "import time; end=time.monotonic()+5\nwhile time.monotonic()<end: pass"]) as worker:
    try:
        report = search(f"cpu>=1% threads>=1 ppid:{pid}")
        match = next(row for row in report["entries"] if row["pid"] == worker.pid)
        assert match["resources"]["cpu_percent"] >= 1
        print("工作程序 CPU 使用率", match["resources"]["cpu_percent"], "%")
    finally:
        worker.terminate()
print("七種資源門檻、數值驗證、CLI、本機工具與 MCP 篩選通過")
