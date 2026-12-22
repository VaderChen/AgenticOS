"""在隔離的 Linux 測試容器檢查實際桌面、CLI、自動化工具和 MCP。"""
import json
import os
import sys
import time
import subprocess
from contextlib import contextmanager
from pathlib import Path

binary = "/opt/agenticos/agenticos"
assert os.environ.get("AOS_ISOLATED_DESKTOP_TEST") == "1" and os.getuid() != 0
assert not Path.home().joinpath(".local/state/agenticos/theme").exists()


def call(*args, data="", fail=False):
    p = subprocess.run([binary, *args], capture_output=True, text=True, input=data, timeout=18)
    assert (p.returncode != 0) == fail, (args, p.returncode, p.stderr, p.stdout[:240])
    return p.stderr if fail else json.loads(p.stdout)


def mcp(name, args, fail=False):
    messages = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params={"name": name, "arguments": args}),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in messages)
    lines = subprocess.check_output([binary, "--mcp"], input=data, text=True, timeout=18)
    reply = json.loads(lines.splitlines()[-1])
    if fail:
        assert reply.get("error") or reply["result"].get("isError"), reply
        return reply.get("result", {}).get("structuredContent")
    assert "structuredContent" in reply.get("result", {}), reply
    return reply["result"]["structuredContent"]


