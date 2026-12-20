"""核對 Apple 相容層批次讀取的區段、權限與原始介面一致。"""
from pathlib import Path
import ctypes
import weakref
import random
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import memory_regions
from unicorn import (Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE,
                     UC_CTL_CONTEXT_MODE, UC_CTL_CONTEXT_MEMORY, UC_CTL_IO_WRITE, UC_ERR_MAP,
                     UC_ERR_READ_UNMAPPED, UC_ERR_WRITE_PROT)
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1


def check_dispatch(order, pages):
    """用客體指令讀寫離散頁，核對權限、空洞和重新映射後的結果。"""
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    code = 0x10000
    uc.mem_map(code, 4096)
    # ldr w0, [x1] 及 str w0, [x1]
    uc.mem_write(code, bytes.fromhex("200040b9200000b9"))
    start = time.thread_time_ns()
    for address in pages:
        uc.mem_map(address, 4096, UC_PROT_READ | UC_PROT_WRITE)
    elapsed = time.thread_time_ns() - start
    print("建立映射", order, len(pages), "頁 CPU 時間", elapsed, "ns")

    def access(address, write=False, error=None):
        uc.reg_write(UC_ARM64_REG_X1, address)
        pc = code + 4 * write
        try:
            uc.emu_start(pc, pc + 4)
        except UcError as exc:
            if error != exc.errno:
                raise
        else:
            assert error is None, (address, error)
        return uc.reg_read(UC_ARM64_REG_X0)

    for i, address in enumerate(pages, 1):
        uc.reg_write(UC_ARM64_REG_X0, i)
        access(address, True)
    for i, address in enumerate(pages, 1):
        assert access(address) == i
    for address in pages[::127]:
        access(address + 4096, error=UC_ERR_READ_UNMAPPED)
        uc.mem_protect(address, 4096, UC_PROT_READ)
        access(address, True, UC_ERR_WRITE_PROT)
        uc.mem_unmap(address, 4096)
        access(address, error=UC_ERR_READ_UNMAPPED)
        uc.mem_map(address, 4096)
        assert access(address) == 0


def check_remap(count):
    """反覆回收不等長區段，核對新舊映射的首尾及借用頁面。"""
    engine = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    page = 4096
    writable = UC_PROT_READ | UC_PROT_WRITE
    rng = random.Random(42)
    slots = [0x100000000 + i * 128 * page for i in range(count)]
    rng.shuffle(slots)
    live = {}

    def allocate(address, turn):
        # 大小跨過引擎的 64 頁對齊邊界，並混合兩種記憶體所有權。
        size = page * (65 if rng.randrange(32) == 0 else rng.randrange(1, 7))
        backing = None
        if rng.randrange(2):
            backing = ctypes.create_string_buffer(size)
            engine.mem_map_ptr(address, size, writable, ctypes.addressof(backing))
        else:
            engine.mem_map(address, size, writable)
        tag = (address + turn).to_bytes(8, "little")
        assert engine.mem_read(address, 8) == bytes(8)
        assert engine.mem_read(address + size - 8, 8) == bytes(8)
        engine.mem_write(address, tag)
        engine.mem_write(address + size - 8, tag[::-1])
        live[address] = size, tag, backing

    for address in slots:
        allocate(address, 0)
    elapsed = 0
    for turn in range(1, 5):
        batch = slots[(turn - 1)::4]
        start = time.thread_time_ns()
        for address in batch:
            engine.mem_unmap(address, live[address][0])
            del live[address]
        for address in reversed(batch):
            allocate(address, turn)
        elapsed += time.thread_time_ns() - start
        assert len(memory_regions(engine)) == count
        for address, (size, tag, backing) in live.items():
            assert engine.mem_read(address, 8) == tag
            assert engine.mem_read(address + size - 8, 8) == tag[::-1]
            if backing is not None:
                assert backing[:8] == tag and backing[-8:] == tag[::-1]
    print("分批重建映射", count, "區段 CPU 時間", elapsed, "ns")


