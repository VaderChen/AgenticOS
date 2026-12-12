"""在 Apple 相容層中驗證真正的 ARM64 程序及跨命名空間的 Unix 憑證。"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess
from user_namespace import NEWUSER


def credentials(process):
    address = process.mmap(0, 4096, 3, 0x22, -1, 0)
    assert process.socketpair(1, 5, 0, address) == 0
    client, server = process.get(address, "<ii")
    pid = process.getpid()
    assert process.unshare(NEWUSER) == 0
    ns = process.user_ns
    for name, value in (("setgroups", b"deny"), ("uid_map", b"21 1000 1"), ("gid_map", b"34 1000 1")):
        assert ns.update(name, value) == len(value)
    process.put(address, "<I", 12)
    assert process.getsockopt(server, 1, 17, address + 8, address) == 0
    assert process.get(address + 8, "<iII") == (pid, 21, 34)
    assert process.close(client) == process.close(server) == 0


def main():
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        (root / "tmp").mkdir(parents=True)
        elf = root / "user-namespace-smoke"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2",
                        "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"), "-o", elf], check=True)
        reader, writer = os.pipe()
        try:
            for mode in ("credentials", "guest"):
                guest = LinuxProcess(root, profile, width=64, height=64, control=reader)
                try:
                    if mode == "credentials":
                        credentials(guest)
                    else:
                        guest.load(elf, ["/user-namespace-smoke"], ["LANG=C"], "/user-namespace-smoke")
                        status = guest.run()
                        assert status == 0, status
                finally:
                    guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    main()
