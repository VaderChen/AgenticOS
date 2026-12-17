"""在 Linux 核對大頁面資訊，前後採樣不同時不假設記憶體用量固定。"""
import json
import os
from pathlib import Path
import subprocess
import sys

root = Path(sys.argv[1]).resolve()
agent = root / "agenticos"
monitor = Path(sys.argv[2]) if len(sys.argv)>2 else root / "agenticos-monitor"
fields = {
    "AnonHugePages": "anon_huge_bytes",
    "FileHugePages": "file_huge_bytes",
    "ShmemHugePages": "shared_huge_bytes",
    "Hugetlb": "hugetlb_bytes",
}


def meminfo():
    return {key: int(body.split()[0])*1024
            for key, body in (line.split(":", 1) for line in Path("/proc/meminfo").read_text().splitlines())
            if key in fields}


def run(*args, data=""):
    return subprocess.check_output(args, input=data, text=True, timeout=20)


def mcp(deferred):
    command = [agent, "--mcp", "--allow", "memory_status"]
    call = dict(name="memory_status", arguments={})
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


for mode, read in [
    ("CLI", lambda: json.loads(run(monitor, "memory-status", "--json"))),
    ("本機工具", lambda: json.loads(json.loads(run(agent, "--local-tool", "memory_status", "{}"))["stdout"])),
    ("直接 MCP", lambda: mcp(False)),
    ("按需 MCP", lambda: mcp(True)),
]:
    before = meminfo()
    report = read()
    after = meminfo()
    directory = "/run/.agenticos-cache"
    if any(line.split()[:3] == ["agenticos-cache", directory, "tmpfs"]
           for line in Path("/proc/self/mounts").read_text().splitlines()):
        stat = os.statvfs(directory)
        cache = report["ram_cache"]
        assert cache["total_bytes"] == stat.f_blocks * stat.f_frsize
        assert cache["used_bytes"] + cache["available_bytes"] == cache["total_bytes"]
        assert type(cache["noswap"]) is bool
        print(mode, cache)
    else:
        assert "ram_cache" not in report
    for key, name in fields.items():
        value = report[name]
        if key in before:
            assert type(value) is int and value >= 0 and value % 1024 == 0
            if before[key] == after[key] and value != before[key]:
                # 重新取樣，避免其他程序短暫釋放或配置大頁面造成誤判。
                now = meminfo()
                retry = read()[name]
                if now[key] == meminfo()[key]:
                    assert retry == now[key], (mode, key, retry, now[key])
        else:
            assert value is None
    assert report["used_bytes"] + report["available_bytes"] == report["total_bytes"]
    print(mode, {key: report[field] for key, field in fields.items()})
