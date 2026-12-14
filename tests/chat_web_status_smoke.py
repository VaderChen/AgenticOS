"""隔離 Linux 測試，透過既有控制程式比對 CLI 與 MCP。"""
import json
import subprocess
import sys


def run(*args, data=""):
    return subprocess.check_output(args, input=data, text=True, timeout=15)


def report(reply):
    assert reply["exit_code"] == 0
    return json.loads(reply["stdout"])


def main(binary):
    lines = run("/usr/local/sbin/agenticos-chat-web", "status").splitlines()
    expected = {}
    for line in lines:
        url, enabled, running = line.split()
        protocol = url.split(":", 1)[0]
        expected[protocol] = dict(url=url, enabled=enabled == "enabled=true",
                                  running=running == "running=true",
                                  startup_matches_runtime=enabled[8:] == running[8:])
    assert set(expected) == {"http", "https"}
    assert report(json.loads(run(binary, "--local-tool", "chat_web_status", "{}"))) == expected
    calls = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name="chat_web_status", arguments={})),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **call)) + "\n" for call in calls)
    rpc = run(binary, "--mcp", "--allow", "chat_web_status", data=data)
    assert report(json.loads(rpc.splitlines()[-1])["result"]["structuredContent"]) == expected
    assert lines == run("/usr/local/sbin/agenticos-chat-web", "status").splitlines()
    print("網頁對話狀態 CLI、MCP 與唯讀查詢通過")


if __name__ == "__main__":
    main(sys.argv[1])
