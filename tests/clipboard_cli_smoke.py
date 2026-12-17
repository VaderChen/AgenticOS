"""在隔離的測試桌面驗證記錄摘要、篩選與鎖定限制。"""
import json
import os
import select
import socket
import subprocess
import sys
import tempfile

cli, desktop = sys.argv[1:]


def invoke(*args, ok=True):
    result = subprocess.run([cli, "--clipboard-history", *args], capture_output=True, timeout=10)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    assert "筆記".encode() not in result.stdout + result.stderr
    return result.stdout


def open_view(view, deferred=False, ok=True):
    name = "desktop_open_clipboard_history"
    params = {"name": name, "arguments": {"view": view}}
    if deferred:
        params = {"name": "agenticos.call", "arguments": params}
    messages = [
        {"method": "initialize", "id": 1, "params": {"protocolVersion": "2025-11-25"}},
        {"method": "notifications/initialized"},
        {"method": "tools/call", "id": 2, "params": params},
    ]
    data = "".join(json.dumps(dict(msg, jsonrpc="2.0")) + "\n" for msg in messages)
    output = subprocess.run([cli, "--mcp", "--allow", name] + (["--defer-tools"] if deferred else []),
                            input=data, text=True, capture_output=True, timeout=10, check=True)
    assert "筆記" not in output.stdout + output.stderr
    reply = json.loads(output.stdout.splitlines()[-1])
    if ok:
        assert reply["result"]["structuredContent"] == {"opened": True, "requested_view": view}, reply
    else:
        assert "error" in reply or reply["result"].get("isError"), reply


def check(enabled, count, pinned):
    assert json.loads(invoke("status", "--json")) == {
        "enabled": enabled, "count": count, "pinned": pinned, "limit": 20,
    }
    with socket.socket(socket.AF_UNIX) as peer:
        peer.settimeout(5)
        peer.connect(f"\0agenticos-open-v1-{os.getuid()}")
        peer.sendall(b"cstatus")
        peer.shutdown(socket.SHUT_WR)
        with peer.makefile("rb") as reply:
            assert reply.read() == bytes([0, 1, enabled, count, pinned, 20])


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
    for mode in ("locked", "off", "serve"):
        with subprocess.Popen([desktop, mode], stdout=subprocess.PIPE) as process:
            try:
                assert process.stdout.readline().strip() == b"ready"
                if mode == "locked":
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
                assert b"3 / 20" in invoke("status")
                invoke("pinned")
                invoke("all")
                invoke("unpinned")
                invoke("clear", "--json", ok=False)
                check(True, 3, 2)
                invoke("clear-unpinned")
                check(True, 2, 2)
                invoke("clear")
                check(True, 0, 0)
            finally:
                process.terminate()
print("四語工具搜尋、記錄摘要、未啟用、清除與鎖定測試通過")
