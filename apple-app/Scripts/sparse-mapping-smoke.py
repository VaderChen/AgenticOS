"""驗證 Linux ARM64 的大型虛擬位址保留、分頁提交及 fork。"""
import errno
import mmap
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import File, LinuxProcess, PAGE
from native_memory import HOST_PAGE_SIZE, host_mincore, ram_view

PRIVATE_ANONYMOUS = 0x22
FIXED_NOREPLACE = 0x100000


def check_ranges(process):
    ranges = []
    for lo, hi in [(7, 9), (1, 3), (13, 14), (8, 10), (3, 4)]:
        ranges = process.add_range(ranges, lo, hi)
    ranges = process.remove_range(ranges, 8, 9)
    for start in range(16):
        for stop in range(start, 17):
            expected = sum(max(0, min(hi, stop) - max(lo, start)) for lo, hi in ranges)
            assert process.overlap_bytes(ranges, start, stop) == expected
    # 一頁既有私有資料，另三頁共用，新增一頁恰好到達上限。
    previous = process.data_limit, process.shared_ranges
    try:
        process.shared_ranges = [(PAGE, 3 * PAGE), (4 * PAGE, 5 * PAGE)]
        regions = [(0, 3 * PAGE - 1, 3), (3 * PAGE, 5 * PAGE - 1, 1)]
        for limit, exceeds in [(2 * PAGE, False), (2 * PAGE - 1, True)]:
            process.data_limit = (limit, limit)
            assert process.exceeds_data_limit(0, 5 * PAGE, True, regions) == exceeds
            assert not process.exceeds_data_limit(4 * PAGE, 5 * PAGE, True, regions)
    finally:
        process.data_limit, process.shared_ranges = previous


def check_readonly(process):
    def check_denied(guest, address):
        try:
            guest.browser_write(address, b"xx")
        except OSError as error:
            assert error.errno == errno.EFAULT
        else:
            raise AssertionError("不應寫入唯讀映射")

    base = process.mmap(0, 5 * PAGE, 3, PRIVATE_ANONYMOUS, -1, 0)
    first, middle, stop = base + PAGE, base + 2 * PAGE, base + 4 * PAGE
    assert process.munmap(first, 3 * PAGE) == 0
    process.map_backing(first, 3 * PAGE, 1, mmap.mmap(-1, 3 * PAGE), readonly_file=True)
    process.browser_write(first - 1, b"x")
    process.browser_write(stop, b"y")
    check_denied(process, first - 1)
    check_denied(process, stop - 1)
    assert process.mprotect(first, PAGE, 3) == -errno.EACCES
    process.thread.context = process.uc.context_save()
    child = process.processes[process.fork(17, 0)]
    check_denied(child, middle)
    assert child.mmap(middle, PAGE, 3, PRIVATE_ANONYMOUS | 0x10, -1, 0) == middle
    child.browser_write(middle, b"ok")
    check_denied(child, middle - 1)
    check_denied(child, middle + PAGE - 1)
    check_denied(process, middle)
    assert process.munmap(base, 5 * PAGE) == 0
    assert not process.overlap_bytes(process.readonly_ranges, base, stop)
    check_denied(child, first)
    print("區間邊界、資料上限、唯讀映射分割及子程序權限均正確。")


def check_discard(process):
    if host_mincore is None or ram_view is None:
        return
    size = 8 << 20
    base = process.mmap(0, size, 3, PRIVATE_ANONYMOUS, -1, 0)
    vector = process.mmap(0, PAGE, 3, PRIVATE_ANONYMOUS, -1, 0)
    def resident(offset, length):
        assert process.mincore(base + offset, length, vector) == 0
        return sum(process.uc.mem_read(vector, length // PAGE)) * PAGE

    original = b"X" * size
    process.uc.mem_write(base, original)
    assert resident(0, size) == size
    process.thread.context = process.uc.context_save()
    child = process.processes[process.fork(17, 0)]
    assert process.madvise(base + PAGE, size - 2 * PAGE, 4) == 0
    assert resident(0, size) == 2 * HOST_PAGE_SIZE
    assert resident(PAGE, size - 2 * PAGE) == 2 * (HOST_PAGE_SIZE - PAGE)
    assert child.uc.mem_read(base, size) == original
    expected = original[:PAGE] + bytes(size - 2 * PAGE) + original[-PAGE:]
    assert process.uc.mem_read(base, size) == expected
    process.uc.mem_write(base + HOST_PAGE_SIZE, b"Y")
    assert child.uc.mem_read(base + HOST_PAGE_SIZE, 1) == b"X"

    # 以共享映射覆蓋中間一段，跨區釋放不應改寫共享資料。
    middle = base + size // 2
    assert process.mmap(middle, HOST_PAGE_SIZE, 3, 0x31, -1, 0) == middle
    process.uc.mem_write(middle, b"shared")
    assert process.madvise(base, size, 4) == 0
    assert process.uc.mem_read(middle, 6) == b"shared"
    assert process.uc.mem_read(base + HOST_PAGE_SIZE, 1) == b"\0"
    assert process.munmap(base, size) == process.munmap(vector, PAGE) == 0
    print(f"8 MiB 私有區回收後剩 {2*HOST_PAGE_SIZE//1024} KiB，邊界、子程序與共享資料均正確。")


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
            check_ranges(process)
            check_readonly(process)
            check_discard(process)
        finally:
            process.shutdown()
    print("32 GiB 保留、部分提交、檔案覆蓋與子程序隔離測試通過。")
