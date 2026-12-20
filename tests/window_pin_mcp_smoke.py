"""使用隔離的桌面事件迴圈，驗證置頂、取消置頂、交換位置及焦點。"""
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


def invoke(name, deferred, **arguments):
    params = dict(name=name, arguments=arguments)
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
    return result["structuredContent"]


def action(key, operation, deferred=False):
    data = invoke(name, deferred, id=key, action=operation)
    assert data["execution_state"] == "state_verified" and data["window"]["id"] == key, data
    if operation.endswith("-others"):
        assert data["window"]["active"] and data["action"] == operation
        return data["changed"]
    return data["window"]


def row(rows, key):
    return next(r for r in rows if r["id"] == key)


for query in ["視窗排列紀錄", "window layout history", "ウィンドウ配置の履歴", "창 배치 기록"]:
    data = subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"])
    assert json.loads(data)["matches"][0]["tool"]["name"] == "desktop_layout_history", query

for query in ["重做視窗排列", "redo window layout", "ウィンドウ配置をやり直す", "창 배치 다시 실행",
              "復原視窗排列", "undo window layout", "ウィンドウ配置を元に戻す", "창 배치 실행 취소", "視窗置頂", "取消置頂", "always on top", "unpin window", "最小化其他視窗", "restore other windows", "他のウィンドウを最小化", "다른 창 최소화"]:
    data = subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"])
    tool = json.loads(data)["matches"][0]["tool"]
    assert tool["name"] == name, (query, tool["name"])
    assert set(tool["parameters"]["properties"]["action"]["enum"]) == {"pin", "unpin", "focus", "minimize", "minimize-others", "restore-others", "undo-layout", "redo-layout"}

for query in ["現在有哪些視窗置頂", "置頂視窗清單", "which window is always on top", "항상 위 창", "ウィンドウ最前面"]:
    data = subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"])
    tool = json.loads(data)["matches"][0]["tool"]
    assert tool["name"] == "desktop_windows", (query, tool["name"])

for query in ["交換視窗位置", "swap windows", "ウィンドウを入れ替える", "창 위치 바꾸기"]:
    data = subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"])
    tool = json.loads(data)["matches"][0]["tool"]
    assert tool["name"] == "desktop_swap_windows", (query, tool["name"])
    assert set(tool["parameters"]["required"]) == {"first", "second"}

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
    assert subprocess.run([binary, "--windows", "swap", "terminal", "clock"], capture_output=True).returncode
    lock.unlink()
    assert windows("desktop", "list") == before
    assert action("terminal", "minimize-others") == ["clock"]
    windows("desktop", "move", "clock", "2")
    assert not action("terminal", "restore-others")
    windows("desktop", "move", "clock", "1")
    assert not action("terminal", "restore-others")
    assert row(windows("list", "--details"), "clock")["minimized"]
    windows("pair", "rows", "terminal", "clock")
    keys = ("terminal", "clock")

    def geometry():
        return [windows("geometry", key) for key in keys]

    initial = geometry()
    assert subprocess.run([binary, "--windows", "swap", "terminal", "terminal"], capture_output=True).returncode
    assert subprocess.run([binary, "--windows", "swap", "terminal", "files"], capture_output=True).returncode
    for mode in (None, False, True, None):
        previous = geometry()
        receipt = windows("swap", *keys) if mode is None else invoke(
            "desktop_swap_windows", mode, first=keys[0], second=keys[1])
        if mode is not None:
            assert receipt["execution_state"] == "state_verified", receipt
        assert receipt["before"] == previous and receipt["desktop"] == 1, receipt
        assert receipt["windows"] == geometry() == [dict(previous[1-i], id=key) for i, key in enumerate(keys)]
        assert row(windows("list"), "terminal")["active"]
    assert geometry() == initial
    for mode in (None, False, True):
        windows("pair", "columns", *keys, "46")
        changed = geometry()
        assert changed != initial
        state = windows("layout-history", "clock")
        assert state["desktop"] == 1 and state["limit"] == 16 and not state["redo"]["steps"]
        assert state["undo"]["available"] and set(state["undo"]["ids"]) == set(keys)
        assert state["undo"]["steps"] > 1
        if mode is not None:
            assert invoke("desktop_layout_history", mode, id="terminal") == state
        lock.touch()
        assert subprocess.run([binary, "--windows", "undo-layout", "clock"], capture_output=True).returncode
        assert subprocess.run([binary, "--windows", "layout-history", "clock"], capture_output=True).returncode
        lock.unlink()
        assert geometry() == changed
        assert subprocess.run([binary, "--windows", "undo-layout", "files"], capture_output=True).returncode
        restored = windows("undo-layout", "clock") if mode is None else invoke(
            name, mode, id="clock", action="undo-layout")
        if mode is not None:
            assert restored["execution_state"] == "state_verified", restored
        assert restored["desktop"] == 1 and restored["id"] == "clock" and restored["action"] == "undo-layout"
        assert len(restored["windows"]) == 2 and [row(restored["windows"], k) for k in keys] == initial == geometry()
        after = windows("layout-history", "terminal")
        assert after["redo"] == dict(steps=1, available=True, ids=state["undo"]["ids"])
        assert after["undo"]["steps"] == state["undo"]["steps"] - 1
        lock.touch()
        assert subprocess.run([binary, "--windows", "redo-layout", "clock"], capture_output=True).returncode
        lock.unlink()
        assert subprocess.run([binary, "--windows", "redo-layout", "files"], capture_output=True).returncode
        assert geometry() == initial
        redone = windows("redo-layout", "terminal") if mode is None else invoke(
            name, mode, id="terminal", action="redo-layout")
        if mode is not None:
            assert redone["execution_state"] == "state_verified", redone
        assert redone["action"] == "redo-layout" and redone["id"] == "terminal" and redone["desktop"] == 1
        assert [row(redone["windows"], k) for k in keys] == changed == geometry()
        assert windows("layout-history", "clock") == state
        assert subprocess.run([binary, "--windows", "redo-layout", "terminal"], capture_output=True).returncode
        windows("undo-layout", "terminal")
        windows("undo-layout", "clock")
        assert windows("layout-history", "terminal")["redo"]["steps"] == 2 and geometry() != initial
        windows("redo-layout", "terminal")
        assert geometry() == initial
        assert row(windows("list"), "terminal")["active"]
    assert subprocess.run([binary, "--windows", "undo-layout", "focused"], capture_output=True).returncode
    Path("/tmp/window-pair-done").touch()
    assert ui.wait(timeout=3) == 0
    print("視窗置頂、取消置頂、重複操作、最小化、背景焦點、位置交換、排列歷史、多步復原與重做、CLI 與兩種 MCP 模式通過")
finally:
    if ui.poll() is None:
        ui.kill()
        ui.wait()
