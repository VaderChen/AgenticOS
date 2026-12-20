"""驗證 ARM64 檔案映射一致性。"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import browser_session
import native_memory
from linuxarm64 import File, LinuxProcess


def check_runtime_files(guest, root):
    """同一資源重複映射、淘汰及檔案異動，既有私有頁皆須保持獨立。"""
    length = 17 * 4096
    source = root / "runtime.dat"
    source.write_bytes(b"A" * length + b"B" * (length - 1))
    session = guest.browser_session = browser_session.BrowserSession(guest)
    fd = guest.new_fd(File("/usr/lib/runtime.dat", os.open(source, os.O_RDONLY)))
    addresses = []

    def load(offset, shared=False):
        address = guest.mmap(0, length, 1 if shared else 3, 1 if shared else 2, fd, offset)
        assert address > 0
        addresses.append(address)
        return address

    try:
        with patch.object(browser_session, "FILE_IMAGE_LIMIT", length):
            a = load(0)
            if (native_memory.host_copy is not None and hasattr(os, "preadv")
                    and os.getenv("AGENTICOS_COPIED_FILE_MAPPING") != "1"):
                assert session.file_image_bytes == length
            guest.uc.mem_write(a, b"X")
            with patch.object(guest, "map_private_file", wraps=guest.map_private_file) as read:
                b = load(0)
                if session.file_images:
                    assert not read.called
            assert guest.uc.mem_read(b, 1) == b"A"
            guest.uc.mem_write(b, b"Y")
            assert guest.uc.mem_read(a, 1) == b"X"
            c = load(length)
            assert guest.uc.mem_read(c + length - 2, 2) == b"B\0"
            assert session.file_image_bytes <= length
            assert guest.uc.mem_read(a, 1) == b"X"
            source.write_bytes(b"C" * (2 * length))
            d = load(length)
            assert guest.uc.mem_read(d, 1) == b"C"
            assert guest.uc.mem_read(c, 1) == b"B"
            with patch.object(browser_session, "clone_private_mapping", return_value=None):
                assert guest.uc.mem_read(load(length), 1) == b"C"
            shared = load(length, shared=True)
            with source.open("r+b", buffering=0) as writer:
                assert os.pwrite(writer.fileno(), b"D", length) == 1
                guest.file_views.written(writer.fileno(), (b"D",), 1, length)
            assert guest.uc.mem_read(shared, 1) == b"D"
            assert guest.uc.mem_read(d, 1) == b"C"
            session.close()
            assert not session.file_images and not session.file_image_bytes
            assert guest.uc.mem_read(b, 1) == b"Y"
            assert guest.uc.mem_read(d, 1) == b"C"
            guest.descriptor(fd).path = "/home/browser/runtime.dat"
            assert guest.uc.mem_read(load(length), 1) == b"D"
            assert not session.file_images
    finally:
        session.close()
        guest.browser_session = None
        for address in addresses:
            assert guest.munmap(address, length) == 0
        guest.close(fd)


def main():
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        (root / "tmp").mkdir(parents=True)
        (root / "dev").mkdir()
        elf = root / "file-views-smoke"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2",
                        "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"), "-o", elf], check=True)
        reader, writer = os.pipe()
        try:
            with (profile / "log").open("w+") as log:
                guest = LinuxProcess(root, profile, width=64, height=64, control=reader, diagnostics=log)
                try:
                    check_runtime_files(guest, root)
                    guest.load(elf, ["/file-views-smoke"], ["LANG=C"], "/file-views-smoke")
                    status = guest.run()
                    assert not guest.file_views.groups
                    log.seek(0)
                    assert status == 0 and "AOS_ARM64_VIEWS_PASS" in log.read().splitlines(), status
                    print("AOS_ARM64_VIEWS_PASS")
                finally:
                    guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    main()
