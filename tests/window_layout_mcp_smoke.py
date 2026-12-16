"""在獨立的 Linux 容器以原生桌面事件迴圈驗證 Agent 視窗排列。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import time

binary, desktop, fonts = sys.argv[1:]
names = ["desktop_window_geometry", "desktop_place_window", "desktop_pair_windows", "desktop_split_windows"]
for term, name in zip(["視窗座標", "視窗置中", "視窗並排", "調整分隔線", "背景視窗置中", "背景視窗貼齊"], names + [names[1]] * 2):
    result = subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"])
    assert json.loads(result)["matches"][0]["tool"]["name"] == name, (term, result[:300])

names.append("desktop_arrange_group")
pairs = {
    "left-main": ["left-two-thirds", "right-third"],
    "right-main": ["right-two-thirds", "left-third"],
    "top-main": ["top-two-thirds", "bottom-third"],
    "bottom-main": ["bottom-two-thirds", "top-third"],
}
for term in ("雙窗一大一小","三窗上下排列","三窗並排", "右側主窗", "上方主窗", "下方主窗", "tile four windows", "3つのウィンドウを並べる", "창 4개 배치"):
    hit = json.loads(subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"]))
    tool = hit["matches"][0]["tool"]
    assert tool["name"] == names[-1], (term,tool)
    assert set(tool["parameters"]["properties"]["layout"]["enum"]) == {*pairs,"rows","thirds","left-stack","right-stack","top-stack","bottom-stack","grid"}

ui = subprocess.Popen([desktop, fonts], env=dict(os.environ, AOS_WINDOW_PAIR_IPC="1", AOS_WINDOW_WIDE="1"))
try:
    for attempt in range(150):
        if Path("/tmp/window-pair-ready").exists():
            break
        assert ui.poll() is None
        time.sleep(.02)
    else:
        raise TimeoutError("桌面未就緒")
    for side in ("left-two-thirds","right-two-thirds"):
        placed = json.loads(subprocess.check_output(
            [binary, "--windows", "tile", "terminal", side, "--json"], timeout=4))
        assert placed["placement"] == side, placed
    for side in ("left","center","right"):
        placed = json.loads(subprocess.check_output(
            [binary, "--windows", "tile", "terminal", side+"-third", "--json"], timeout=4))
        assert placed["placement"] == side+"-third", placed
    subprocess.check_output([binary, "--windows", "tile", "terminal", "floating"], timeout=4)
    messages = [{"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                {"method": "notifications/initialized"}]

    def call(i, tool, **args):
        messages.append({"id": i, "method": "tools/call", "params": {"name": names[tool], "arguments": args}})

    call(2, 0, id="terminal")
    call(3, 1, id="terminal", placement="center")
    call(4, 0, id="terminal")
    call(5, 1, id="terminal", placement="floating")
    for i, side in enumerate(("left", "center", "right")):
        call(13+i, 1, id="terminal", placement=side+"-third")
    call(16, 0, id="terminal")
    call(27, 1, id="terminal", placement="left-two-thirds")
    call(28, 1, id="terminal", placement="right-two-thirds")
    call(17, 1, id="terminal", placement="floating")
    three = "terminal,clock,text-editor"
    four = three+",calculator"
    for i, mode in enumerate(pairs, 35):
        call(i, 4, layout=mode, ids="terminal,clock")
    call(29, 4, layout="rows", ids=three)
    for i,side in enumerate(("top-third","middle-third","bottom-third","top-two-thirds","bottom-two-thirds"),30):
        call(i, 1, id="terminal", placement=side)
    call(18, 4, layout="thirds", ids=three)
    call(19, 4, layout="left-stack", ids=three)
    stacks = {
        "right-stack": ["right","top-left","bottom-left"],
        "top-stack": ["top","bottom-left","bottom-right"],
        "bottom-stack": ["bottom","top-left","top-right"],
    }
    for number, mode in enumerate(stacks, 24):
        call(number, 4, layout=mode, ids=three)
    call(20, 4, layout="grid", ids=four)
    call(21, 4, layout="grid", ids=three)
    call(22, 4, layout="thirds", ids="terminal,clock,clock")
    call(23, 0, id="terminal")
    call(6, 2, axis="columns", first="terminal", second="clock")
    call(7, 3, axis="columns", percent="55")
    call(8, 0, id="terminal")
    call(9, 0, id="clock")
    call(10, 2, axis="rows", first="terminal", second="terminal")
    call(11, 3, axis="rows", percent="101")
    call(12, 2, axis="rows", first="terminal", second="clock")
    data = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    replies = subprocess.check_output([binary, "--mcp", "--allow", ",".join(names)],
                                      input=data, text=True, timeout=15)
    results = {}
    for row in map(json.loads, replies.splitlines()):
        n = row["id"]
        if n == 1:
            continue
        result = row["result"]
        assert result["isError"] == (n in (10, 11, 21, 22)), row
        results[n] = result["structuredContent"]
    for i, (mode, slots) in enumerate(pairs.items(), 35):
        windows = results[i]["windows"]
        assert [w["placement"] for w in windows] == slots
        assert [w["id"] for w in windows] == ["terminal", "clock"]
        axis, size = ("x","width") if i <= 36 else ("y","height")
        assert abs(windows[0][size] - 2*windows[1][size] - 6) <= 2
        first, last = sorted(windows, key=lambda w:w[axis])
        assert first[axis] + first[size] + 6 == last[axis]
    rows = [results[i] for i in (30,31,32)]
    assert max(w["height"] for w in rows) - min(w["height"] for w in rows) <= 1
    for top,bottom in zip(rows, rows[1:]):
        assert top["y"] + top["height"] + 6 == bottom["y"]
    for i in (0,1):
        wide = results[33+i]
        assert wide["y"] == rows[i]["y"]
        assert wide["y"]+wide["height"] == rows[i+1]["y"]+rows[i+1]["height"]
    for n, placements in [(29, ["top-third","middle-third","bottom-third"]),
                          (18, ["left-third","center-third","right-third"]),
                          *enumerate(stacks.values(), 24),
                          (19, ["left","top-right","bottom-right"]),
                          (20, ["top-left","top-right","bottom-left","bottom-right"])]:
        group = results[n]
        assert group["desktop"] == 1
        assert [w["id"] for w in group["windows"]] == (four if n==20 else three).split(",")
        assert [w["placement"] for w in group["windows"]] == placements
    assert results[20]["windows"][0] == results[23]
    assert all(results[i]["execution_state"]=="not_dispatched" for i in (21,22))
    assert results[2] == results[5] and results[3] == results[4]
    assert results[15] == results[16] and results[2] == results[17]
    thirds = [results[i] for i in (13, 14, 15)]
    assert [r["placement"] for r in thirds] == ["left-third","center-third","right-third"]
    assert max(r["width"] for r in thirds) - min(r["width"] for r in thirds) <= 1
    for left, right in zip(thirds, thirds[1:]):
        assert left["x"] + left["width"] + 6 == right["x"]
    wide_left,wide_right = results[27],results[28]
    assert wide_left["placement"] == "left-two-thirds" and wide_right["placement"] == "right-two-thirds"
    assert wide_left["x"] == thirds[0]["x"] and wide_left["x"]+wide_left["width"]+6 == thirds[2]["x"]
    assert wide_right["x"] == thirds[1]["x"] and wide_right["x"]+wide_right["width"] == thirds[2]["x"]+thirds[2]["width"]
    assert results[3]["placement"] == "center"
    for key in ("width", "height"):
        assert results[2][key] == results[3][key]
    assert results[6]["axis"] == "columns" and results[12]["axis"] == "rows"
    assert results[8]["placement"] == "left" and results[9]["placement"] == "right"
    assert results[8]["x"] + results[8]["width"] < results[7]["position"] < results[9]["x"]
    assert all(results[i]["execution_state"] == "not_dispatched" for i in (10, 11))
    def windows(*args):
        return json.loads(subprocess.check_output([binary,"--windows",*args,"--json"],timeout=5))
    background = "files,monitor,hardware"
    windows("desktop","open",background,"new")
    for placement in ("left-two-thirds","right-two-thirds"):
        placed = windows("tile","files",placement)
        assert placed["placement"] == placement and windows("geometry","files") == placed
        assert windows("desktop","list")["current"] == 1
    layout = windows("arrange","right-main","monitor,files")
    assert [w["placement"] for w in layout["windows"]] == pairs["right-main"]
    assert windows("desktop","list")["current"] == 1
    layout = windows("arrange","thirds",background)
    assert layout["desktop"] == 2 and windows("desktop","list")["current"] == 1
    for mode, expected in stacks.items():
        layout = windows("arrange",mode,background)
        assert [w["placement"] for w in layout["windows"]] == expected
        assert layout["desktop"] == 2 and windows("desktop","list")["current"] == 1
    # 監視器與硬體資訊視窗高於單列，整組不得部分移動。
    before = [windows("geometry",name) for name in background.split(",")]
    rejected = subprocess.run([binary,"--windows","arrange","rows",background,"--json"],capture_output=True,timeout=5)
    assert rejected.returncode != 0
    assert before == [windows("geometry",name) for name in background.split(",")]
    deferred = [messages[0],messages[1],{"id":30,"method":"tools/call","params":{"name":"agenticos.call",
        "arguments":{"name":names[-1],"arguments":{"layout":"left-stack","ids":background}}}}]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in deferred)
    reply = subprocess.check_output([binary,"--mcp","--defer-tools","--allow",names[-1]],input=wire,text=True,timeout=6)
    updated = json.loads(reply.splitlines()[-1])["result"]["structuredContent"]
    assert updated["desktop"] == 2 and windows("desktop","list")["current"] == 1
    for w in updated["windows"]:
        assert windows("geometry",w["id"]) == w
    Path("/tmp/window-pair-done").touch()
    assert ui.wait(timeout=3) == 0
    print("視窗調用、位置讀回、置中還原、三窗四窗前景與背景排列、直接與按需 MCP、雙向並排、分隔線和參數檢查通過")
finally:
    if ui.poll() is None:
        ui.kill()
        ui.wait()
