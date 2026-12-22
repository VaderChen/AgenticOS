"""在隔離的測試桌面驗證記錄摘要、篩選與鎖定限制。"""
import json
import os
import select
import socket
import subprocess
import sys
import tempfile

cli, desktop = sys.argv[1:]
formats = {"line": "\n", "paragraph": "\n\n", "tab": "\t", "space": " ", "comma": ", ", "none": ""}


def invoke(*args, ok=True):
    result = subprocess.run([cli, "--clipboard-history", *args], capture_output=True, timeout=10)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    assert "筆記".encode() not in result.stdout + result.stderr
    return result.stdout


def open_view(view, deferred=False, ok=True, separator=None):
    name = "desktop_open_clipboard_history" if separator is None else "desktop_prepare_clipboard_merge"
    params = {"name": name, "arguments": {"view": view}}
    expected = {"opened": True, "requested_view": view}
    if separator is not None:
        params["arguments"]["separator"] = separator
        expected.update(requested_separator=separator, copied=False)
    result = call(name, params["arguments"], deferred=deferred, ok=ok)
    if ok:
        assert result == expected, result


def call(name, arguments, deferred=False, ok=True, allowed=None):
    params = {"name": name, "arguments": arguments}
    if deferred:
        params = {"name": "agenticos.call", "arguments": params}
    messages = [
        {"method": "initialize", "id": 1, "params": {"protocolVersion": "2025-11-25"}},
        {"method": "notifications/initialized"},
        {"method": "tools/call", "id": 2, "params": params},
    ]
    data = "".join(json.dumps(dict(msg, jsonrpc="2.0")) + "\n" for msg in messages)
    output = subprocess.run([cli, "--mcp", "--allow", allowed or name] + (["--defer-tools"] if deferred else []),
                            input=data, text=True, capture_output=True, timeout=10, check=True)
    assert "筆記" not in output.stdout + output.stderr
    reply = json.loads(output.stdout.splitlines()[-1])
    if not ok:
        assert "error" in reply or reply["result"].get("isError"), reply
        return
    assert "error" not in reply and not reply["result"].get("isError"),reply
    return reply["result"]["structuredContent"]


def join(separator, parts, ok=True):
    raw = parts if isinstance(parts, bytes) else json.dumps(parts, ensure_ascii=False).encode()
    result = subprocess.run([cli, "--clipboard-text", "join", separator], input=raw, capture_output=True, timeout=10)
    assert (result.returncode == 0) == ok and not result.stdout, (separator, result.stderr)
    assert "筆記".encode() not in result.stderr


def read_text():
    return subprocess.check_output([cli, "--clipboard-text", "get"], timeout=10).decode()


pause_tool = "desktop_pause_clipboard_history"
resume_tool = "desktop_resume_clipboard_history"
status_tool = "desktop_clipboard_history_status"


def verify(data, enabled, count, pinned, pause=None):
    seconds = data.get("remaining_seconds")
    if pause and pause != "manual":
        limit = int(pause[:-1]) * 60
        assert limit - 15 <= seconds <= limit
    else:
        assert seconds is None
    assert data == {
        "enabled": enabled, "count": count, "pinned": pinned, "limit": 20,
        "recording": enabled and pause is None, "paused": pause is not None,
        "pause": pause, "remaining_seconds": seconds,
    }, data


def check(enabled, count, pinned, pause=None):
    verify(json.loads(invoke("status", "--json")), enabled, count, pinned, pause)
    with socket.socket(socket.AF_UNIX) as peer:
        peer.settimeout(5)
        peer.connect(f"\0agenticos-open-v1-{os.getuid()}")
        peer.sendall(b"cstatus")
        peer.shutdown(socket.SHUT_WR)
        with peer.makefile("rb") as reply:
            assert reply.read() == bytes([0, 1, enabled, count, pinned, 20])


