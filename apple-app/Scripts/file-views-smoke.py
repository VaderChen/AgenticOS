"""驗證 ARM64 檔案映射一致性。"""
import ctypes
import gc
import hashlib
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


def check_program_snapshot(guest, root):
    """跨宿主頁面，原始檔被截短、共用索引釋放後仍可讀取既有映射。"""
    source = root / "program.dat"
    length, prefix, tail = 17 * 4096, 17, 113
    size = length - prefix - tail
    for clone in (native_memory._clone, None):
        session = browser_session.BrowserSession(guest)
        source.write_bytes(b"A" * 4096 + b"B" * length)
        with patch.object(native_memory, "_clone", clone), source.open("rb") as stream:
            for base in (0x200000, 0x300000):
                session.map_segment(guest, stream, base, length, 1, prefix, 4096 + prefix, size)
        assert len(session.images) == 1
        image = next(iter(session.images.values()))
        assert len(image) == length
        if clone is None:
            assert not isinstance(image, memoryview)
        print("程式區段由私人檔案快照提供" if isinstance(image, memoryview) else "程式區段由匿名映射提供")
        del image
        source.write_bytes(b"")
        session.close()
        assert not session.images
        for base in (0x200000, 0x300000):
            assert guest.uc.mem_read(base, length) == bytes(prefix) + b"B" * size + bytes(tail)
            assert guest.munmap(base, length) == 0


def check_desktop_snapshots(guest, root):
    """桌面程式與可信字型可解除原檔連結，仍須隔離客體寫入、裁掉頁面前後的資料。"""
    path = root / "desktop-image.dat"
    length = 2 << 20
    data = b"A" * (length - 33)
    path.write_bytes(data)
    with path.open("rb") as stream:
        info = os.fstat(stream.fileno())
        snapshot = native_memory.snapshot_file(guest.profile, stream.fileno(), info, info.st_size)
    if os.getenv("AGENTICOS_REQUIRE_SNAPSHOT") == "1":
        assert snapshot is not None
    if snapshot is not None:
        base = 0x500000
        with snapshot:
            assert guest.map_program_segment(snapshot, base, 65536, 5, 17, 4113, 65406)
            assert not guest.map_program_segment(snapshot, base+65536, 65536, 5, 1, 1, 1)
        path.write_bytes(b"")
        assert guest.uc.mem_read(base, 65536) == bytes(17) + b"A"*65406 + bytes(113)
        assert (base, base+65535, 5) in guest.uc.mem_regions()
        assert guest.munmap(base, 65536) == 0
    for clone in (native_memory._clone, None):
        path.write_bytes(data)
        name = "/usr/share/fonts/test.ttf"
        engine = guest.native_memory
        operation = native_memory.FontBitmap()
        approved = {name: {"length": len(data), "sha256": hashlib.sha256(data).hexdigest()}}
        with patch.object(native_memory, "_clone", clone), patch.dict(engine.approved_fonts, approved), \
                patch.dict(engine.operations, {"font_bitmap": (None, operation)}), path.open("rb") as stream:
            mapping, size = guest.map_private_file(stream.fileno(), length, 0, font=(name, 0x400000))
            with mapping:
                assert size == len(data) and mapping[size:] == bytes(length-size)
                assert path.stat().st_size == size
                mapping[0] = 0
                path.write_bytes(b"")
                assert mapping[size-1] == 65
            gc.collect()
            assert operation.sources[0].guest == 0x400000
            assert operation.sources[0].length == size
            assert ctypes.string_at(operation.sources[0].data, size) == data
    print("桌面程式權限、檔案截短、字型私有寫入與原生參照生命週期通過")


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


def check_snapshot_files(guest, root):
    """驗證大型資源各自改寫、補零、快取淘汰、截短原檔與無法建立快照的備援。"""
    length = 2 << 20
    prefix = 16 * 1024
    actual = length - 69123
    path = root / "large.dat"
    for clone in (native_memory._clone, None):
        path.write_bytes(b"P" * prefix + b"A" * actual)
        session = guest.browser_session = browser_session.BrowserSession(guest)
        fd = guest.new_fd(File("/opt/google/chrome/large.dat", os.open(path, os.O_RDONLY)))
        addresses = []

        def load(offset, shared=False):
            addr = guest.mmap(0, length, 1 if shared else 3, 1 if shared else 2, fd, offset)
            assert addr > 0
            addresses.append(addr)
            return addr

        try:
            with patch.object(native_memory, "_clone", clone), patch.object(browser_session, "FILE_IMAGE_LIMIT", length):
                first = load(prefix)
                second = load(prefix)
                assert path.stat().st_size == prefix + actual
                assert guest.uc.mem_read(first + actual - 1, 4) == b"A\0\0\0"
                assert guest.uc.mem_read(first + length - 1, 1) == b"\0"
                guest.uc.mem_write(first, b"X")
                assert guest.uc.mem_read(second, 1) == b"A"
                guest.uc.mem_write(second, b"Y")
                assert guest.uc.mem_read(first, 1) == b"X"
                assert os.pread(guest.descriptor(fd).host, 1, prefix) == b"A"
                current = next(iter(session.file_images.values()), None)
                snapped = isinstance(current, browser_session.FileSnapshot)
                if snapped:
                    assert clone is not None and os.fstat(current.file.fileno()).st_nlink == 0
                if clone is not None and os.getenv("AGENTICOS_REQUIRE_SNAPSHOT") == "1":
                    assert snapped
                print("大型檔案私有快照" if snapped else "大型檔案匿名備援")
                shared = load(prefix, True)
                with path.open("r+b", buffering=0) as writer:
                    assert os.pwrite(writer.fileno(), b"W", prefix) == 1
                    guest.file_views.written(writer.fileno(), (b"W",), 1, prefix)
                assert guest.uc.mem_read(shared, 1) == b"W"
                assert guest.uc.mem_read(second, 1) == b"Y"
                unaligned = load(4096)
                assert guest.uc.mem_read(unaligned, 1) == b"P"
                if snapped:
                    assert current.file.closed
                assert session.file_image_bytes <= length
                newer = load(prefix)
                assert guest.uc.mem_read(newer, 1) == b"W"
                path.write_bytes(b"")
                session.close()
                assert guest.uc.mem_read(first, 2) == b"XA"
                assert guest.uc.mem_read(second, 2) == b"YA"
                assert guest.uc.mem_read(newer + actual - 1, 2) == b"A\0"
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
                    check_program_snapshot(guest, root)
                    check_desktop_snapshots(guest, root)
                    check_runtime_files(guest, root)
                    check_snapshot_files(guest, root)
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
