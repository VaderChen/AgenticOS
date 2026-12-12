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

    directory = open_file("/proc/self/fd", 0x10000 | 0x80000)
    nested = open_file(f"/proc/self/fd/{directory}", 0x10000)
    assert directory >= 0 and nested >= 0 and entries(directory) == entries(nested)
    assert process.close(nested) == 0
    assert entries(directory) == {(str(fd), stat.S_IFLNK >> 12) for fd in process.files}
    assert process.fstat(directory, output) == 0 and stat.S_ISDIR(process.get(output + 16, "<I")[0])
    assert process.statat(directory, path(str(source)), output, 0x100) == 0
    assert stat.S_ISLNK(process.get(output + 16, "<I")[0])
    assert process.statat(directory, path(str(source)), output, 0) == 0
    assert stat.S_ISREG(process.get(output + 16, "<I")[0])
    assert open_file(str(source), 0x20000, directory) == -errno.ELOOP
    assert open_file(str(source), os.O_WRONLY, directory) == -errno.EACCES
    reopened = open_file(str(source), directory=directory)
    assert process.read(reopened, output, 3) == 3 and process.uc.mem_read(output, 3) == b"abc"
    assert process.seek(source, 0, os.SEEK_CUR) == 2

    assert process.pipe2(page, 0) == 0
    reader, writer = process.get(page, "<ii")
    pipe_link = readlink(f"/proc/self/fd/{reader}")
    assert pipe_link == readlink(f"/proc/self/fd/{writer}") and pipe_link.startswith("pipe:[")
    assert open_file(f"/proc/self/fd/{reader}", 0x10000) == -errno.ENOTDIR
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
        finally:
            os.close(host)

    (root / "sub").mkdir()
    (root / "sub/child").write_bytes(b"child")
    sub = open_file("/sub", 0x10000)
    sub_again = open_file(f"/proc/self/fd/{sub}", 0x10000)
    inner = open_file("child", directory=sub_again)
    assert process.read(inner, output, 5) == 5 and process.uc.mem_read(output, 5) == b"child"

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
