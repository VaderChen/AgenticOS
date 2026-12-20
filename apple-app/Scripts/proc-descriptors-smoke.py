"""核對客體自己的描述符、重新開檔、程序身分與 namespace 能力。"""
import errno
import fcntl
import os
import stat
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess, PAGE


def check(process, root):
    page = process.mmap(0, 2 * PAGE, 3, 0x22, -1, 0)
    output = page + PAGE

    def path(text):
        process.uc.mem_write(page, os.fsencode(text) + b"\0")
        return page

    def open_file(name, flags=0, directory=-100):
        return process.invoke(process.openat, directory, path(name), flags, 0)

    def readlink(name):
        size = process.invoke(process.readlinkat, -100, path(name), output, 512)
        return os.fsdecode(bytes(process.uc.mem_read(output, size))) if size >= 0 else size

    def entries(fd):
        assert process.seek(fd, 0, os.SEEK_SET) == 0
        found = set()
        while (size := process.getdents(fd, output, 32)) > 0:
            data = process.uc.mem_read(output, size)
            offset = 0
            while offset < size:
                _, _, length, kind = struct.unpack_from("<QQHB", data, offset)
                name = bytes(data[offset + 19:offset + length]).partition(b"\0")[0]
                found.add((os.fsdecode(name), kind))
                offset += length
        assert size == 0
        return found

    output_fd = open_file("/created", 1 | 0x40 | 0x80 | 0x400 | 0x80000)
    assert output_fd >= 0
    assert process.fcntl(output_fd, 3, 0) == 1 | 0x400  # Linux O_WRONLY | O_APPEND
    assert process.fcntl(output_fd, 1, 0) == 1         # FD_CLOEXEC 屬於描述符而非開檔狀態
    copy = process.dup(output_fd)
    assert process.fcntl(copy, 3, 0) == 1 | 0x400
    assert process.fcntl(copy, 1, 0) == 0
    info = open_file(f"/proc/self/fdinfo/{output_fd}")
    count = process.read(info, output, 512)
    assert b"flags:\t02002001\n" in bytes(process.uc.mem_read(output, count))
    assert process.close(info) == 0
    assert process.close(copy) == 0
    assert process.close(output_fd) == 0

    fixture = root / "sample"
    fixture.write_bytes(b"abcdef")
    source = open_file("/sample")
    alias = process.dup(source)
    original = f"/proc/self/fd/{source}"
    assert process.seek(source, 2, os.SEEK_SET) == 2
    assert readlink(original) == "/sample"

    # 以已開啟的項目存取標籤，測試容量查詢、二進位值、原子新增及移除。
    key, value = page + 256, page + 512
    tag = b"user.agenticos.tag.red\0"
    process.uc.mem_write(key, tag)
    process.uc.mem_write(value, b"x\0y")

    def attr(number, *args):
        return process.invoke(process.calls[number], path(original), *args)

    assert attr(5, key, 0, 0, 1) == 0
    assert attr(5, key, 0, 0, 1) == -errno.EEXIST
    assert attr(8, key, 0, 0) == 0
    assert attr(11, 0, 0) == len(tag)
    assert attr(11, output, 2) == -errno.ERANGE
    assert attr(11, output, 128) == len(tag) and process.uc.mem_read(output, len(tag)) == tag
    assert attr(5, key, value, 3, 2) == 0
    assert attr(8, key, 0, 0) == 3
    assert attr(8, key, output, 3) == 3 and process.uc.mem_read(output, 3) == b"x\0y"
    assert attr(5, key, value, 65537, 0) == -errno.E2BIG
    fixture.rename(root / "moved")
    fixture.write_bytes(b"replacement")
    assert attr(8, key, 0, 0) == 3
    assert attr(14, key) == 0 and attr(8, key, 0, 0) == -61
    (root / "moved").replace(fixture)
    assert attr(14, key) == -61 and attr(5, key, value, 3, 2) == -61
    process.uc.mem_write(key, b"com.apple.FinderInfo\0")
    assert attr(5, key, 0, 0, 0) == -95 and attr(14, key) == -95
    assert process.invoke(process.calls[11], path("/sample"), 0, 0) == -95
    many = [f"user.{'a'*64}.{n}".encode() + bytes(1) for n in range(10)]
    for item in many:
        process.uc.mem_write(key, item)
        assert attr(5, key, 0, 0, 1) == 0
    length = sum(map(len, many))
    assert attr(11, output, 512) == -errno.ERANGE
    assert attr(11, output, PAGE) == length
    assert set(bytes(process.uc.mem_read(output, length)).split(bytes(1))[:-1]) == {item[:-1] for item in many}
    for item in many:
        process.uc.mem_write(key, item)
        assert attr(14, key) == 0

    # 以 arm64 ABI 數值驗證，不沿用宿主或相容層自行定義的常數。
    assert open_file("/sample", 0x4000) == -errno.ENOTDIR
    (root / "link").symlink_to("sample")
    assert open_file("/link", 0x8000) == -40  # Linux ELOOP
    followed = open_file("/link", 0x20000)
    assert followed >= 0 and process.close(followed) == 0
    if sys.platform == "darwin":
        (root / "broken").symlink_to("missing")
        for name in ("link", "broken"):
            pinned = open_file("/" + name, 0x200000 | 0x8000 | 0x80000)
            assert pinned >= 0, pinned
            old = (root / name).lstat()
            (root / name).unlink()
            (root / name).touch()
            assert process.statx(pinned, path(""), 0x1000, 0x800, output) == 0
            assert process.get(output, "<I")[0] & 0x800
            assert stat.S_ISLNK(process.get(output+28, "<H")[0])
            assert process.get(output+32, "<Q")[0] == old.st_ino
            assert process.close(pinned) == 0

    directory = open_file("/proc/self/fd", 0x4000 | 0x80000)
    nested = open_file(f"/proc/self/fd/{directory}", 0x4000)
    assert directory >= 0 and nested >= 0 and entries(directory) == entries(nested)
    assert process.close(nested) == 0
    assert entries(directory) == {(str(fd), stat.S_IFLNK >> 12) for fd in process.files}
    assert process.fstat(directory, output) == 0 and stat.S_ISDIR(process.get(output + 16, "<I")[0])
    assert process.statat(directory, path(str(source)), output, 0x100) == 0
    assert stat.S_ISLNK(process.get(output + 16, "<I")[0])
    assert process.statat(directory, path(str(source)), output, 0) == 0
    assert stat.S_ISREG(process.get(output + 16, "<I")[0])
    assert open_file(str(source), 0x8000, directory) == -40  # Linux ELOOP
    assert open_file(str(source), os.O_WRONLY, directory) == -errno.EACCES
    reopened = open_file(str(source), directory=directory)
    assert process.read(reopened, output, 3) == 3 and process.uc.mem_read(output, 3) == b"abc"
    assert process.seek(source, 0, os.SEEK_CUR) == 2

    assert process.pipe2(page, 0) == 0
    reader, writer = process.get(page, "<ii")
    pipe_link = readlink(f"/proc/self/fd/{reader}")
    assert pipe_link == readlink(f"/proc/self/fd/{writer}") and pipe_link.startswith("pipe:[")
    assert open_file(f"/proc/self/fd/{reader}", 0x4000) == -errno.ENOTDIR
    assert process.socketpair(1, 5 | 0x800, 0, page) == 0
    sock, _ = process.get(page, "<ii")
    duplicate = process.dup(sock)
    socket_link = readlink(f"/proc/self/fd/{sock}")
    assert socket_link == readlink(f"/proc/self/fd/{duplicate}")
    assert socket_link == f"socket:[{process.file_stat(process.files[sock]).st_ino}]"
    assert open_file(f"/proc/self/fd/{sock}") == -errno.ENXIO
    info = open_file(f"/proc/self/fdinfo/{sock}")
    count = process.read(info, output, 512)
    assert b"flags:\t04002\n" in bytes(process.uc.mem_read(output, count))
    info = open_file(f"/proc/self/fdinfo/{source}")
    count = process.read(info, output, 512)
    contents = bytes(process.uc.mem_read(output, count))
    assert b"pos:\t2\n" in contents and b"mnt_id:\t1\n" in contents
    assert process.close(alias) == 0 and readlink(f"/proc/self/fd/{alias}") == -errno.ENOENT
    assert (str(alias), stat.S_IFLNK >> 12) not in entries(directory)

    # 取得一個確實存在、同時不在客體表內的主機描述符。
    with fixture.open("rb") as opened:
        host = fcntl.fcntl(opened.fileno(), fcntl.F_DUPFD, 64)
        try:
            assert host not in process.files
            assert open_file(f"/proc/self/fd/{host}") == -errno.ENOENT
            assert readlink(f"/proc/self/fd/{host}") == -errno.ENOENT
            assert process.invoke(process.calls[11], path(f"/proc/self/fd/{host}"), 0, 0) == -errno.ENOENT
        finally:
            os.close(host)

    (root / "sub").mkdir()
    (root / "sub/child").write_bytes(b"child")
    sub = open_file("/sub", 0x4000)
    sub_again = open_file(f"/proc/self/fd/{sub}", 0x4000)
    inner = open_file("child", directory=sub_again)
    assert process.read(inner, output, 5) == 5 and process.uc.mem_read(output, 5) == b"child"

    # 目錄改名後，建立及另存仍應寫進原目錄。不能覆寫同名項目或跟隨符號連結。
    (root / "sub").rename(root / "moved-dir")
    (root / "sub").mkdir()
    prefix = f"/proc/self/fd/{sub}/"
    staging = open_file(prefix + ".stage", 2 | 0x40 | 0x80)
    assert staging >= 0 and process.close(staging) == 0
    assert not (root / "sub/.stage").exists()
    assert process.invoke(process.statat, -100, path(prefix + ".stage"), output, 0) == 0
    process.uc.mem_write(output, os.fsencode(prefix + "採購.tsv") + b"\0")
    assert process.invoke(process.linkat, -100, path(prefix + ".stage"), -100, output, 0) == 0
    assert process.invoke(process.linkat, -100, path(prefix + ".stage"), -100, output, 0) == -errno.EEXIST
    assert process.invoke(process.unlinkat, -100, path(prefix + ".stage"), 0) == 0
    process.uc.mem_write(output, os.fsencode(prefix + "renamed.tsv") + b"\0")
    assert process.invoke(process.renameat, -100, path(prefix + "採購.tsv"), -100, output) == 0
    assert (root / "moved-dir/renamed.tsv").is_file()
    # 目錄已被換名時，排他更名仍應使用同一個目錄描述符。
    exclusive = process.calls[276]
    process.uc.mem_write(output, os.fsencode(prefix + "child") + b"\0")
    assert process.invoke(exclusive, -100, path(prefix + "renamed.tsv"), -100, output, 1) == -errno.EEXIST
    assert (root / "moved-dir/child").read_bytes() == b"child"
    process.uc.mem_write(output, os.fsencode(prefix + "新名.tsv") + b"\0")
    assert process.invoke(exclusive, -100, path(prefix + "renamed.tsv"), -100, output, 3) == -errno.EINVAL
    assert process.invoke(exclusive, -100, path(prefix + "renamed.tsv"), -100, output, 1) == 0
    assert (root / "moved-dir/新名.tsv").is_file() and not (root / "sub/新名.tsv").exists()
    (root / "moved-dir/link").symlink_to(fixture)
    assert open_file(prefix + "link", 1 | 0x200) == -40 and fixture.read_bytes() == b"abcdef"
    assert open_file(original + "/test", 0x40 | 0x80) == -errno.ENOTDIR
    assert open_file(f"/proc/self/fd/{host}/test", 0x40 | 0x80) == -errno.ENOENT

    process.thread.context = process.uc.context_save()
    child = process.processes[process.fork(17, 0)]
    assert child.close(source) == 0 and source in process.files and source not in child.files
    for owner, other in ((process, child), (child, process)):
        owner.uc.mem_write(page, f"/proc/{other.pid}/fd/{source}\0".encode())
        assert owner.invoke(owner.readlinkat, -100, page, output, 300) == -errno.EACCES
    assert process.close(source) == 0 and readlink(original) == -errno.ENOENT

    for number in (148, 150):
        assert process.invoke(process.calls[number], page, page + 4, page + 8) == 0
        assert process.get(page, "<III") == (1000, 1000, 1000)
        assert process.invoke(process.calls[number], page, 0, page + 8) == -errno.EFAULT
    for number in (147, 149):
        assert process.invoke(process.calls[number], 1000, 0xffffffff, 1000) == 0
        assert process.invoke(process.calls[number], 1000, 0, 1000) == -errno.EPERM
    assert process.clone(0x10000011, page, 0, 0, 0) == -errno.EINVAL
    assert process.clone(0x10010000, page, 0, 0, 0) == -errno.EINVAL


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        profile = Path(temp)
        root = profile / "root"
        root.mkdir()
        process = LinuxProcess(root, profile, width=64, height=64)
        try:
            check(process, root)
        finally:
            process.shutdown()
    print("描述符目錄、讀寫與路徑、宿主與程序隔離、UID/GID 及 namespace 錯誤測試通過。")
