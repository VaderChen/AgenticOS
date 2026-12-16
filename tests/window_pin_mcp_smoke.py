"""使用隔離的桌面事件迴圈，驗證置頂、取消置頂及不搶焦點。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import time

binary, desktop, fonts = sys.argv[1:]
name = "desktop_window_action"


def windows(*args):
    return json.loads(subprocess.check_output([binary, "--windows", *args, "--json"], timeout=4))


def action(key, operation, deferred=False):
    params = dict(name=name, arguments=dict(id=key, action=operation))
    if deferred:
        params = dict(name="agenticos.call", arguments=params)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),
                dict(id=2, method="tools/call", params=params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in messages)
    args = [binary, "--mcp", "--allow", name]
    if deferred:
        args.append("--defer-tools")
    reply = subprocess.check_output(args, input=wire, text=True, timeout=5)
    result = json.loads(reply.splitlines()[-1])["result"]
    assert not result["isError"], result
    data = result["structuredContent"]
    assert data["execution_state"] == "state_verified" and data["window"]["id"] == key, data
    if operation.endswith("-others"):
        assert data["window"]["active"] and data["action"] == operation
        return data["changed"]
    return data["window"]


def row(rows, key):
    return next(r for r in rows if r["id"] == key)


for query in ["視窗置頂", "取消置頂", "always on top", "unpin window", "最小化其他視窗", "restore other windows", "他のウィンドウを最小化", "다른 창 최소화"]:
    data = subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"])
    tool = json.loads(data)["matches"][0]["tool"]
    assert tool["name"] == name, (query, tool["name"])
    assert set(tool["parameters"]["properties"]["action"]["enum"]) == {"pin", "unpin", "focus", "minimize", "minimize-others", "restore-others"}

for query in ["現在有哪些視窗置頂", "置頂視窗清單", "which window is always on top", "항상 위 창", "ウィンドウ最前面"]:
    data = subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"])
    tool = json.loads(data)["matches"][0]["tool"]
    assert tool["name"] == "desktop_windows", (query, tool["name"])

ui = subprocess.Popen([desktop, fonts], env=dict(os.environ, AOS_WINDOW_PAIR_IPC="1"))
try:
    for _ in range(150):
        if Path("/tmp/window-pair-ready").exists():
            break
        assert ui.poll() is None
        time.sleep(.02)
    else:
        raise TimeoutError("桌面未就緒")
    assert row(windows("pin", "terminal"), "terminal")["pinned"]
    assert not row(windows("unpin", "terminal"), "terminal")["pinned"]
    assert action("terminal", "minimize")["minimized"]
    for op in ["pin", "pin", "unpin", "unpin"]:
        state = action("terminal", op)
        assert state["pinned"] == (op == "pin") and state["minimized"] and not state["active"]
    assert action("terminal", "focus")["active"]
    windows("desktop", "open", "files", "new")
    before = windows("desktop", "list")
    for op in ["pin", "unpin"]:
        state = action("files", op, True)
        assert state["pinned"] == (op == "pin") and not state["active"]
        current = windows("list", "--details")
        assert row(current, "terminal")["active"] and row(current, "files")["pinned"] == state["pinned"]
        assert windows("desktop", "list") == before
    for deferred in [False, True]:
        assert action("terminal", "minimize-others", deferred) == ["clock"]
        assert action("terminal", "minimize-others", deferred) == []
        listed = windows("list", "--details")
        assert row(listed, "terminal")["active"] and row(listed, "clock")["minimized"]
        assert not row(listed, "files")["minimized"]
        assert action("terminal", "restore-others", deferred) == ["clock"]
        assert windows("desktop", "list") == before
    assert subprocess.run([binary, "--windows", "minimize-others", "clock"], capture_output=True).returncode
    assert windows("desktop", "list") == before
    assert windows("minimize-others", "terminal")["changed"] == ["clock"]
    assert windows("restore-others", "terminal")["changed"] == ["clock"]
    lock = Path("/tmp/window-pair-lock")
    lock.touch()
    assert subprocess.run([binary, "--windows", "minimize-others", "terminal"], capture_output=True).returncode
    lock.unlink()
    assert windows("desktop", "list") == before
    assert action("terminal", "minimize-others") == ["clock"]
    windows("desktop", "move", "clock", "2")
    assert not action("terminal", "restore-others")
    windows("desktop", "move", "clock", "1")
    assert not action("terminal", "restore-others")
    assert row(windows("list", "--details"), "clock")["minimized"]
    windows("pair", "rows", "terminal", "clock")
    Path("/tmp/window-pair-done").touch()
    assert ui.wait(timeout=3) == 0
    print("視窗置頂、取消置頂、重複操作、最小化、背景焦點與兩種 MCP 模式通過")
finally:
    if ui.poll() is None:
        ui.kill()
        ui.wait()
