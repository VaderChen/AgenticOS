"""在隔離的 Linux 容器驗證 MCP 到桌面的選取要求，不啟動 Shell。"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
import socket
import subprocess
import sys

binary = sys.argv[1]


def focus(pane, target="19"):
    messages = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params={
            "name": "terminal_focus_tab", "arguments": {"tab_id": target, "pane": pane}
        }),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **item)) + "\n" for item in messages)
    out = subprocess.check_output(
        [binary, "--mcp", "--allow", "terminal_focus_tab"], text=True, input=data, timeout=18
    )
    return json.loads(out.splitlines()[-1])["result"]["structuredContent"]


with socket.socket(socket.AF_UNIX) as server, ThreadPoolExecutor(1) as worker:
    server.bind("\0agenticos-open-v1-" + str(os.geteuid() or 1000))
    server.listen()
    server.settimeout(6)
    for pane, code, status, field, expected in [
        ("keep", b"f", b"\0", "desktop_acknowledged", True),
        ("1", b"a", b"\6", "reason", "tab_not_found"),
        ("2", b"b", b"\7", "reason", "pane_not_found"),
        ("2", b"b", b"", "execution_state", "outcome_unknown"),
    ]:
        pending = worker.submit(focus, pane)
        with server.accept()[0] as client:
            client.settimeout(5)
            assert client.makefile("rb").read() == b"T" + code + b"19"
            client.sendall(status)
        result = pending.result()
        assert result["tab_id"] == "19" and result["pane"] == pane, result
        assert result[field] == expected, result

    for target in ("first", "last", "previous", "next"):
        pending = worker.submit(focus, "keep", target)
        with server.accept()[0] as client:
            client.settimeout(5)
            assert client.makefile("rb").read() == b"Tf" + target.encode()
            client.sendall(b"\0")
        result = pending.result()
        assert result["tab_id"] == target and result["desktop_acknowledged"], result
    assert focus("keep", "next2")["execution_state"] == "not_dispatched"

assert focus("keep")["execution_state"] == "not_dispatched"
print("終端機 MCP 選取、分頁和窗格不存在、回覆遺失及桌面離線通過")
