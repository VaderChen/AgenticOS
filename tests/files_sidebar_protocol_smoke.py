"""在隔離的 Linux 網路命名空間，以一般帳號測試新 CLI 對各代桌面的相容性。"""
import json
import os
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

uid = os.getuid()
assert uid != 0
with socket.socket(socket.AF_UNIX) as listener:
    listener.bind(f"\0agenticos-open-v1-{uid}")
    listener.listen()
    listener.settimeout(5)
    protocols = (b"B", b"Bg", b"Bp", b"Bi", b"Bk")
    for version in range(1, len(protocols)+1):
        with subprocess.Popen([sys.argv[1], "--file-tabs", "--json"], stdout=subprocess.PIPE) as cli:
            for request in reversed(protocols[version-1:]):
                conn, _ = listener.accept()
                with conn:
                    conn.settimeout(5)
                    with conn.makefile("rb") as stream:
                        assert stream.read(32) == request
                    if request != protocols[version-1]:
                        conn.sendall(b"\x04")
                        continue
                    header = f"v{version}\t1\t0"
                    if version >= 3:
                        header += "\tsmall-icons\t320\t192"
                    row = "1\tfolder\t0\t0\tname\t0\t2f"
                    if version >= 2:
                        row += "\ticons"
                    if version >= 4:
                        row += "\t1234567890abcdef"
                    if version >= 5:
                        row += "\t1"
                    conn.sendall(f"\0{header}\n{row}\n".encode())
            output, _ = cli.communicate(timeout=5)
            assert cli.returncode == 0
            report = json.loads(output)
            assert report["tabs"][0].get("tab_id") == ("1234567890abcdef" if version >= 4 else None)
            assert report["tabs"][0].get("pinned") is (True if version >= 5 else None)
            assert report["tabs"][0]["presentation"] == ("list" if version == 1 else "icons")
            if version >= 3:
                assert report["sidebar_width"] == 320 and report["visible_sidebar_width"] == 192
                assert report["preferred_presentation"] == "small-icons"
            else:
                assert "sidebar_width" not in report and "preferred_presentation" not in report
    # 不得把舊版或不完整的回覆誤報為成功，尤其不可自動重送相對移動。
    tab = "1234567890abcdef"
    for direction, code, reply, valid in [
        ("left", "L", f"v2\t{tab}\t1\t0\t2\t3", True),
        ("right", "R", f"v2\t{tab}\t3\t1\t2\t3", True),
        ("first", "F", f"v2\t{tab}\t1\t1\t3\t3", True),
        ("last", "E", f"v2\t{tab}\t3\t0\t1\t3", True),
        ("last", "E", f"v1\t{tab}\t3\t0", False),
        ("last", "E", f"v2\t{tab}\t2\t0\t1\t3", False),
        ("first", "F", f"v2\t{tab}\t1\t0\t1\t3", False),
        ("left", "L", f"v2\t{tab}\t1\t0\t3\t3", False),
        ("right", "R", f"v2\t{tab}\t3\t0\t2\t2", False),
        ("right", "R", "v2\tfedcba0987654321\t3\t0\t2\t3", False),
    ]:
        args = [sys.argv[1], "--file-tabs", "move-id", tab, direction, "--json"]
        with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as cli:
            conn, _ = listener.accept()
            with conn:
                conn.settimeout(5)
                with conn.makefile("rb") as stream:
                    assert stream.read(32) == f"Bi{code}0{tab}".encode()
                conn.sendall(f"\0{reply}\n".encode())
            output, error = cli.communicate(timeout=5)
            assert (cli.returncode == 0) == valid, (direction, reply, output, error)
            if valid:
                assert json.loads(output)["execution_state"] == "state_verified"
            else:
                assert not output
    for action, code, row, valid in [
        ("pin-id", "p", f"v4\t{tab}\t1\t0\t1", True),
        ("unpin-id", "u", f"v4\t{tab}\t1\t1\t0", True),
        ("pin-id", "p", f"v4\t{tab}\t1\t1\t0", False),
        ("unpin-id", "u", f"v1\t{tab}\t1\t1", False),
        ("pin-id", "p", f"v4\t{tab}\t9\t0\t1", False),
        ("pin-id", "p", "v4\tfedcba0987654321\t2\t1\t1", False),
    ]:
        with subprocess.Popen([sys.argv[1], "--file-tabs", action, tab, "--json"],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as cli:
            conn, _ = listener.accept()
            with conn:
                conn.settimeout(5)
                with conn.makefile("rb") as stream:
                    assert stream.read(32) == f"Bi{code}0{tab}".encode()
                conn.sendall(f"\0{row}\n".encode())
            output, _ = cli.communicate(timeout=5)
            assert (cli.returncode == 0) == valid
            if valid:
                assert json.loads(output)["pinned"] == (code == "p")
            else:
                assert not output
print("檔案分頁 v1 至 v5 相容性、ID 和釘選狀態確認通過")

# 使用個別的家目錄，舊版和無效的分頁記錄都不會覆寫使用者的配置。
with tempfile.TemporaryDirectory() as home:
    layout = Path(home) / ".local/state/agenticos/file-layout"
    layout.parent.mkdir(parents=True)
    layout.touch(mode=0o600)

    def show_layout(version, flags, *, summary=False, valid=True):
        rows = b"".join(bytes([flag, 2, 0, 0, 0, 0, 0]) + b"/a" for flag in flags)
        layout.write_bytes(f"AOF{version}".encode() + bytes([len(flags), 0]) + rows)
        cmd = [sys.argv[1], "--file-layout", "show", "--summary-json" if summary else "--json"]
        result = subprocess.run(cmd, capture_output=True, env=dict(os.environ, HOME=home), timeout=5)
        assert (result.returncode == 0) == valid, (version, flags, result.stderr)
        if valid:
            return json.loads(result.stdout)["tabs"]
        assert not result.stdout

    for version, style in enumerate(("list", "icons", "small-icons"), start=1):
        tab, = show_layout(version, [(version - 1) << 5])
        assert tab["presentation"] == style and tab["directory"] == "/a" and tab["pinned"] is False
        show_layout(version, [128], valid=False)
    pinned, other = show_layout(4, [192, 32], summary=True)
    assert pinned["pinned"] and not other["pinned"] and pinned["presentation"] == "small-icons"
    assert all("directory" not in tab and "directory_hex" not in tab for tab in (pinned, other))
    for invalid in ([0, 128], [128, 32, 192], [224], [96]):
        show_layout(4, invalid, valid=False)
print("AOF1 至 AOF4 配置、唯讀摘要、非法旗標與釘選順序驗證通過")
