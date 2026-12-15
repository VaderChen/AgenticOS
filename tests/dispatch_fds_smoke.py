"""同一條 MCP 連線下，降低再恢復子程序的描述符上限。"""
import json
import os
import resource
import select
import subprocess
import sys

env = dict(os.environ, AGENTICOS_MAX_PARALLEL_SAMPLES="4")
with subprocess.Popen([sys.argv[1], "--mcp", "--allow", "system_pressure"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env) as proc:
    def send(method, params, seq=None):
        message = dict(jsonrpc="2.0", method=method, params=params)
        if seq is not None:
            message["id"] = seq
        print(json.dumps(message), file=proc.stdin, flush=True)
        if seq is not None:
            assert select.select([proc.stdout], [], [], 15)[0], method
            reply = json.loads(proc.stdout.readline())
            assert reply["id"] == seq and "result" in reply, reply
            return reply["result"]

    def sample(seq):
        result = send("tools/call", dict(name="system_pressure", arguments={}), seq)
        budget = result["structuredContent"]["agent_dispatch"]
        left = budget["load"]["process_fds_left"]
        assert left is not None and budget["workers"] <= max(1, (left - 4) // 6)
        print(left, budget["workers"], budget["reason"])
        return left, budget

    try:
        send("initialize", dict(protocolVersion="2025-11-25"), 1)
        send("notifications/initialized", {})
        key = resource.RLIMIT_NOFILE
        limits = resource.prlimit(proc.pid, key)
        before, normal = sample(2)
        resource.prlimit(proc.pid, key, (16, limits[1]))
        low, tight = sample(3)
        assert 0 <= low <= 13 and tight["workers"] == 1
        if normal["workers"] > 1 and tight["reason"] == "capacity":
            raise AssertionError(tight)
        resource.prlimit(proc.pid, key, limits)
        after, recovered = sample(4)
        assert after > low and abs(after - before) <= 2
        assert recovered["reason"] != "process_fds"
    finally:
        proc.stdin.close()
        if proc.poll() is None:
            proc.terminate()
