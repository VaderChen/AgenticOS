"""以測試程序核對活動監視器 CLI、本機工具與兩種 MCP 入口的資源搜尋。"""
import json
import os
from pathlib import Path
import subprocess
import sys

root = Path(sys.argv[1]).resolve()
agent = root / "agenticos"
monitor = root / "agenticos-monitor"
pid = os.getpid()
query = f"UID:{os.geteuid()} threads>=1 RSS>=1 time>=0 VIRT>=1 pid:{pid}"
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
    assert resources["rss_kib"] >= 1024 and resources["virtual_kib"] >= 1024
    assert resources["cpu_seconds"] >= 0 and resources["threads"] >= 1
    assert "cpu_percent" not in resources

assert "resources" not in search(str(pid))["entries"][0]
assert "RSS_KIB" in run(monitor, "processes", "--state", "all", "--search", query)
for field in ("rss", "threads", "virt", "time"):
    assert search(f"{field}>=4294967295 pid:{pid}")["total"] == 0
for bad in ("threads>=-1", "cpu>=", "rss>=4294967296", "time>=0 TIME>=2", "virt>=2.5"):
    proc = subprocess.run([monitor, "processes", "--state", "all", "--search", bad, "--json"],
                          capture_output=True, timeout=5)
    assert proc.returncode and not proc.stdout
assert search(f"cpu>=0 pid:{pid}")["entries"][0]["resources"]["cpu_percent"] >= 0
# 僅在容器內短暫運行單一工作程序，核對正值門檻及混合條件。
with subprocess.Popen([sys.executable, "-c", "import time; end=time.monotonic()+5\nwhile time.monotonic()<end: pass"]) as worker:
    try:
        report = search(f"cpu>=1 threads>=1 ppid:{pid}")
        match = next(row for row in report["entries"] if row["pid"] == worker.pid)
        assert match["resources"]["cpu_percent"] >= 1
        print("工作程序 CPU 使用率", match["resources"]["cpu_percent"], "%")
    finally:
        worker.terminate()
print("五種資源門檻、數值驗證、CLI、本機工具與 MCP 篩選通過")
