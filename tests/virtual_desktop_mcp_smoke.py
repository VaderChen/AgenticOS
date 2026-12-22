"""在獨立的 Linux 容器以原生桌面事件迴圈驗證 Agent 背景移窗。"""
import json
import os
import socket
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
    def same_after_changes(actual, original):
        # 相同排列再次出現，改名前的版本仍不得重用。
        assert actual["revision"] != original["revision"]
        assert {**actual, "revision":original["revision"]} == original
    same_after_changes(results[19], results[2])
    assert results[20]["current"] == 1 and results[20]["desktops"][1] == {"number": 2, "windows": []}
    assert results[21]["current"] == 2 and results[21]["desktops"] == results[20]["desktops"]
    assert results[22]["current"] == 2 and len(results[22]["desktops"]) == 3
    assert results[23]["current"] == 1 and results[23]["desktops"] == results[20]["desktops"]
    # 連續兩次移除第一桌面後，只剩第三桌面，編號和視窗清單相同但身分已不同。
    assert results[24] == results[26]
    assert results[24]["order"] == results[22]["order"].split(",")[2] != results[2]["order"]
    same_after_changes({**results[24], "order":results[2]["order"]}, results[2])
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
    name = "desktop_reorder_workspace"
    for query in ("調整虛擬桌面順序","reorder desktops","デスクトップの順番を変更","데스크톱 순서 변경"):
        tool = json.loads(subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"]))["matches"][0]["tool"]
        assert tool["name"] == name, query
        for field in ("source","target"):
            assert tool["parameters"]["properties"][field]["enum"] == list("12345678")

    def invoke(tool, arguments, deferred=False, error=None):
        params = dict(name=tool, arguments=arguments)
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        batch = messages[:2]+[dict(id=2,method="tools/call",params=params)]
        data = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in batch)
        flags = ["--defer-tools"] if deferred else []
        replies = subprocess.check_output([binary,"--mcp","--allow",tool,*flags],input=data,text=True,timeout=5)
        result = json.loads(replies.splitlines()[-1])["result"]
        assert result["isError"] == (error is not None), result
        if error:
            assert error in str(result) and "not_dispatched" in str(result), result
            return
        return result["structuredContent"]

    def reorder(source, target, order, deferred=False, error=None):
        return invoke(name, dict(source=str(source), target=str(target), order=order), deferred, error)

    windows("desktop","move","terminal","new")
    windows("desktop","new-background")
    initial = windows("desktop","new-background")
    order = initial["order"].split(",")
    assert len(order) == len(set(order)) == 4
    active = windows("list","--details")
    shifted = reorder(1,4,initial["order"])
    assert shifted == windows("desktop","list")
    assert shifted["current"] == 4 and shifted["order"].split(",") == order[1:]+order[:1]
    assert shifted["desktops"][0]["windows"] == [{"id":"terminal","minimized":False}]
    assert all(i+1 == d["number"] for i,d in enumerate(shifted["desktops"]))
    assert windows("list","--details") == [{**row,"desktop":4 if row["desktop"]==1 else 1} for row in active]
    reorder(1,4,initial["order"],True,"desktop_order_changed")
    reorder(1,4,"wrong",False,"invalid_workspace_order")
    reorder(1,4,",".join([order[0]]*4),True,"invalid_workspace_order")
    assert windows("desktop","list") == shifted
    empty = reorder(3,2,shifted["order"],True)
    assert empty["order"].split(",") == [order[1],order[3],order[2],order[0]]
    assert empty["desktops"] == shifted["desktops"] and empty["current"] == 4
    same_after_changes(windows("desktop","reorder","2","3","--order",empty["order"]), shifted)
    restored = windows("desktop","reorder","4","1")
    same_after_changes(restored, initial)
    assert windows("desktop","reorder","1","1") == restored
    windows("desktop","close","4")
    replacement = windows("desktop","new-background")
    assert replacement["order"] != initial["order"] and replacement["desktops"] == initial["desktops"]
    stale = subprocess.run([binary,"--windows","desktop","reorder","1","4","--order",initial["order"],"--json"],
                           capture_output=True,timeout=5)
    assert stale.returncode and json.loads(stale.stdout)["error"] == "desktop_order_changed"
    lock=Path("/tmp/desktops-lock")
    lock.touch()
    try:
        assert subprocess.run([binary,"--windows","desktop","reorder","1","4","--order",replacement["order"]],
                              capture_output=True,timeout=5).returncode
    finally:
        lock.unlink()
    assert windows("desktop","list") == replacement
    rename = "desktop_rename_workspace"
    for query in ("更改桌面名稱","rename workspace","仮想デスクトップの名前を変更","가상 데스크톱 이름 변경"):
        tool = json.loads(subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"]))["matches"][0]["tool"]
        assert tool["name"] == rename, query
        assert tool["parameters"]["properties"]["target"]["enum"] == list("12345678")

    def label(n, value, state, **params):
        return invoke(rename, dict(target=str(n), name=value, revision=state["revision"]), **params)
    named = label(2, "專案 A", replacement)
    assert named["order"] == replacement["order"] and named["revision"] != replacement["revision"]
    assert named["desktops"][1] == {**replacement["desktops"][1], "name":"專案 A"}
    assert named == windows("desktop","list") and named == invoke("desktop_workspaces",{})
    assert "桌面 2 · 專案 A" in subprocess.check_output([binary,"--windows","desktop","list"],text=True)
    assert label(2, "專案 A", named, deferred=True) == named
    label(2, "過期", replacement, error="desktop_list_changed")
    label(1, "沒有版本", {"revision":"!"}, deferred=True,error="invalid_workspace_revision")
    label(8, "不存在", named, error="desktop_list_changed")
    for invalid in ("x"*97,"字"*33,"a\nb","a\tb"," 空白","空格　","\u202e123","x\u0085y"):
        label(1, invalid, named, error="invalid_workspace_name")
        result = subprocess.run([binary,"--windows","desktop","rename","1",invalid],capture_output=True,timeout=3)
        assert result.returncode, invalid
    assert windows("desktop","list") == named
    moved = reorder(2,4,named["order"],True)
    assert moved["desktops"][3]["name"] == "專案 A" and moved["current"] == 1
    label(2,"錯誤目標",named,deferred=True,error="desktop_list_changed")
    long = windows("desktop","rename","3","曜"*32,"--revision",moved["revision"])
    assert long["desktops"][2]["name"] == "曜"*32
    cleared = label(4, "", long, deferred=True)
    assert "name" not in cleared["desktops"][3] and "name" not in cleared["desktops"][0]
    assert cleared["order"] == long["order"] and cleared == windows("desktop","list")
    assert windows("desktop","rename","4","") == cleared
    held = windows("desktop","rename","1","會議")
    assert held["desktops"][0]["name"] == "會議" and held["current"] == 1
    closed = windows("desktop","close","3")
    assert closed["desktops"][0]["name"] == "會議"
    latest = windows("desktop","new-background")
    assert all("name" not in d for d in latest["desktops"][1:])
    label(3,"不可覆寫",held,error="desktop_list_changed")
    assert windows("desktop","list") == latest
    print("虛擬桌面名稱四語查詢、CLI、本機及按需 MCP、96 位元組邊界、重排、清除和過期拒絕通過。")
    for i in (4,3,2):
        windows("desktop","close",str(i))
    print("虛擬桌面重排、空桌面區分、舊編號拒絕、鎖定、CLI、普通與按需 MCP 及四語搜尋通過。")
    Path("/tmp/desktops-done").touch()
    assert ui.wait(timeout=3) == 0
    print("MCP 已驗證跨桌面整組搬移、背景群組開啟、衝突時整組不執行、重複要求、背景建立、移窗、切換、關閉、編號重排及八個桌面上限。")
finally:
    if ui.poll() is None:
        ui.kill()
        ui.wait()

# 先關閉上述測試桌面，再以相同通道回覆舊版或中途截斷的資料。
def protocol(args, exchanges, success):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(f"\0agenticos-open-v1-{os.geteuid()}")
        listener.settimeout(3)
        listener.listen(1)
        with subprocess.Popen([binary, "--windows", "desktop", *args, "--json"],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as client:
            for request, reply in exchanges:
                conn, _ = listener.accept()
                with conn:
                    conn.settimeout(3)
                    received = b""
                    while chunk := conn.recv(4096):
                        received += chunk
                    assert received == ("Wdesktop\t"+request).encode(), received
                    conn.sendall(b"\0"+reply.encode())
            out, err = client.communicate(timeout=2)
            assert (client.returncode == 0) == success, (out, err)
            return json.loads(out) if out else None

reject = "E\tdesktop-command\n"
old = "0000000000000001"
revision = old+"00000002"
plain = {"current":1,"desktops":[{"number":1,"windows":[]}]}
for version in ("d1","d2"):
    exchanges = [("v3\tlist",reject)]
    if version == "d1":
        exchanges.extend([("v2\tlist", reject),("list","d1\t1\t1\n")])
    else:
        exchanges.append(("v2\tlist",f"d2\t1\t1\t{old}\n"))
    assert protocol(["list"],exchanges,True)==(plain if version=="d1" else {**plain,"order":old})
rename_args = ["rename","1","開發","--revision",revision]
request = f"v3\trename\t1\t{revision}\t開發"
unsupported = protocol(rename_args, [(request,reject)], False)
assert unsupported["error"]=="desktop_rename_unsupported" and not unsupported["dispatched"]
for bad in ("",f"d3\t1\t1\t{old}",f"d3\t1\t1\t{old}\t{revision}\n",
            f"d3\t1\t1\t{old}\t{revision}\t其他名稱\n",f"d3\t1\t1\t{old}\t{revision}\t開發\t額外\n"):
    assert protocol(rename_args,[(request,bad)],False) is None
assert protocol(["new-background"],[("v3\tnew-background","d3\t1\t")],False) is None
print("新 CLI 讀取 d1、d2，拒絕舊版改名、錯誤名稱和不完整回覆，未重送修改。")
