"""在隔離的測試桌面驗證記錄摘要、篩選與鎖定限制。"""
import json
import os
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
    for mode in ("locked", "off", "serve"):
        with subprocess.Popen([desktop, mode], stdout=subprocess.PIPE) as process:
            try:
                assert process.stdout.readline().strip() == b"ready"
                if mode == "locked":
                    for action in ["status", "all", "pinned", "clear", "clear-unpinned"]:
                        invoke(action, ok=False)
                    continue
                if mode == "off":
                    check(False, 0, 0)
                    invoke("pinned")
                    check(False, 0, 0)
                    continue
                check(True, 3, 2)
                assert b"3 / 20" in invoke("status")
                invoke("pinned")
                invoke("all")
                invoke("clear", "--json", ok=False)
                check(True, 3, 2)
                invoke("clear-unpinned")
                check(True, 2, 2)
                invoke("clear")
                check(True, 0, 0)
            finally:
                process.terminate()
print("四語工具搜尋、記錄摘要、未啟用、清除與鎖定測試通過")
