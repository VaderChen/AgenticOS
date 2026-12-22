"""在隔離測試桌面驗證相同路徑分頁的識別、移動、切換與失效。"""
import json
import os
import subprocess
import sys

cli = sys.argv[1]
assert os.getuid() != 0 and os.environ.get("AOS_FILES_ID_SMOKE") == "1"


def command(*args, fail=False):
    run = subprocess.run([cli, "--file-tabs", *args], capture_output=True, text=True, timeout=10)
    assert (run.returncode != 0) == fail, (args, run.stdout, run.stderr)
    if not fail:
        return json.loads(run.stdout) if "--json" in args else run.stdout


def mcp(name, deferred=False, fail=False, desktop=False, **args):
    cmd = [cli, "--mcp", "--desktop-agent"] if desktop else [cli, "--mcp", "--allow", name]
    call = dict(name=name, arguments=args)
    if deferred:
        cmd.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    rows = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in rows)
    out = subprocess.check_output(cmd, input=wire, text=True, timeout=12)
    response = json.loads(out.splitlines()[-1])["result"]
    assert response["isError"] == fail, response
    return response.get("structuredContent")


host = subprocess.Popen(["/host", os.environ["HOME"]], stdout=subprocess.PIPE, text=True)
try:
    assert host.stdout.readline().strip() == "ready"
    assert command("closed", "--json") == {"closed_tabs": []}
    for term, tool in [("列出檔案管理員最近關閉的分頁", "file_closed_tabs"),
                       ("recently closed file manager tabs", "file_closed_tabs"),
                       ("ファイルマネージャーで閉じたタブの一覧", "file_closed_tabs"),
                       ("파일 관리자에서 닫은 탭 목록", "file_closed_tabs"),
                       ("複製檔案管理員分頁", "file_duplicate_tab"),
                       ("釘選檔案管理員分頁", "file_pin_tab"),
                       ("unpin file manager tab", "file_pin_tab"),
                       ("只列出檔案總管已釘選的分頁", "file_manager_tabs"),
                       ("切換檔案管理員分頁", "file_focus_tab"),
                       ("關閉檔案管理員分頁", "file_close_tab"),
                       ("reopen file manager tab", "file_reopen_tab"),
                       ("reorder file manager tabs", "file_place_tab")]:
        out = subprocess.check_output([cli, "--find-tools", term, "--limit", "1", "--json"], text=True)
        assert json.loads(out)["matches"][0]["tool"]["name"] == tool, out
    original, = command("--json")["tabs"]
    first = original["tab_id"]
    command("focus", "recent", "--json", fail=True)
    assert command("focus", "next", "--json")["tab_id"] == first
    command("close-id", "last", "--json", fail=True)
    command("close-id", first, "--json", fail=True)
    assert command("--json")["tabs"] == [original]
    duplicate = mcp("file_duplicate_tab", deferred=True, tab_id=first)
    second = duplicate["tab_id"]
    assert second != first and duplicate["source_tab_id"] == first and duplicate["position"] == 2
    a, b = mcp("file_manager_tabs")["tabs"]
    assert a["directory"] == b["directory"] and b["active"] and not a["active"]
    assert a["pinned"] is False and b["pinned"] is False
    pin = mcp("file_pin_tab", tab_id=second, action="pin", deferred=True)
    assert pin["tab_id"]==second and pin["position"]==1 and pin["active"] and pin["pinned"]
    background = command("pin-id",first,"--json")
    assert background["position"]==2 and not background["active"] and background["pinned"]
    assert command("pin-id",second,"--json")==pin
    assert mcp("file_manager_tabs", desktop=True)["tabs"] == [dict(b,position=1,pinned=True),dict(a,position=2,pinned=True)]
    assert mcp("file_pin_tab", tab_id=second, action="unpin")["position"]==2
    assert command("--json")["tabs"] == [dict(a,pinned=True),b]
    mcp("file_close_tab", tab_id=first, fail=True)
    mcp("file_place_tab", tab_id=first, position="2", fail=True)
    mcp("file_pin_tab", tab_id=first, action="unpin", desktop=True, fail=True)
    command("close", "1", fail=True)
    command("move","2","1",fail=True)
    command("close-others","2",fail=True)
    assert command("--json")["tabs"] == [dict(a,pinned=True),b]
    assert command("unpin-id",first,"--json")["pinned"] is False
    assert command("--json")["tabs"] == [a,b]
    print("同路徑分頁釘選、重複指定、保留焦點、拒絕誤關、隔離桌面唯讀及按需 MCP 通過")
    assert mcp("file_place_tab", tab_id=first, position="2")["active"] is False
    assert command("focus", second, "--json")["position"] == 1
    assert mcp("file_focus_tab", deferred=True, tab_id=first)["position"] == 2
    b, a = command("--json")["tabs"]
    assert a["active"] and a["tab_id"] == first and b["tab_id"] == second
    command("move-id", first, "8", "--json", fail=True)
    command("focus", "123", "--json", fail=True)
    assert command("--json")["tabs"] == [b, a]
    command("close", "1")
    command("reopen")
    mcp("file_focus_tab", tab_id=second, fail=True)
    active = command("--json")["tabs"]
    assert len(active) == 2 and all(tab["tab_id"] != second for tab in active)
    assert command("move-id", first, "1", "--json")["position"] == 1
    assert command("duplicate-id", first, "--json")["position"] == 2
    a, b, c = command("--json")["tabs"]
    # 三頁的路徑相同，以 ID 驗證方向和選中狀態，移到邊界後不可繞回。
    anchor = a["tab_id"]
    for selector, index in [("last", 2), ("next", 0), ("previous", 2), ("first", 0), ("recent", 2)]:
        result = mcp("file_focus_tab", deferred=True, tab_id=selector)
        assert result["selector"] == selector and result["tab_count"] == 3
        assert result["tab_id"] == [a,b,c][index]["tab_id"] and result["active"], result
    assert command("focus", "next", "--json")["tab_id"] == anchor
    assert command("focus", "next", "--json")["tab_id"] == b["tab_id"]
    moved = mcp("file_place_tab", deferred=True, tab_id=anchor, position="last")
    assert (moved["previous_position"], moved["position"], moved["tab_count"]) == (1, 3, 3)
    assert command("focus", "recent", "--json")["tab_id"] == anchor
    assert mcp("file_focus_tab", tab_id="recent")["tab_id"] == b["tab_id"]
    assert not moved["active"] and moved["execution_state"] == "state_verified"
    for direction in ("right", "last", "unknown"):
        command("move-id", anchor, direction, "--json", fail=True)
    assert [t["tab_id"] for t in command("--json")["tabs"]] == [b["tab_id"], c["tab_id"], anchor]
    assert command("move-id", anchor, "left", "--json")["position"] == 2
    assert mcp("file_place_tab", tab_id=anchor, position="right")["position"] == 3
    assert mcp("file_place_tab", tab_id=anchor, position="first")["position"] == 1
    for direction in ("left", "first"):
        command("move-id", anchor, direction, "--json", fail=True)
    assert command("--json")["tabs"] == [a, b, c]
    closed = mcp("file_close_tab", deferred=True, tab_id=c["tab_id"])
    assert closed["closed_tab_id"] == c["tab_id"] and closed["tab_id"] == b["tab_id"]
    closed = command("close-id", b["tab_id"], "--json")
    assert closed["active"] and closed["tab_id"] == first
    assert command("--json")["recently_closed"] == 2
    mcp("file_close_tab", tab_id=b["tab_id"], fail=True)
    mcp("file_pin_tab", tab_id=b["tab_id"], action="pin", fail=True)
    mcp("file_close_tab", tab_id=first, fail=True)
    history = command("closed", "--json")
    assert history == mcp("file_closed_tabs", desktop=True)
    assert mcp("file_manager_tabs", desktop=True) == command("--json")
    mcp("file_reopen_tab", desktop=True, tab_id=b["tab_id"], fail=True)
    assert history == mcp("file_closed_tabs") == mcp("file_closed_tabs", deferred=True)
    assert [r["tab_id"] for r in history["closed_tabs"]] == [b["tab_id"], c["tab_id"]]
    assert all(r["directory"] == original["directory"] for r in history["closed_tabs"])
    assert c["tab_id"] in command("closed")
    restored = mcp("file_reopen_tab", tab_id=history["closed_tabs"][1]["tab_id"])
    assert restored["source_tab_id"] == c["tab_id"] and restored["position"] == 2
    assert restored["tab_id"] not in (b["tab_id"], c["tab_id"], first)
    mcp("file_reopen_tab", deferred=True, tab_id=c["tab_id"], fail=True)
    assert command("--json")["recently_closed"] == 1
    reopened = command("reopen-id", b["tab_id"], "--json")
    assert reopened["active"] and reopened["source_tab_id"] == b["tab_id"]
    assert command("--json")["recently_closed"] == 0
    assert first in command("close-id", first)
    assert mcp("file_reopen_tab", deferred=True, tab_id=first)["position"] == 3
    # 超出關閉紀錄上限後，舊 ID 不得誤開另一頁。
    closed_ids = []
    for _ in range(9):
        fresh = command("duplicate-id", reopened["tab_id"], "--json")["tab_id"]
        closed_ids.append(command("close-id", fresh, "--json")["closed_tab_id"])
    assert command("--json")["recently_closed"] == 8
    assert [r["tab_id"] for r in command("closed","--json")["closed_tabs"]] == closed_ids[:0:-1]
    command("reopen-id", closed_ids[0], "--json", fail=True)
    assert command("reopen-id", closed_ids[1], "--json")["source_tab_id"] == closed_ids[1]
    command("reopen")
    assert command("--json")["recently_closed"] == 6
    print("指定關閉、跨順序還原、保護最後一頁、過期 ID 與關閉紀錄容量通過")
    print("同路徑分頁、保留焦點、失效 ID、CLI 與直接及按需 MCP 通過")
finally:
    host.terminate()
    host.wait(timeout=5)
