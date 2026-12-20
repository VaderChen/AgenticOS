"""在含 agenticos 一般帳號的隔離 Linux 容器用 root 啟動，核對切換帳號時的日界。"""
from datetime import datetime, timedelta, timezone
import json
import os
import subprocess
import sys

assert os.geteuid() == 0


def check(zone, hours):
    def clock():
        return datetime.now(timezone(timedelta(hours=hours))).date().isoformat()
    names = ["daybook_query", "task_query", "inventory_query", "lending_query"]
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized")]
    for i, name in enumerate(names, 2):
        calls.append(dict(id=i, method="tools/call", params=dict(name=name, arguments=dict(request="{}"))))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **c))+"\n" for c in calls)
    start = clock()
    reply = subprocess.check_output([sys.argv[1], "--mcp", "--allow", ",".join(names)], text=True,
                                    env=dict(os.environ, TZ=zone), input=wire, timeout=30)
    end = clock()
    results = {r["id"]:r["result"] for r in map(json.loads, reply.splitlines())}
    for i, name in enumerate(names, 2):
        result = results[i]
        assert not result["isError"], (name, result)
        day = result["structuredContent"]["today"]
        assert day in (start, end), (name, zone, day, start, end)
    print(zone, "切換桌面帳號後四個唯讀工具均符合指定時區", day)


check("EAST-14", 14)
check("WEST12", -12)
