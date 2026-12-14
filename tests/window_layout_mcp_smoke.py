"""在獨立的 Linux 容器以原生桌面事件迴圈驗證 Agent 視窗排列。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import time

binary, desktop, fonts = sys.argv[1:]
names = ["desktop_window_geometry", "desktop_place_window", "desktop_pair_windows", "desktop_split_windows"]
for term, name in zip(["視窗座標", "視窗置中", "視窗並排", "調整分隔線"], names):
    result = subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"])
    assert json.loads(result)["matches"][0]["tool"]["name"] == name, (term, result[:300])

ui = subprocess.Popen([desktop, fonts], env=dict(os.environ, AOS_WINDOW_PAIR_IPC="1"))
try:
    for attempt in range(150):
        if Path("/tmp/window-pair-ready").exists():
            break
        assert ui.poll() is None
        time.sleep(.02)
    else:
        raise TimeoutError("桌面未就緒")
    messages = [{"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                {"method": "notifications/initialized"}]

    def call(i, tool, **args):
        messages.append({"id": i, "method": "tools/call", "params": {"name": names[tool], "arguments": args}})

    call(2, 0, id="terminal")
    call(3, 1, id="terminal", placement="center")
    call(4, 0, id="terminal")
    call(5, 1, id="terminal", placement="floating")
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
        assert result["isError"] == (n in (10, 11)), row
        results[n] = result["structuredContent"]
    assert results[2] == results[5] and results[3] == results[4]
    assert results[3]["placement"] == "center"
    for key in ("width", "height"):
        assert results[2][key] == results[3][key]
    assert results[6]["axis"] == "columns" and results[12]["axis"] == "rows"
    assert results[8]["placement"] == "left" and results[9]["placement"] == "right"
    assert results[8]["x"] + results[8]["width"] < results[7]["position"] < results[9]["x"]
    assert all(results[i]["execution_state"] == "not_dispatched" for i in (10, 11))
    Path("/tmp/window-pair-done").touch()
    assert ui.wait(timeout=3) == 0
    print("視窗調用、位置讀回、置中還原、雙向並排、分隔線和參數檢查通過")
finally:
    if ui.poll() is None:
        ui.kill()
        ui.wait()
