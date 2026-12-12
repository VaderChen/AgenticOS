"""在獨立的客體根目錄驗證 Unix 串流的隔離、跨程序操作與 Linux ARM64 ABI。"""
import errno
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
from contextlib import contextmanager

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess, PAGE


@contextmanager
def environment(folder):
    root = folder / "root"
    (root / "tmp").mkdir(parents=True)
    reader, writer = os.pipe()
    try:
        guest = LinuxProcess(root, folder, width=64, height=64, control=reader)
        try:
            yield guest
        finally:
            guest.shutdown()
    finally:
        os.close(reader)
        os.close(writer)


def address(guest, path):
    page = guest.mmap(0, PAGE, 3, 0x22, -1, 0)
    data = b"\1\0" + path
    guest.uc.mem_write(page, data)
    return page, len(data)


def stream(guest):
    fd = guest.network.new_socket(1, 0x801, 0)
    assert fd >= 0
    return fd


def isolation(first, second, folder):
    for raw in (b"/tmp/test.sock\0", b"\0abstract\0name"):
        name = address(first, raw)
        server = stream(first)
        assert not first.network.bind(server, *name)
        assert not first.network.listen(server, 2)
        assert second.network.connect(stream(second), *address(second, raw)) == (-2 if raw[0] else -111)
        client = stream(first)
        if raw[0]:
            assert first.unix_chmodat(-100, name[0] + 2, 0) == 0
            assert first.network.connect(client, *name) == -errno.EACCES
            assert first.unix_chmodat(-100, name[0] + 2, 0o600) == 0
        pid = first.fork(17, 0)
        child = first.processes[pid]
        assert child.network.connect(client, *name) == 0
        accepted = first.network.accept4(server, 0, 0, 0x800)
        assert accepted >= 0
        size = name[0] + 128
        first.put(size, "<I", 12)
        assert first.getsockopt(accepted, 1, 17, size + 4, size) == 0
        assert first.get(size + 4, "<iII") == (pid, 1000, 1000)
        assert child.write(client, name[0], name[1]) == name[1]
        assert first.read(accepted, size, name[1]) == name[1]
        assert bytes(first.uc.mem_read(size, name[1])) == b"\1\0" + raw
        for number in list(child.files):
            child.close(number)
        first.close(client)
        assert first.read(accepted, size, 1) == 0
        first.close(accepted)
        first.close(server)
        if raw[0]:
            assert first.network.connect(stream(first), *name) == -111
            assert first.unlinkat(-100, name[0] + 2, 0) == 0
        assert not first.unix_names and not first.unix_pending[0]
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as host:
        path = folder / "host.sock"
        host.bind(str(path))
        host.listen(1)
        host.setblocking(False)
        assert first.network.connect(stream(first), *address(first, os.fsencode(path) + b"\0")) == -2
        (first.root / "escape").symlink_to(folder)
        assert first.invoke(first.network.connect, stream(first),
                            *address(first, b"/escape/host.sock\0")) == -errno.EACCES
        try:
            host.accept()
        except BlockingIOError:
            pass
        else:
            raise AssertionError("客體不應連接宿主 socket")


def main():
    with tempfile.TemporaryDirectory(dir="/private/tmp") as scratch:
        folder = Path(scratch)
        with environment(folder / "first") as first, environment(folder / "second") as second:
            isolation(first, second, folder)
        with environment(folder / "arm64") as guest:
            elf = guest.root / "stream"
            subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2",
                            "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"), "-o", elf], check=True)
            guest.load(elf, ["/stream"], ["LANG=C"], "/stream")
            status = guest.run()
            assert status == 0, status


if __name__ == "__main__":
    main()
