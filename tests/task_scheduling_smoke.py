"""比對休眠測試程序的核心讀值、監視器、桌面記錄與本機 MCP。"""
import json
import subprocess
import time
from pathlib import Path

with subprocess.Popen(["sleep", "30"]) as child:
    try:
        pid = str(child.pid)
        proc = Path("/proc") / pid
        for _ in range(200):
            if (proc / "stat").read_text().rsplit(")", 1)[1].split()[0] == "S":
                break
            time.sleep(.01)
        status = dict(line.split(":", 1) for line in (proc / "status").read_text().splitlines())
        expected = dict(voluntary_switches=int(status["voluntary_ctxt_switches"]),
                        involuntary_switches=int(status["nonvoluntary_ctxt_switches"]))
        if (proc / "schedstat").exists():
            expected["schedstat"] = dict(zip(("runtime_ns", "runqueue_wait_ns", "timeslices"),
                                              map(int, (proc / "schedstat").read_text().split())))
        else:
            expected["schedstat"] = None
        def monitor(*args):
            return subprocess.check_output(["agenticos-monitor", *args], text=True, timeout=5)
        cli = json.loads(monitor("scheduling", pid, "--json"))
        assert all(cli[k] == v for k, v in expected.items()), (cli, expected)
        assert "自願切換次數" in monitor("scheduling", pid)
        records = monitor("process-resources", pid, str(cli["start_ticks"]), "runtime", "--ui")
        for key in ("runtime", "runqueue_wait", "timeslices", "voluntary", "involuntary"):
            assert "\nK\t"+key+"\t" in records
        requests = [
            dict(id=1, method="initialize", params={"protocolVersion":"2025-11-25"}),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call", params={"name":"task_scheduling","arguments":{"pid":pid}}),
        ]
        lines = "".join(json.dumps(dict(jsonrpc="2.0", **item))+"\n" for item in requests)
        out = subprocess.check_output(["agenticos","--mcp","--allow","task_scheduling"],
                                      text=True, input=lines, timeout=10)
        response = json.loads(out.splitlines()[-1])["result"]
        assert not response["isError"], response
        assert json.loads(response["structuredContent"]["stdout"]) == cli
        print("核心、排程 CLI、桌面與 MCP 一致", expected)
    finally:
        child.terminate()
