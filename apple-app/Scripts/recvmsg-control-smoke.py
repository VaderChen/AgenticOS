"""用 App 內的 ARM64 相容層驗證 WebView 表頭、控制區截斷和描述符釋放。"""
import argparse
import array
import os
import socket
import sys
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.app.resolve() / "Contents/Resources/Arm64Userland"))
    from linuxarm64 import LinuxProcess
    from network import SocketState

    with tempfile.TemporaryDirectory() as folder, tempfile.TemporaryFile() as storage:
        guest = LinuxProcess(Path(folder), Path(folder), width=64, height=64)
        local, peer = socket.socketpair()
        try:
            fd = guest.network.register(local, SocketState(1, 1, 0, True), False)
            guest.uc.mem_map(0x10000, 16384)
            header, vector, control, buffer = 0x10000, 0x10040, 0x10080, 0x11000
            cloexec = 0x40000000
            host_fds = set(os.listdir("/dev/fd"))
            for size in (16, 4096):
                pixels = bytes(index % 251 for index in range(size))
                for rights in (False, True):
                    for capacity in (0, 32):
                        guest.put(vector, "<QQ", buffer, size)
                        guest.put(header, "<QI4xQQQQi4x", 0, 0, vector, 1, control, capacity, 0)
                        guest.uc.mem_write(control, b"!" * 32)
                        attachments = [(socket.SOL_SOCKET, socket.SCM_RIGHTS,
                                        array.array("i", [storage.fileno()] * 3))] if rights else []
                        assert peer.sendmsg([pixels], attachments) == size
                        assert guest.network.recvmsg(fd, header, cloexec | 0x40) == size
                        assert guest.get(header + 40, "<Qi") == (0, cloexec | (8 if rights else 0))
                        assert guest.uc.mem_read(control, 32) == b"!" * 32
                        assert guest.uc.mem_read(buffer, size) == pixels
                        assert set(os.listdir("/dev/fd")) == host_fds
        finally:
            local.close()
            peer.close()
            guest.shutdown()
    print("小表頭、直接寫入客體記憶體、控制區截斷與宿主描述符釋放均通過。")


if __name__ == "__main__":
    main()
