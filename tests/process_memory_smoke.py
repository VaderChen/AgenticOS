"""在 Linux 用同一個閒置程序核對核心、CLI 與兩種 MCP 呼叫。"""
import json
from pathlib import Path
import subprocess
import sys


def mcp(binary, pid, deferred):
    command = [binary, "--mcp", "--allow", "process_memory"]
    call = dict(name="process_memory", arguments=dict(pid=str(pid)))
    if deferred:
        command.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=call),
    ]
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
    output = subprocess.check_output(command, input=raw, text=True, timeout=20)
    reply = next(r for r in map(json.loads, output.splitlines()) if r.get("id") == 2)
    assert not reply["result"]["isError"], reply
    return json.loads(reply["result"]["structuredContent"]["stdout"])


def check(binary, pid):
    proc = Path("/proc") / str(pid)
    status = dict(line.split(":", 1) for line in (proc / "status").read_text().splitlines())
    cli = ["agenticos-monitor", "process-memory", str(pid)]
    report = json.loads(subprocess.check_output(cli + ["--json"], timeout=10))
    text = subprocess.check_output(cli, text=True, timeout=10)
    for data in [report, mcp(binary, pid, False), mcp(binary, pid, True)]:
        assert data["pid"] == pid and data["start_ticks"] == report["start_ticks"]
        kib = data["kib"]
        assert kib["private_rss"] == kib["private_clean"] + kib["private_dirty"]
        assert kib["private_rss"] >= 8192
        assert kib["shared_rss"] == kib["shared_clean"] + kib["shared_dirty"]
        for field, key in [
            ("VmPTE", "page_tables"), ("VmSize", "virtual_size"), ("VmLck", "locked"),
            ("VmPin", "pinned"), ("VmData", "virtual_data"), ("VmStk", "virtual_stack"),
            ("VmExe", "virtual_code"), ("VmLib", "virtual_library"),
        ]:
            if field in status:
                assert kib[key] == int(status[field].split()[0]), (field, kib, status[field])
            else:
                assert key not in kib
    assert "私有常駐記憶體" in text and "共享常駐記憶體" in text and "堆疊（虛擬）" in text
    print("核心、程序記憶體 CLI、直接和按需 MCP 核對通過")


if __name__ == "__main__":
    helper = "import sys; data=bytearray(8*1024*1024); print('ready',flush=True); sys.stdin.read()"
    with subprocess.Popen([sys.executable, "-c", helper], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as child:
        assert child.stdout.readline().strip() == "ready"
        check(sys.argv[1], child.pid)