@contextmanager
def server(mode):
    p = subprocess.Popen(["/host", mode], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        assert p.stdout.readline().strip() == "ready"
        yield p
    finally:
        p.terminate()
        p.wait(timeout=5)


def widget(snapshot, name):
    return next(row for row in snapshot["widgets"] if row["id"] == name)


def check_focus():
    subprocess.run(["/host", "focus-expiry"], timeout=10, check=True)
    status = "desktop_focus_timer"
    control = "desktop_control_focus_timer"
    with server("serve"):
        for query, name in [("查詢番茄鐘", status), ("開始番茄鐘", control),
                            ("設定番茄鐘時長", control), ("番茄鐘循環", control), ("番茄鐘目前輪次", status),
                            ("跳過休息", control), ("pause focus timer", control), ("pomodoro status", status)]:
            first = call("--find-tools", query, "--limit", "1", "--json")["matches"][0]
            assert first["tool"]["name"] == name, first
        idle = dict(state="idle", duration_ms=1500000, remaining_ms=1500000)
        assert mcp(status, {}) == idle
        mcp(control, {"action": "resume"}, fail=True)
        call("--focus-timer", "start\treset", "--json", fail=True)
        assert mcp(control, {"action": "start"})["state"] == "running"
        time.sleep(0.12)
        paused = call("--focus-timer", "pause", "--json")
        assert paused["state"] == "paused" and 0 < paused["remaining_ms"] < 1500000
        mcp(control, {"action": "start"}, fail=True)
        assert mcp(status, {}) == paused
        assert mcp(control, {"action": "resume"})["remaining_ms"] == paused["remaining_ms"]
        assert call("--focus-timer", "--json")["state"] == "running"
        assert mcp(control, {"action": "reset"}) == idle
        assert call("--focus-timer", "status", "--json") == idle
        for minutes in (5, 15, 45, 60, 25):
            expected = dict(state="idle", duration_ms=minutes*60000, remaining_ms=minutes*60000)
            assert mcp(control, {"action": f"set-{minutes}"}) == expected
            assert call("--focus-timer", "--json") == expected
        call("--focus-timer", "set-30", "--json", fail=True)
        selected = call("--focus-timer", "set-45", "--json")
        assert selected["duration_ms"] == 2700000
        assert mcp(control, {"action": "start"})["duration_ms"] == 2700000
        mcp(control, {"action": "set-15"}, fail=True)
        paused = call("--focus-timer", "pause", "--json")
        mcp(control, {"action": "set-5"}, fail=True)
        assert mcp(status, {}) == paused
        assert mcp(control, {"action": "reset"}) == selected
        cycle = dict(selected, mode="cycle", phase="focus", round=1, rounds=4, focus_ms=2700000)
        assert mcp(control, {"action": "cycle"}) == cycle
        assert call("--focus-timer", "status", "--json") == cycle
        assert call("--focus-timer", "single", "--json") == selected
        mcp(control, {"action": "skip-break"}, fail=True)
        call("--focus-timer", "cycle", "start", "--json", fail=True)
    with server("locked"):
        call("--focus-timer", "start", "--json", fail=True)
        mcp(status, {}, fail=True)
        mcp(control, {"action": "set-5"}, fail=True)
        mcp(control, {"action": "cycle"}, fail=True)
        mcp(control, {"action": "skip-break"}, fail=True)
        mcp(control, {"action": "start"}, fail=True)
    print("番茄鐘探索、狀態轉換、毫秒保留與鎖定檢查通過", flush=True)


def check_cycle():
    # 另行編譯 desktop-design.c 時使用 -Dhal=controls_test_clock，再傳入 --cycle-clock。
    def cli(action):
        return call("--focus-timer", action, "--json")

    def control(action):
        return mcp("desktop_control_focus_timer", {"action": action})

    def check(round_number, phase, remaining, state="running"):
        duration = 900000 if phase in ("long_break", "complete") else 300000
        expected = dict(mode="cycle", phase=phase, round=round_number, rounds=4,
                        focus_ms=300000, state=state, duration_ms=duration, remaining_ms=remaining)
        assert cli("status") == expected, (cli("status"), expected)
        assert mcp("desktop_focus_timer", {}) == expected
        return expected

    with server("serve-clock") as p:
        def tick(ms):
            print(ms, file=p.stdin, flush=True)
            assert p.stdout.readline().strip() == "tick"

        cli("cycle")
        assert control("set-5") == check(1, "focus", 300000, "idle")
        assert control("start") == check(1, "focus", 300000)
        tick(299999)
        check(1, "focus", 1)
        tick(1)
        check(1, "short_break", 300000)
        text = subprocess.check_output([binary, "--focus-timer"], text=True, timeout=18)
        assert "短休息" in text and "05:00" in text
        tick(321)
        assert cli("pause") == check(1, "short_break", 299679, "paused")
        tick(800000)
        check(1, "short_break", 299679, "paused")
        for action in ("single", "set-25", "cycle", "start"):
            mcp("desktop_control_focus_timer", {"action": action}, fail=True)
        assert control("resume") == check(1, "short_break", 299679)
        tick(299679 + 91)
        check(2, "focus", 299909)
        tick(299909 + 600000)
        check(3, "short_break", 300000)
        tick(300000 + 300000 + 27)
        check(4, "long_break", 899973)
        tick(899973)
        check(4, "complete", 0, "finished")
        tick(500000)
        check(4, "complete", 0, "finished")
        assert cli("start") == check(1, "focus", 300000)
        tick(300000)
        assert control("skip-break") == check(2, "focus", 300000)
        mcp("desktop_control_focus_timer", {"action": "skip-break"}, fail=True)
        tick(300000)
        control("pause")
        assert cli("skip-break") == check(3, "focus", 300000, "paused")
        control("resume")
        tick(900000)
        assert cli("pause") == check(4, "long_break", 900000, "paused")
        assert control("skip-break") == check(4, "complete", 0, "finished")
        assert cli("reset") == check(1, "focus", 300000, "idle")
        cli("start")
        tick(3600000)
        check(4, "complete", 0, "finished")
        # 專注時長不同於休息時長，能抓出誤用上一段分母、錯誤沿用休息時長等問題。
        assert control("set-45")["focus_ms"] == 2700000
        cli("start")
        tick(2700011)
        pause = control("pause")
        assert pause == dict(state="paused", mode="cycle", phase="short_break", round=1,
                             rounds=4, focus_ms=2700000, duration_ms=300000, remaining_ms=299989)
        assert cli("skip-break") == dict(pause, phase="focus", round=2, duration_ms=2700000, remaining_ms=2700000)
        cli("resume")
        tick(2700000*3 + 300000*2)
        assert control("pause") == dict(pause, phase="long_break", round=4, duration_ms=900000, remaining_ms=900000)
        assert control("reset") == dict(pause, state="idle", phase="focus", duration_ms=2700000, remaining_ms=2700000)
        assert control("single") == dict(state="idle", duration_ms=2700000, remaining_ms=2700000)
    print("四輪循環、跨階段時間、毫秒暫停、略過休息、完成與重開的 CLI 和 MCP 一致", flush=True)


check_focus()
widget_test = "focus-widget"
if "--cycle-clock" in sys.argv:
    check_cycle()
    widget_test = "focus-clock-widget"
if "--focus-only" in sys.argv:
    subprocess.run(["/host", widget_test], timeout=10, check=True)
    sys.exit(0)


with server("serve"):
    layout = call("--widgets", "--json")
    assert layout == mcp("desktop_widgets", {})
    assert layout["cell_px"] == 64 and len(layout["widgets"]) >= 22
    assert not widget(layout, "weather")["enabled"]
    for q, name in [("桌面小工具", "desktop_widgets"), ("顯示螢幕鍵盤", "desktop_set_onscreen_keyboard"),
                    ("移動桌面小工具", "desktop_place_widget")]:
        match = call("--find-tools", q, "--limit", "1", "--json")["matches"][0]
        assert match["tool"]["name"] == name, match
    updated = mcp("desktop_set_widget", {"id": "weather", "action": "show"})
    weather = widget(updated, "weather")
    assert weather["enabled"] and not weather["pending"] and weather["slot"]["width"] == 192
    assert weather["slot"]["height"] == 128
    assert call("--widgets", "show", "weather", "--json") == updated
    assert call("--theme", "status", "--json")["widgets"]["weather"]
    call("--widgets", "show", "weather\thide", "--json", fail=True)
    mcp("desktop_set_widget", {"action": "hide", "id": "bad"}, fail=True)
    grid = updated["grid"]
    assert grid["cols"] >= 4 and grid["rows"] >= 2
    others = [item["placement"] for item in updated["widgets"] if item["id"] != "weather" and item["slot"]]
    def free(x, y):
        return all(x+4 <= r["col"] or y+2 <= r["row"] or x >= r["col"]+r["cols"]
                   or y >= r["row"]+r["rows"] for r in others)
    x, y = next((x,y) for y in range(grid["rows"]-1) for x in range(grid["cols"]-3)
                if free(x,y) and x != weather["placement"]["col"])
    target = dict(id="weather", col=str(x), row=str(y), cols="4", rows="2")
    placed = mcp("desktop_place_widget", target)
    weather = widget(placed,"weather")
    assert weather["slot"] == dict(x=grid["x"]+64*x, y=grid["y"]+64*y, width=256, height=128)
    assert weather["placement"] == dict(col=x,row=y,cols=4,rows=2)
    assert [item for item in updated["widgets"] if item["id"]!="weather"] == [
        item for item in placed["widgets"] if item["id"]!="weather"]
    assert placed == call("--widgets", "place", "weather", str(x), str(y), "4", "2", "--json")
    for change in [dict(cols="1"),dict(row=str(grid["rows"])),dict(col="-1"),dict(cols="65537"),dict(rows="0")]:
        mcp("desktop_place_widget", target | change, fail=True)
    assert placed == mcp("desktop_widgets", {})
    if not others:
        added = call("--widgets","show","clock","--json")
        others = [widget(added,"clock")["placement"]]
    r = others[0]
    collide = dict(col=str(min(r["col"],grid["cols"]-2)),row=str(r["row"]),cols="2",rows="1")
    before = call("--widgets","--json")
    conflict = mcp("desktop_place_widget", target | collide, fail=True)
    assert conflict["error"] == "widget_slot_conflict", conflict
    assert before == call("--widgets","--json")
    # 暫時以目錄佔用設定檔路徑，讓原子更名失敗。記憶體與磁碟都應維持原樣。
    positions = Path.home()/".agenticos-widget-positions"
    backup = positions.with_suffix(".test")
    positions.rename(backup)
    positions.mkdir()
    try:
        failed = mcp("desktop_place_widget", target | dict(cols="3"), fail=True)
        assert failed["error"] == "widget_save_failed", failed
        assert before == call("--widgets", "--json")
    finally:
        positions.rmdir()
        backup.rename(positions)
    print("儲存失敗後復原格位通過", flush=True)
    print("移動、縮放、格位與像素對照、重疊及越界拒絕通過", flush=True)
    assert not call("--on-screen-keyboard", "--json")["shown"]
    shown = mcp("desktop_set_onscreen_keyboard", {"action": "show"})
    assert shown["shown"] and shown["frame"]["height"] == 310
    assert shown == call("--on-screen-keyboard", "show", "--json")
    assert shown == mcp("desktop_onscreen_keyboard", {})
    assert not call("--on-screen-keyboard", "hide", "--json")["shown"]
    assert call("--local-tool", "desktop_onscreen_keyboard", "{}")["frame"] is None
    print("一般桌面、格位、重複操作、工具檢索與鍵盤通過", flush=True)

with server("locked"):
    call("--widgets", "--json", fail=True)
    call("--on-screen-keyboard", "show", "--json", fail=True)
    denied = mcp("desktop_set_widget", {"action": "hide", "id": "weather"}, fail=True)
    assert denied["error"] == "desktop_control_rejected", denied
    mcp("desktop_place_widget", target, fail=True)
    mcp("desktop_onscreen_keyboard", {}, fail=True)
    assert call("--theme", "status", "--json")["widgets"]["weather"]
    print("鎖定狀態拒絕查詢及變更通過", flush=True)

with server("serve"):
    import time
    for _ in range(30):
        current = call("--widgets", "list", "--json")
        if widget(current, "weather")["enabled"]:
            break
        time.sleep(.1)
    assert widget(current, "weather")["slot"] == weather["slot"]
    hidden = widget(mcp("desktop_set_widget", {"action": "hide", "id": "weather"}), "weather")
    mcp("desktop_place_widget", target, fail=True)
    assert not hidden["enabled"] and not hidden["pending"] and hidden["slot"] is None
    assert not call("--theme", "status", "--json")["widgets"]["weather"]
    print("重啟還原與隱藏通過", flush=True)

with server("small"):
    no_room = mcp("desktop_set_widget", {"action": "show", "id": "calendar"}, fail=True)
    assert no_room["error"] == "widget_no_room", no_room
    assert "空間" in call("--widgets", "show", "calendar", "--json", fail=True)
    assert not call("--theme", "status", "--json")["widgets"]["calendar"]
    print("小螢幕空間不足時維持設定通過", flush=True)

subprocess.run(["/host", widget_test], timeout=10, check=True)
