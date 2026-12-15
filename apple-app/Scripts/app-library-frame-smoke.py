"""在 Apple ARM64 執行層檢查套件匯入和分段抵達的 WebView 訊框。"""
from pathlib import Path
from types import SimpleNamespace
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
    guest.app_library_output = bytearray()
    guest.app_library_language = "zh-TW"
    guest.desktop_input = SimpleNamespace(messages=bytearray(), generation=0)
    for size in (65534, 65535, 65536, 256 * 1024):
        text = "A" * size
        guest.post_app_library(15, text, "zh-TW")
        assert guest.app_library_input == frame(15, size) + text.encode()
        guest.app_library_input.clear()
        for kind in (ord("h"), ord("b")):
            packet = frame(kind, size) + text.encode()
            for part in (packet[:5], packet[5:8], packet[8:]):
                for at in range(0, len(part), 4096):
                    worker.sendall(part[at:at+4096])
                    guest.poll_app_library({})
            assert guest.desktop_input.messages == packet
            guest.desktop_input.messages.clear()
    worker.sendall(frame(ord("h"), 64 * 1024 * 1024 + 1))
    guest.poll_app_library({})
    assert guest.app_library is None and not guest.desktop_input.messages
print("Apple 套件匯入、延伸標頭分段、HTML 和腳本轉送及超限拒絕通過")
