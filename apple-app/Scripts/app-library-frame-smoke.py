"""在 Apple ARM64 執行層檢查套件匯入和分段抵達的 WebView 訊框。"""
from pathlib import Path
from types import SimpleNamespace
import io
import json
import os
import socket
import struct
import sys

app = Path(__file__).resolve().parents[1]
os.environ["LIBUNICORN_PATH"] = str(app / ".build/unicorn-tci-mac")
sys.path[:0] = [str(app / "Userland"), str(app / ".build/Arm64Userland")]
from linuxarm64 import LinuxProcess


def frame(kind, size):
    header = struct.pack("<2sBH", b"\xa5\x5a", kind, min(size, 65535))
    return header if size < 65535 else header + struct.pack("<I", size)


host, worker = socket.socketpair()
with host, worker:
    host.setblocking(False)
    guest = LinuxProcess.__new__(LinuxProcess)
    guest.app_library = host
    guest.app_library_input = bytearray()
    guest.app_library_package_end = 0
    guest.app_library_output = bytearray()
    guest.app_library_language = "zh-TW"
    guest.desktop_input = SimpleNamespace(messages=bytearray(), generation=0)
    # 框內包含中文字、多位元組字元及看似控制指令的換行，不可當作下一筆事件。
    def line(*args):
        return json.dumps(args, separators=(",", ":")).encode() + b"\n"

    raw = '麻將\n🍀\n["exit"]\n'.encode()
    header = line("app-import", len(raw), "zh-TW")
    launch = line("app-library", 76, "example.app", "zh-TW")
    previous = line("app-library", 15, "old", "zh-TW")
    stream = previous + header + raw + header + raw + launch
    for step in range(1, len(stream) + 1):
        guest.control_input = bytearray()
        guest.control_package = None
        for pos in range(0, len(stream), step):
            for event, *args in guest.control_messages(stream[pos:pos+step]):
                assert event == "app-library"
                guest.post_app_library(*args)
        assert not guest.control_input and guest.control_package is None
        assert guest.app_library_input == (frame(15, 3) + b"old" + (frame(15, len(raw)) + raw) * 2
                                             + frame(76, 11) + b"example.app")
        guest.app_library_input.clear()
        guest.app_library_package_end = 0
    for invalid in (-1, 0, True, 1.2, "2", guest.APP_LIMIT + 1):
        try:
            list(guest.control_messages(line("app-import", invalid, "zh-TW")))
        except ValueError:
            pass
        else:
            raise AssertionError("不正確的長度獲接受")
    assert not list(guest.control_messages(header + raw[:-1]))
    assert not guest.app_library_input
    assert list(guest.control_messages(raw[-1:])) == [("app-library", 15, raw, "zh-TW")]
    for size in (65534, 65535, 65536, 256 * 1024):
        text = "A" * size
        guest.post_app_library(15, text, "zh-TW")
        assert guest.app_library_input == frame(15, size) + text.encode()
        guest.app_library_input.clear()
        guest.app_library_package_end = 0
        for kind in (ord("h"), ord("b")):
            packet = frame(kind, size) + text.encode()
            for part in (packet[:5], packet[5:8], packet[8:]):
                for at in range(0, len(part), 4096):
                    worker.sendall(part[at:at+4096])
                    guest.poll_app_library({})
            assert guest.desktop_input.messages == packet
            guest.desktop_input.messages.clear()
    # 同一輪送出匯入、安裝、啟動。先保留尚未寫出的套件，再檢查普通指令的上限。
    errors = []
    guest.diagnostics = io.StringIO()
    guest.display_message = lambda kind, text: errors.append((kind, text))
    package = b"P" * (3 * 1024 * 1024)
    name = b"example.app"
    guest.post_app_library(15, package.decode(), "zh-TW")
    for kind in (ord("I"), ord("L")):
        guest.post_app_library(kind, name.decode(), "zh-TW")
    assert not errors, "大型套件後的安裝或啟動指令遭拒絕"
    expected = frame(15, len(package)) + package
    expected += b"".join(frame(kind, len(name)) + name for kind in b"IL")
    assert guest.app_library_input == expected
    for _ in range(8):
        guest.post_app_library(ord("F"), "x" * 16384, "zh-TW")
    assert errors == [(ord("S"), "app_error")]
    assert len(guest.app_library_input) <= len(package) + 9 + 131072
    worker.setblocking(False)
    received = bytearray()
    queued = bytes(guest.app_library_input)
    for _ in range(2048):
        guest.poll_app_library({})
        try:
            received.extend(worker.recv(65536))
        except BlockingIOError:
            pass
        if len(received) == len(queued):
            break
    assert received == queued and not guest.app_library_input and guest.app_library_package_end == 0
    errors.clear()
    for _ in range(8):
        guest.post_app_library(ord("F"), "x" * 16384, "zh-TW")
    assert errors == [(ord("S"), "app_error")]
    guest.app_library_input.clear()
    worker.sendall(frame(ord("h"), 64 * 1024 * 1024 + 1))
    guest.poll_app_library({})
    assert guest.app_library is None and not guest.desktop_input.messages and not guest.app_library_package_end
print("Apple 大型套件匯入後連續安裝與啟動、延伸標頭分段、HTML 和腳本轉送、超限拒絕與排空後復原通過")
