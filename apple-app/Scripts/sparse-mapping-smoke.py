"""驗證 Linux ARM64 的大型虛擬位址保留、分頁提交及 fork。"""
import errno
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import File, LinuxProcess, PAGE

PRIVATE_ANONYMOUS = 0x22
FIXED_NOREPLACE = 0x100000


def check(process, root):
    base, size = 0x2000000000, 32 << 30
    assert process.mmap(base, size, 0, PRIVATE_ANONYMOUS, -1, 0) == base
    assert not list(process.uc.mem_regions())
    assert process.mmap(base, PAGE, 0, PRIVATE_ANONYMOUS | FIXED_NOREPLACE, -1, 0) == -errno.EEXIST
    vector = process.mmap(0, PAGE, 3, PRIVATE_ANONYMOUS, -1, 0)
    assert process.mprotect(base + PAGE, 2 * PAGE, 3) == 0
    process.uc.mem_write(base + PAGE, b"data")
    assert process.mincore(base, 4 * PAGE, vector) == 0
    assert bytes(process.uc.mem_read(vector, 4)) == bytes([0, 1, 1, 0])
    assert process.mprotect(base, 3 * PAGE, 0) == 0
    assert process.mprotect(base + PAGE, PAGE, 3) == 0
    assert process.uc.mem_read(base + PAGE, 4) == b"data"
    assert process.madvise(base + PAGE, PAGE, 4) == 0
    assert process.uc.mem_read(base + PAGE, 4) == bytes(4)
    assert process.madvise(base + 2 * PAGE, PAGE, 4) == 0
    assert process.mincore(base, 4 * PAGE, vector) == 0
    assert bytes(process.uc.mem_read(vector, 4)) == bytes([0, 1, 0, 0])

    fixture = root / "page"
    fixture.write_bytes(b"file" + bytes(PAGE - 4))
    fd = process.new_fd(File("/page", os.open(fixture, os.O_RDONLY)))
    assert process.mmap(base + PAGE, PAGE, 1, 0x12, fd, 0) == base + PAGE
    assert process.uc.mem_read(base + PAGE, 4) == b"file"
    process.thread.context = process.uc.context_save()
    child = process.processes[process.fork(17, 0)]
    assert child.mprotect(base + 2 * PAGE, PAGE, 3) == 0
    assert child.munmap(base + PAGE, PAGE) == 0
    assert child.mincore(base, 3 * PAGE, vector) == -errno.ENOMEM
    assert process.uc.mem_read(base + PAGE, 4) == b"file"
    assert process.mincore(base, 3 * PAGE, vector) == 0
    assert bytes(process.uc.mem_read(vector, 3)) == bytes([0, 1, 0])
    assert process.munmap(base, size) == 0
    assert not process.reservations


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        profile = Path(temp)
        root = profile / "root"
        root.mkdir()
        process = LinuxProcess(root, profile, width=8, height=8)
        try:
            check(process, root)
        finally:
            process.shutdown()
    print("32 GiB 保留、部分提交、檔案覆蓋與子程序隔離測試通過。")
