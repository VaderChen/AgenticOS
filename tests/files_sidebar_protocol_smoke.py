"""在隔離的 Linux 網路命名空間，以一般帳號測試新 CLI 對各代桌面的相容性。"""
import json
import os
import socket
import subprocess
import sys

uid = os.getuid()
assert uid != 0
with socket.socket(socket.AF_UNIX) as listener:
    listener.bind(f"\0agenticos-open-v1-{uid}")
    listener.listen()
    listener.settimeout(5)
    for version in (1, 2, 3, 4):
        with subprocess.Popen([sys.argv[1], "--file-tabs", "--json"], stdout=subprocess.PIPE) as cli:
            for request in (b"Bi", b"Bp", b"Bg", b"B")[:5-version]:
                conn, _ = listener.accept()
                with conn:
                    conn.settimeout(5)
                    with conn.makefile("rb") as stream:
                        assert stream.read(32) == request
                    if request != (b"B", b"Bg", b"Bp", b"Bi")[version-1]:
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
                    conn.sendall(f"\0{header}\n{row}\n".encode())
            output, _ = cli.communicate(timeout=5)
            assert cli.returncode == 0
            report = json.loads(output)
            assert report["tabs"][0].get("tab_id") == ("1234567890abcdef" if version == 4 else None)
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
print("檔案分頁 v1、v2、v3、v4 相容性測試通過")
