"""在 Linux 檢查活動監視器、本機工具和 MCP 的整機 CPU 取樣。"""
import json
import subprocess
import sys


def invoke(*args, data=""):
    return subprocess.check_output(args, input=data, text=True, timeout=20)


def check(result):
    assert result["exit_code"] == 0
    report = json.loads(result["stdout"])
    assert report["scope"] == "kernel_visible_cpus"
    assert report["sample_ms"] >= 1000
    overall = report["overall"]
    assert overall is not None, "整機計數中斷"
    assert 0 <= overall["busy_percent"] <= 100
    assert abs(sum(v for v in overall.values() if v is not None) - 100) < 1e-6
    assert len(report["cpus"]) <= 16
    print(report["sample_ms"], overall)


def main(binary, monitor):
    args = {"cursor": "0", "mode": "sample"}
    assert json.loads(invoke(monitor, "cpu-activity", "--json"))["overall"] is None
    assert "整機\t" in invoke(monitor, "cpu-activity", "--sample")
    check(json.loads(invoke(binary, "--local-tool", "cpu_activity", json.dumps(args))))
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name="cpu_activity", arguments=args)),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
    reply = invoke(binary, "--mcp", "--allow", "cpu_activity", data=data)
    check(json.loads(reply.splitlines()[-1])["result"]["structuredContent"])


if __name__ == "__main__":
    main(*sys.argv[1:])
