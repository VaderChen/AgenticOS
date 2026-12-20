"""傳入 ARM64 libc.so.6，對照原始函式和 Apple CPU 的搬移、比對與填值結果。"""
import io
import sys
from pathlib import Path

from unicorn import (Uc, UcError, UC_ERR_WRITE_PROT, UC_ERR_READ_PROT, UC_ARCH_ARM64,
                     UC_HOOK_MEM_READ, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE)
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory

image = Path(sys.argv[1]).read_bytes()
base, source, dest = 0x40000000, 0x20000000, 0x30000000
rw = UC_PROT_READ | UC_PROT_WRITE
cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
cpu.mem_map(base, (len(image) + 4095) & ~4095, UC_PROT_READ | UC_PROT_EXEC)
cpu.mem_write(base, image)
cpu.mem_map(source, 16384, rw)
cpu.mem_map(dest, 8192, rw)
cpu.mem_map(dest + 8192, 8192, rw)
cpu.mem_write(source, bytes(range(256)) * 64)
hooks = NativeMemory()
hooks.map_library(cpu, base, image)
assert set(hooks.library_bulk) == {"memcpy", "memset", "memcmp"}
entries = hooks.library_bulk.copy()
hooks.close(cpu, io.StringIO())
modified = bytearray(image)
for info in entries.values():
    modified[info["entry"] - base + 24] ^= 1
hooks.map_library(cpu, base, modified)
assert not hooks.operations


def run(name, size, offset, value):
    cpu.mem_write(dest, b"\xaa" * 16384)
    for reg, data in [(UC_ARM64_REG_X0, dest + offset), (UC_ARM64_REG_X1, value),
                      (UC_ARM64_REG_X2, size), (UC_ARM64_REG_LR, base)]:
        cpu.reg_write(reg, data)
    cpu.emu_start(entries[name]["entry"], base, count=100000)
    assert cpu.reg_read(UC_ARM64_REG_PC) == base
    assert cpu.reg_read(UC_ARM64_REG_X0) == dest + offset
    return cpu.mem_read(dest, 16384)


cases = [(name, n, off, value) for name, value in
         [("memcpy", source + 3), ("memset", 0), ("memset", 0x181)]
         for n, off in [(255, 5), (256, 9), (4087, 37), (1024, 7920)]]
cases.append(("memcpy", 512, 0, dest + 32))
expected = [run(*case) for case in cases]


def compare(size, offset, different, reverse, *, prepare=True):
    left, right = dest + offset, source + 3
    if prepare:
        cpu.mem_write(left, bytes(cpu.mem_read(right, size)))
    if different is not None:
        cpu.mem_write(left + different, bytes([cpu.mem_read(right + different, 1)[0] ^ 0xff]))
    if reverse:
        left, right = right, left
    for reg, data in [(UC_ARM64_REG_X0, left), (UC_ARM64_REG_X1, right),
                      (UC_ARM64_REG_X2, size), (UC_ARM64_REG_LR, base)]:
        cpu.reg_write(reg, data)
    cpu.emu_start(entries["memcmp"]["entry"], base, count=100000)
    assert cpu.reg_read(UC_ARM64_REG_PC) == base
    return cpu.reg_read(UC_ARM64_REG_X0)


comparisons = [(size, offset, different, reverse)
               for size, offset in ((159, 11), (160, 1), (161, 0), (256, 9), (4097, 3), (513, 8050))
               for different in (None, 0, 15, 16, 31, 32, 73, size-1)
               for reverse in (False, True)]
results = [compare(*case) for case in comparisons]
cpu.ctl_flush_tb()
hooks.install(cpu, entries, library=True)
op = hooks.operations["memcmp"][1]
for case, reference in zip(comparisons, results):
    size, offset, different, _ = case
    before = op.calls
    assert compare(*case) == reference, case
    fast = size >= 160 and offset + size <= 8192 and (different is None or different >= 16)
    assert op.calls - before == int(fast), (case, op.calls, before)
# 記憶體追蹤應能觀察到尾端讀取。跨入禁止讀取的區段也必須報錯。
events = []
watch = cpu.hook_add(UC_HOOK_MEM_READ, lambda _, kind, addr, size, value, user: events.append(addr + size))
cpu.ctl_flush_tb()
before = op.calls
assert compare(512, 0, None, False) == 0 and op.calls == before
assert dest + 512 in events
cpu.hook_del(watch)
cpu.ctl_flush_tb()
assert compare(512, 7952, None, False) == 0
cpu.mem_protect(dest + 8192, 8192, UC_PROT_WRITE)
try:
    compare(512, 7952, None, False, prepare=False)
except UcError as error:
    assert error.errno == UC_ERR_READ_PROT
else:
    raise AssertionError("禁止讀取的區段不可交由原生比對")
finally:
    cpu.mem_protect(dest + 8192, 8192, rw)
addr = entries["memcmp"]["entry"]
cpu.mem_write(addr, bytes.fromhex("e80308aa"))
cpu.ctl_flush_tb()
before = op.calls
assert compare(512, 1, None, False) == 0 and op.calls == before
for case, reference in zip(cases, expected):
    name, size, offset, value = case
    op = hooks.operations[name][1]
    before = op.calls
    assert run(*case) == reference
    assert op.calls - before == int(size >= 256 and offset + size <= 8192 and value < dest), (case, op.calls, before)
# 修改已比對函式的第一個 NOP 為 MOV X8,X8，語意相同但應改走逐指令執行。
addr = entries["memcpy"]["entry"]
cpu.mem_write(addr, bytes.fromhex("e80308aa"))
cpu.ctl_flush_tb()
op = hooks.operations["memcpy"][1]
before = op.calls
assert run(*cases[1]) == expected[1] and op.calls == before
cpu.mem_protect(dest, 8192, UC_PROT_READ)
try:
    run("memset", 1024, 0, 42)
except UcError as error:
    assert error.errno == UC_ERR_WRITE_PROT
else:
    raise AssertionError("唯讀頁不應允許寫入")
hooks.close(cpu, io.StringIO())
print("AOS_LIBC_BULK_PASS")