def check_snapshot():
    """快照後同時改寫舊頁、增加新區段，還原後不可留有失效的映射。"""
    engine = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    engine.ctl(UC_CTL_CONTEXT_MODE, UC_CTL_IO_WRITE, ctypes.c_int(UC_CTL_CONTEXT_MEMORY))
    base, extra = 0x300000, 0x600000
    engine.mem_map(base, 0x3000, UC_PROT_READ | UC_PROT_WRITE)
    original = list(engine.mem_regions())
    backing = ctypes.create_string_buffer(4096)
    for turn in range(4):
        saved = bytes([turn])
        engine.mem_write(base + 4096, saved)
        snapshot = engine.context_save()
        engine.mem_write(base + 4096, b"X")
        assert memory_regions(engine) == original
        try:
            engine.mem_map(base + 4096, 4096)
        except UcError as error:
            assert error.errno == UC_ERR_MAP
        else:
            raise AssertionError("快照內允許重疊映射")
        if turn & 1:
            engine.mem_unmap(base, 0x3000)
            assert not memory_regions(engine)
            engine.mem_map(base, 0x3000)
        if turn & 2:
            engine.mem_map_ptr(extra, 4096, UC_PROT_READ, ctypes.addressof(backing))
        else:
            engine.mem_map(extra, 0x5000)
            if turn == 1:
                engine.mem_unmap(extra, 0x5000)
        engine.context_restore(snapshot)
        assert memory_regions(engine) == original
        assert engine.mem_read(base + 4096, 1) == saved


def check_close():
    """混用自有與借用頁面，關閉一個引擎後另一個引擎仍可使用共用資料。"""
    backing = ctypes.create_string_buffer(4096)
    pointer = ctypes.addressof(backing)
    peer = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    peer.mem_map_ptr(0x10000, 4096, UC_PROT_READ, pointer)
    for count in (0, 1, 128, 512, 1024):
        for turn in range(5):
            engine = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
            engine.ctl_get_tcg_buffer_size()
            for index in range(count):
                address = 0x10000 + 8192 * index
                if index % 2:
                    engine.mem_map(address, 4096)
                else:
                    engine.mem_map_ptr(address, 4096, UC_PROT_READ | UC_PROT_WRITE, pointer)
            if count:
                engine.mem_write(0x10000, bytes([turn]))
            ref = weakref.ref(engine)
            start = time.thread_time_ns()
            del engine
            elapsed = time.thread_time_ns() - start
            assert ref() is None
            if count:
                assert peer.mem_read(0x10000, 1) == bytes([turn])
            print("釋放映射", count, "區段 CPU 時間", elapsed, "ns")


def main():
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    page = 4096
    writable = UC_PROT_READ | UC_PROT_WRITE

    def check():
        regions = memory_regions(uc)
        assert regions == list(uc.mem_regions())
        return regions

    assert not check()
    base = 0x100000000
    uc.mem_map(base, 3 * page, writable)
    before = check()
    uc.mem_protect(base + page, page, UC_PROT_READ)
    split = check()
    assert before == [(base, base + 3 * page - 1, writable)]
    assert (base + page, base + 2 * page - 1, UC_PROT_READ) in split
    uc.mem_unmap(base + page, page)
    assert len(check()) == 2
    uc.mem_map(base + page, page, 0)
    assert (base + page, base + 2 * page - 1, 0) in check()
    for i in range(512):
        uc.mem_map(0x10000 + i * page * 2, page, i % 8)
    expected = check()
    for name, collect in (("逐筆", lambda: list(uc.mem_regions())),
                          ("批次", lambda: memory_regions(uc))):
        start = time.thread_time_ns()
        for _ in range(100):
            regions = collect()
        elapsed = time.thread_time_ns() - start
        assert regions == expected
        print(name, len(regions), "區段，100 次 CPU 時間", elapsed, "ns")
    pages = [base + i * 8192 for i in range(1024)]
    check_dispatch("遞增", pages)
    check_dispatch("遞減", pages[::-1])
    random.Random(42).shuffle(pages)
    check_dispatch("混合", pages)
    for count in (128, 512, 1024):
        check_remap(count)
    check_snapshot()
    check_close()
    print("AOS_MEMORY_REGIONS_PASS")


if __name__ == "__main__":
    main()
