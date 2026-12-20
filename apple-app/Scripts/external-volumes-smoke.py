"""驗證 Mac App 內的磁碟連接、掛載通知、檔案讀寫及拔除後的存取。"""
import argparse
import errno
import json
import os
import select
import struct
import sys
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("--scratch-parent", type=Path, help="在指定磁碟建立並清除測試資料夾")
    args = parser.parse_args()
    sys.path.insert(0, str(args.app.resolve() / "Contents/Resources/Arm64Userland"))
    from linuxarm64 import LinuxProcess

    with tempfile.TemporaryDirectory() as workspace, tempfile.TemporaryDirectory(dir=args.scratch_parent) as shared:
        profile, disk = Path(workspace), Path(shared)
        root = profile / "linux"
        root.mkdir()
        (disk / "來源").write_bytes(b"AgenticOS")
        (disk / "link").symlink_to(profile)
        reader, writer = os.pipe()
        with tempfile.TemporaryFile() as output:
            guest = LinuxProcess(root, profile, width=64, height=64, control=reader, wire=output.fileno())
            try:
                guest.uc.mem_map(0x10000, 16384)

                def name(path, address=0x10000):
                    guest.uc.mem_write(address, os.fsencode(path) + b"\0")
                    return address

                def control(*values):
                    os.write(writer, (json.dumps(values) + "\n").encode())
                    guest.read_control()

                def notified():
                    guest.put(0x12000, "<ihh", watch, select.POLLPRI, 0)
                    return guest.ppoll(0x12000, 1, 0x12100)

                path = "/media/測試 USB"
                watch = guest.openat(-100, name("/proc/self/mounts"), 0, 0)
                assert notified() == 0 and guest.access(-100, name(path), 4) == -errno.ENOENT
                control("mount-folder", "first", str(disk), "測試 USB")
                header = os.pread(output.fileno(), 5, 0)
                magic, kind, size = struct.unpack("<2sBH", header)
                assert magic == b"\xa5\x5a" and kind == 0x87
                assert json.loads(os.pread(output.fileno(), size, 5)) == ["first", path, ""]
                assert notified() == 1 and notified() == 0
                assert guest.seek(watch, 0, 0) == 0
                assert b"\\040USB" in guest.read_data(guest.descriptor(watch), 2048)
                assert guest.access(-100, name(path), 4) == 0
                directory = guest.openat(-100, name(path), 0x4000, 0)
                size = guest.getdents(directory, 0x11000, 4096)
                assert "來源".encode() in guest.uc.mem_read(0x11000, size)
                assert guest.statfs(name(path), 0x11000) == guest.fstatfs(directory, 0x11000) == 0
                assert guest.get(0x11000, "<3Q")[2] == os.statvfs(disk).f_blocks
                fd = guest.openat(directory, name("來源"), 0, 0)
                assert guest.read(fd, 0x11000, 32) == 9 and guest.uc.mem_read(0x11000, 9) == b"AgenticOS"
                guest.close(fd)
                assert guest.invoke(guest.openat, directory, name("link/desktop.lock"), 0, 0) < 0
                assert guest.mkdirat(directory, name("資料"), 0o700) == 0
                fd = guest.openat(directory, name("資料/原名"), 0x42, 0o600)
                assert guest.write(fd, 0x11000, 9) == 9
                assert guest.renameat(directory, name("資料/原名"), directory, name("資料/新名", 0x10100)) == 0
                assert (disk / "資料/新名").read_bytes() == b"AgenticOS"
                exclusive = guest.calls[276]
                (disk / "資料/已有").symlink_to("不存在")
                assert guest.invoke(exclusive, directory, name("資料/新名"), directory,
                                    name("資料/已有", 0x10100), 1) == -errno.EEXIST
                assert (disk / "資料/已有").is_symlink()
                (disk / "資料/已有").unlink()
                assert guest.invoke(exclusive, directory, name("資料/新名"), -100,
                                    name("/移出", 0x10100), 1) == -errno.EXDEV
                assert guest.invoke(exclusive, directory, name("資料/新名"), directory,
                                    name("資料/日期", 0x10100), 1) == 0
                assert (disk / "資料/日期").read_bytes() == b"AgenticOS"
                assert guest.invoke(exclusive, directory, name("資料/日期"), directory,
                                    name("資料/新名", 0x10100), 0) == 0
                assert guest.renameat(directory, name("資料/新名"), -100, name("/移出", 0x10100)) == -errno.EXDEV
                assert guest.umount(name(path), 8) == -errno.EBUSY
                assert guest.unlinkat(directory, name("資料/新名"), 0) == 0
                assert guest.unlinkat(directory, name("資料"), 0x200) == 0
                control("unmount-folder", "first")
                assert notified() == 1 and not guest.volumes.by_path
                assert guest.invoke(guest.read, fd, 0x11000, 1) == -errno.ENODEV
                assert guest.close(fd) == guest.close(directory) == 0
                control("mount-folder", "second", str(disk), "測試 USB")
                assert guest.umount(name(path), 8) == 0 and not guest.volumes.by_path
            finally:
                guest.shutdown()
                os.close(reader)
                os.close(writer)
    print("掛載通知、目錄列舉、容量、檔案讀寫、範圍限制、卸載及重新連接均通過。")


if __name__ == "__main__":
    main()
