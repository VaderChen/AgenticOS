"""在獨立的 Linux 容器以原生桌面事件迴圈驗證 Agent 背景移窗。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import time

binary, desktop, fonts = sys.argv[1:]
names = ["desktop_workspaces", "desktop_move_window", "desktop_create_workspace",
         "desktop_switch_workspace", "desktop_close_workspace", "desktop_open_background", "desktop_open_group", "desktop_move_group",
         "desktop_pair_windows", "desktop_window_geometry", "desktop_pair_ratio", "desktop_place_window"]
ui = subprocess.Popen([desktop, fonts], env=dict(os.environ, AOS_VIRTUAL_DESKTOP_IPC="1"))
try:
    for attempt in range(150):
        if Path("/tmp/desktops-ready").exists():
            break
        assert ui.poll() is None
        time.sleep(.02)
    else:
        raise TimeoutError("桌面未就緒")
    messages = [{"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                {"method": "notifications/initialized"}]

    def call(i, tool, **args):
        messages.append({"id": i, "method": "tools/call", "params": {"name": names[tool], "arguments": args}})

    call(2, 0)
    for i in range(3, 10):
        call(i, 1, id="terminal", target="new")
    call(10, 0)
    call(11, 1, id="terminal", target="9")
    call(12, 1, id="terminal", target="1")
    for number in range(8, 1, -1):
        call(21-number, 4, target=str(number))
    call(20, 2)
    call(21, 3, target="2")
    call(22, 2)
    call(23, 4, target="1")
    call(24, 4, target="1")
    call(25, 3, target="new")
    call(26, 0)
    call(27, 5, id="calculator", target="new")
    call(28, 5, id="calculator", target="2")
    call(29, 5, id="clock", target="2")
    call(30, 5, id="installer", target="new")
    call(31, 5, id="files", target="1")
    call(32, 5, id="terminal", target="new")
    call(33, 0)
    call(34, 5, id="text-editor", target="2")
    call(35, 5, id="development", target="2")
    call(36, 5, id="text-editor", target="2")
    call(37, 0)
    call(60, 9, id="terminal")
    call(78, 9, id="calculator")
    for n, placement in enumerate(["center","maximized","floating"],79):
        call(n, 11, id="calculator", placement=placement)
    call(82, 0)
    call(61, 8, axis="columns", first="calculator", second="text-editor")
    call(62, 9, id="calculator")
    call(63, 9, id="text-editor")
    call(64, 8, axis="rows", first="terminal", second="calculator")
    for n, axis, percent in [(67, "columns", "60"), (70, "rows", "0"), (73, "rows", "100")]:
        call(n, 10, axis=axis, first="calculator", second="text-editor", percent=percent)
        call(n+1, 9, id="calculator")
        call(n+2, 9, id="text-editor")
    call(83, 11, id="calculator", placement="left")
    call(84, 9, id="calculator")
    call(85, 11, id="calculator", placement="top")
    call(76, 10, axis="columns", first="calculator", second="text-editor", percent="101")
    call(77, 9, id="calculator")
    call(65, 9, id="terminal")
    call(66, 0)
    call(38, 4, target="2")
    call(39, 6, ids="monitor,terminal", target="new")
    call(40, 6, ids="monitor,monitor", target="new")
    call(41, 6, ids="monitor,installer", target="new")
    call(42, 0)
    call(43, 6, ids="monitor,hardware", target="new")
    call(44, 6, ids="monitor,hardware", target="2")
    call(45, 6, ids="files,terminal", target="2")
    call(46, 0)
    call(47, 6, ids="files,hardware", target="2")
    call(48, 4, target="2")
    call(49, 7, ids="terminal,installer", target="new")
    call(50, 7, ids="files,files", target="new")
    call(51, 7, ids="terminal,focused", target="new")
    call(52, 0)
    call(53, 7, ids="monitor,hardware", target="new")
    call(54, 7, ids="monitor,hardware", target="2")
    call(55, 7, ids="files,monitor", target="2")
    call(56, 7, ids="terminal,files,hardware", target="new")
    call(57, 7, ids="files,monitor,hardware,terminal", target="1")
    call(58, 4, target="3")
    call(59, 4, target="2")
    # 每批保留初始化交握，避免整份案例一次塞滿 64 筆待派送佇列。
    replies = ""
    for offset in range(2, len(messages), 32):
        batch = messages[:2] + messages[offset:offset+32]
        data = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in batch)
        replies += subprocess.check_output([binary, "--mcp", "--allow", ",".join(names)],
                                           input=data, text=True, timeout=15)
    results = {}
    for row in map(json.loads, replies.splitlines()):
        n = row["id"]
        if n == 1:
            continue
        assert "result" in row, row
        result = row["result"]
        assert result["isError"] == (n in (11, 25, 30, 31, 32, 39, 40, 41, 45, 49, 50, 51, 64, 76)), row
        if not result["isError"]:
            assert "structuredContent" in result, row
            results[n] = result["structuredContent"]
    for i in range(2, 10):
        state = results[i]
        assert state["current"] == 1 and len(state["desktops"]) == i-1, state
        assert state["desktops"][-1]["windows"] == [{"id": "terminal", "minimized": False}]
    assert results[9] == results[10]
    assert results[12]["desktops"][0] == results[2]["desktops"][0]
    assert results[19] == results[2]
    assert results[20]["current"] == 1 and results[20]["desktops"][1] == {"number": 2, "windows": []}
    assert results[21]["current"] == 2 and results[21]["desktops"] == results[20]["desktops"]
    assert results[22]["current"] == 2 and len(results[22]["desktops"]) == 3
    assert results[23]["current"] == 1 and results[23]["desktops"] == results[20]["desktops"]
    assert results[24] == results[26] == results[2]
    assert results[27] == results[28]
    assert results[27]["desktops"][1]["windows"] == [{"id": "calculator", "minimized": False}]
    assert results[29] == results[33] and results[33]["current"] == 1
    assert len(results[33]["desktops"]) == 2
    assert {w["id"] for w in results[33]["desktops"][1]["windows"]} == {"calculator", "clock"}
    assert results[33]["desktops"][0] == results[2]["desktops"][0]
    assert results[35] == results[36] == results[37]
    assert results[37]["current"] == 1 and results[37]["desktops"][0] == results[2]["desktops"][0]
    assert {w["id"] for w in results[37]["desktops"][1]["windows"]} == {"calculator", "clock", "text-editor", "development"}
    assert results[78] == results[81] and results[82] == results[37]
    assert results[79]["placement"] == "center" and results[80]["placement"] == "maximized"
    assert results[83] == results[84] == results[68]
    assert results[85] == results[74]
    assert results[67]["position"] > results[61]["position"]
    assert results[68]["width"] > results[62]["width"]
    assert results[68]["x"] + results[68]["width"] < results[67]["position"] < results[69]["x"]
    for n in (70, 73):
        top, bottom = results[n+1], results[n+2]
        assert top["placement"] == "top" and bottom["placement"] == "bottom"
        assert top["y"] + top["height"] < results[n]["position"] < bottom["y"]
        assert top["height"] > 0 and bottom["height"] > 0
    assert results[70]["position"] < results[73]["position"]
    assert results[74] == results[77]
    assert results[60] == results[65] and results[66]["current"] == 1
    assert results[62]["placement"] == "left" and results[63]["placement"] == "right"
    assert results[62]["x"] + results[62]["width"] < results[61]["position"] < results[63]["x"]
    assert len(results[38]["desktops"]) == 1
    assert results[42] == results[38]
    assert results[43] == results[44] == results[46]
    assert results[43]["current"] == results[47]["current"] == 1
    assert results[43]["desktops"][0] == results[47]["desktops"][0] == results[38]["desktops"][0]
    assert {w["id"] for w in results[43]["desktops"][1]["windows"]} == {"monitor","hardware"}
    assert {w["id"] for w in results[47]["desktops"][1]["windows"]} == {"monitor","hardware","files"}
    assert len(results[48]["desktops"]) == 1
    assert results[48] == results[52]
    assert results[53] == results[54]
    def members(n):
        assert results[n]["current"] == 1
        return [{w["id"] for w in d["windows"]} for d in results[n]["desktops"]]
    original = members(48)[0]
    pair = {"monitor", "hardware"}
    assert members(53) == [original - pair, pair]
    assert members(55) == [original - pair - {"files"}, pair | {"files"}]
    moved = {"terminal", "files", "hardware"}
    assert members(56) == [original - moved - {"monitor"}, {"monitor"}, moved]
    assert members(57) == [original, set(), set()]
    assert members(59) == [original]
    def windows(*args):
        return json.loads(subprocess.check_output([binary, "--windows", *args, "--json"], timeout=3))

    before = windows("desktop", "move", "calculator", "new")
    assert before["current"] == 1
    for mode in ("center", "maximized", "floating"):
        placed = windows("tile", "calculator", mode)
        assert placed["placement"] == mode
        assert placed == windows("geometry", "calculator")
    assert windows("desktop", "list") == before
    windows("desktop", "close", "2")
    print("CLI 與 MCP 已核對背景置中、最大化、還原、位置讀回及獨立分隔線。")
    Path("/tmp/desktops-done").touch()
    assert ui.wait(timeout=3) == 0
    print("MCP 已驗證跨桌面整組搬移、背景群組開啟、衝突時整組不執行、重複要求、背景建立、移窗、切換、關閉、編號重排及八個桌面上限。")
finally:
    if ui.poll() is None:
        ui.kill()
        ui.wait()
