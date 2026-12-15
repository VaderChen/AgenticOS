"""在隔離 Linux 測試程序中收緊再還原位址空間上限，核對同一條 MCP 連線的調度。"""
import json
import os
from pathlib import Path
import resource
import select
import subprocess
import sys

env = dict(os.environ, AGENTICOS_MAX_PARALLEL_SAMPLES="4")
with subprocess.Popen([sys.argv[1], "--mcp", "--allow", "system_pressure"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env) as proc:
    def send(method, params, seq=None):
        msg = dict(jsonrpc="2.0", method=method, params=params)
        if seq is not None:
            msg["id"] = seq
        print(json.dumps(msg), file=proc.stdin, flush=True)
        if seq is not None:
            assert select.select([proc.stdout], [], [], 15)[0], method
            reply = json.loads(proc.stdout.readline())
            assert reply["id"] == seq and "result" in reply, reply
            return reply["result"]

    def sample(seq):
        result = send("tools/call", dict(name="system_pressure", arguments={}), seq)
        budget = result["structuredContent"]["agent_dispatch"]
        left = budget["load"]["process_as_left_mib"]
        print(left, budget["workers"], budget["reason"], flush=True)
        if left is not None:
            assert budget["workers"] <= max(1, (left - 8) // 8), budget
        return left, budget

    try:
        send("initialize", dict(protocolVersion="2025-11-25"), 1)
        send("notifications/initialized", {})
        key = resource.RLIMIT_AS
        limits = resource.prlimit(proc.pid, key)
        before, normal = sample(2)
        if limits[0] == resource.RLIM_INFINITY:
            assert before is None
        for seq, room in enumerate([35, 27, 19], 3):
            rows = Path(f"/proc/{proc.pid}/status").read_text().splitlines()
            used = int(next(row for row in rows if row.startswith("VmSize:")).split()[1]) * 1024
            resource.prlimit(proc.pid, key, (used + room * 1048576, limits[1]))
            left, budget = sample(seq)
            assert left is not None and abs(left - room) <= 2
            if room == 19:
                assert budget["workers"] == 1
                assert budget["reason"] != "capacity" or budget["capacity"] == 1
        resource.prlimit(proc.pid, key, limits)
        after, recovered = sample(6)
        assert (after is None) == (before is None)
        assert recovered["reason"] != "process_as"
    finally:
        proc.stdin.close()
        if proc.poll() is None:
            proc.terminate()