def exchange_fixture(args, pairs, ok):
    """舊桌面只回覆 v1。變更要求的回覆遺失時，不可再送一次。"""
    with socket.socket(socket.AF_UNIX) as server:
        server.bind(f"\0agenticos-open-v1-{os.getuid()}")
        server.listen()
        server.settimeout(5)
        with subprocess.Popen([cli,"--clipboard-history",*args],stdout=subprocess.PIPE,stderr=subprocess.PIPE) as proc:
            try:
                for request,reply in pairs:
                    with server.accept()[0] as peer:
                        peer.settimeout(5)
                        with peer.makefile("rb") as reader:
                            assert reader.read() == request
                        if reply:
                            peer.sendall(reply)
                output,_=proc.communicate(timeout=5)
                assert (proc.returncode==0)==ok
                assert not select.select([server],[],[],0)[0]
                return output
            finally:
                if proc.poll() is None:
                    proc.kill()


with tempfile.TemporaryDirectory() as tmp:
    os.environ["HOME"] = tmp
    for query in ["剪貼簿記錄狀態", "clipboard history status", "クリップボード履歴の件数", "클립보드 기록 상태"]:
        data = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
        tool = json.loads(data)["matches"][0]["tool"]
        assert tool["name"] == "desktop_clipboard_history_status", (query, tool)
        assert not tool["parameters"]["required"]
    for query in ["開啟剪貼簿記錄", "show pinned clipboard items", "查看未釘選剪貼簿記錄", "クリップボード履歴を開く", "클립보드 기록 열기"]:
        data = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
        tool = json.loads(data)["matches"][0]["tool"]
        assert tool["name"] == "desktop_open_clipboard_history", (query, tool)
        assert sorted(tool["parameters"]["properties"]["view"]["enum"]) == ["all", "pinned", "unpinned"]
    for query in ["合併剪貼簿記錄", "join clipboard history", "クリップボード履歴を結合", "클립보드 기록 합치기"]:
        data = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
        tool = json.loads(data)["matches"][0]["tool"]
        assert tool["name"] == "desktop_prepare_clipboard_merge", (query, tool)
        assert set(tool["parameters"]["properties"]["separator"]["enum"]) == set(formats)
        assert set(tool["parameters"]["required"]) == {"view", "separator"}
    for name, queries in [
        (pause_tool, ["暫停剪貼簿記錄", "pause clipboard history", "クリップボード履歴を一時停止", "클립보드 기록 일시 중지"]),
        (resume_tool, ["恢復剪貼簿記錄", "resume clipboard history", "クリップボード履歴を再開", "클립보드 기록 재개"]),
    ]:
        for query in queries:
            result = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
            tool = json.loads(result)["matches"][0]["tool"]
            assert tool["name"] == name, (query, tool)
            if name == pause_tool:
                assert tool["parameters"]["required"] == ["duration"]
                assert set(tool["parameters"]["properties"]["duration"]["enum"]) == {"manual", "5m", "15m", "60m"}
            else:
                assert not tool["parameters"]["required"]
    for name in (status_tool,pause_tool,resume_tool,"desktop_open_clipboard_history","desktop_prepare_clipboard_merge"):
        flags=json.loads(subprocess.check_output([cli,"--local-tool","--describe",name]))["annotations"]
        assert flags==dict(readOnlyHint=name==status_tool,destructiveHint=False,openWorldHint=False,
                           idempotentHint=name in (status_tool,resume_tool)), (name,flags)
    old_status=exchange_fixture(["status","--json"],[(b"cstatus2",b"\4"),(b"cstatus",bytes([0,1,1,4,1,20]))],True)
    verify(json.loads(old_status), True, 4, 1)
    exchange_fixture(["status","--json"],[(b"cstatus2",bytes([0,2,1,4,1,20,1,0,0,0]))],False)
    exchange_fixture(["pause","15m"],[(b"cpause:15m",b"")],False)
    exchange_fixture(["resume"],[(b"cresume",bytes([0,2,1,4,1,20,2,0,59]))],False)
    for mode in ("locked", "off", "serve"):
        with subprocess.Popen([desktop, mode], stdout=subprocess.PIPE) as process:
            try:
                assert process.stdout.readline().strip() == b"ready"
                if mode != "serve":
                    invoke("pause", "15m", ok=False)
                    invoke("resume", ok=False)
                    call(pause_tool, {"duration": "manual"}, ok=False)
                    call(resume_tool, {}, deferred=True, ok=False)
                if mode == "locked":
                    call(status_tool, {}, ok=False)
                    join("tab", ["筆記", "測試"], ok=False)
                    open_view("all", separator="comma", ok=False)
                    open_view("pinned", ok=False)
                    open_view("unpinned", ok=False)
                    for action in ["status", "all", "pinned", "unpinned", "clear", "clear-unpinned"]:
                        invoke(action, ok=False)
                    continue
                if mode == "off":
                    check(False, 0, 0)
                    open_view("pinned")
                    open_view("unpinned")
                    invoke("pinned")
                    open_view("pinned", separator="comma")
                    for fmt, glue in formats.items():
                        join(fmt, ["筆記\r\n甲", "乙\r", "\n丙"])
                        assert read_text() == glue.join(["筆記\n甲", "乙\n", "\n丙"])
                    join("none", ["測" * 5461, "a"])
                    for bad in ([], [""], [12], ["字"] * 21, ["a\0"], ["\x1b"], b"(", b" " * 65537):
                        join("none", bad, ok=False)
                    join("line", ["測" * 5461, "a"], ok=False)
                    join("bad", ["筆記"], ok=False)
                    assert read_text() == "測" * 5461 + "a"
                    check(False, 0, 0)
                    continue
                check(True, 3, 2)
                for view in ["clear", "clear-unpinned", "status", ""]:
                    open_view(view, ok=False)
                for view, deferred in [("pinned", False), ("unpinned", True), ("all", True), ("unpinned", False)]:
                    open_view(view, deferred=deferred)
                    assert select.select([process.stdout], [], [], 3)[0], view
                    assert process.stdout.readline().strip() == view.encode()
                check(True, 3, 2)
                assert "剪貼簿記錄已啟用 · 3 / 20".encode() in invoke("status")
                open_view("clear", separator="tab", ok=False)
                open_view("all", separator="bad", ok=False)
                invoke("all\ttab", ok=False)
                invoke("clear", "--separator", "line", ok=False)
                invoke("status", "--separator", "line", ok=False)
                for args, expected in [
                    (lambda: open_view("all", separator="tab"), b"all tab"),
                    (lambda: open_view("pinned", separator="space", deferred=True), b"pinned space"),
                    (lambda: invoke("--separator", "comma"), b"all comma"),
                    (lambda: invoke("unpinned", "--separator", "none"), b"unpinned none"),
                ]:
                    args()
                    assert select.select([process.stdout], [], [], 3)[0], expected
                    assert process.stdout.readline().strip() == expected
                assert read_text() == "筆記 C"
                check(True, 3, 2)
                invoke("pinned")
                invoke("all")
                invoke("unpinned")
                invoke("clear", "--json", ok=False)
                check(True, 3, 2)
                for args in [("pause",""), ("pause","1m"), ("pause","5m","5m"), ("resume","manual"),
                             ("pause","15m\\tline"), ("status","--json","--json")]:
                    invoke(*args,ok=False)
                call(pause_tool, {"duration":"resume"}, ok=False)
                check(True, 3, 2)
                verify(json.loads(invoke("pause","--json")), True, 3, 2, "manual")
                join("space",["筆記","暫停期間"])
                assert read_text()=="筆記 暫停期間"
                check(True, 3, 2, "manual")
                for deferred in (False, True):
                    call(resume_tool, {}, deferred=deferred, ok=False, allowed=pause_tool)
                verify(call(status_tool,{}), True, 3, 2, "manual")
                for duration in ["5m","15m","60m","manual"]:
                    verify(call(pause_tool,{"duration":duration},deferred=duration in ("5m","manual")),
                           True, 3, 2, duration)
                    check(True, 3, 2, duration)
                verify(call(resume_tool, {}, deferred=True), True, 3, 2)
                assert read_text()=="筆記 暫停期間"
                verify(json.loads(invoke("pause","60m","--json")), True, 3, 2, "60m")
                assert "已暫停".encode() in invoke("status")
                invoke("resume")
                check(True, 3, 2)
                join("none", ["筆記","恢復後"])
                check(True, 4, 2)
                invoke("clear-unpinned")
                check(True, 2, 2)
                invoke("clear")
                check(True, 0, 0)
            finally:
                process.terminate()
print("四語工具搜尋、MCP 直接與延後呼叫、合併格式、定時暫停、恢復不補錄、相容舊版查詢、文字上限、記錄摘要、未啟用、清除與鎖定測試通過")
