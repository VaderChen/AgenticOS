"""以 Linux ARM64 的一般讀寫指令核對資料頁、權限切換、裝置與快照。"""

import ctypes
import struct

from unicorn import (Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE,
                     UC_HOOK_MEM_WRITE, UC_ERR_WRITE_PROT, UC_ERR_READ_PROT, UC_CTL_CONTEXT_MODE, UC_CTL_CONTEXT_CPU,
                     UC_CTL_CONTEXT_MEMORY, UC_CTL_IO_WRITE)
from unicorn.arm64_const import (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_CPU_ARM64_A53, UC_CPU_ARM64_A57,
                                 UC_CPU_ARM64_A72, UC_CPU_ARM64_MAX)
from unicorn.unicorn_py3.unicorn import uclib


PAGE = 4096
CODE = 0x10000
DATA = 0x30000
WRITE_SIZES = (1, 2, 4, 8)


def store(cpu, width, address, value):
    pc = CODE + 4 * WRITE_SIZES.index(width)
    cpu.reg_write(UC_ARM64_REG_X0, address)
    cpu.reg_write(UC_ARM64_REG_X1, value)
    cpu.emu_start(pc, pc + 4)


def check_read_permissions():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, PAGE)
    cpu.mem_write(CODE, struct.pack("<2I", 0xf9400001, 0xf9000001))  # ldr x1,[x0]、str x1,[x0]
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    cpu.reg_write(UC_ARM64_REG_X0, DATA)
    for permissions, write_first in ((UC_PROT_WRITE, False), (UC_PROT_WRITE, True), (0, False)):
        cpu.emu_start(CODE, CODE+4)
        cpu.mem_protect(DATA, PAGE, permissions)
        if write_first:
            cpu.reg_write(UC_ARM64_REG_X1, 73)
            cpu.emu_start(CODE+4, CODE+8)
        for _ in range(2):
            try:
                cpu.emu_start(CODE, CODE+4)
            except UcError as error:
                assert error.errno == UC_ERR_READ_PROT
            else:
                raise AssertionError("撤銷讀取權限後仍能讀取資料")
        cpu.mem_protect(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
        cpu.emu_start(CODE, CODE+4)
        if write_first:
            assert cpu.reg_read(UC_ARM64_REG_X1) == 73


def check_native_view(model):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.ctl_set_cpu_model(model)
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    view = uclib.uc_aos_ram_view
    view.argtypes = (ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint)
    view.restype = ctypes.c_void_p

    def writable():
        return bool(view(cpu._uch, DATA, 4, UC_PROT_WRITE))

    # SCTLR_EL1 的 M 與 A 位元分別控制位址轉譯及對齊檢查。
    control = (3, 0, 1, 0, 0)
    base = cpu.cpr_read(*control) & ~3
    cpu.cpr_write(*control, base)
    saved = cpu.context_save()
    for flags in (0, 1, 2, 3):
        cpu.cpr_write(*control, base | flags)
        assert cpu.cpr_read(*control) & 3 == flags
        assert writable() == (flags == 0)
    cpu.context_restore(saved)
    assert writable()
    # 由客體指令寫入 SCTLR_EL1，再從客體外讀取同一份 CPU 狀態。
    cpu.mem_map(CODE, PAGE)
    cpu.mem_write(CODE, struct.pack("<I", 0xd5181000))  # msr sctlr_el1, x0
    for flags in (2, 0):
        cpu.reg_write(UC_ARM64_REG_X0, base | flags)
        cpu.emu_start(CODE, CODE + 4)
        assert cpu.cpr_read(*control) & 3 == flags
        assert writable() == (flags == 0)
    hook = cpu.hook_add(UC_HOOK_MEM_WRITE, lambda *args: None)
    assert not writable()
    cpu.hook_del(hook)
    assert writable()
    cpu.mem_protect(DATA, PAGE, UC_PROT_READ)
    assert not writable()
    cpu.mem_unmap(DATA, PAGE)
    assert not writable()


def main():
    check_read_permissions()
    for model in (UC_CPU_ARM64_A53, UC_CPU_ARM64_A57, UC_CPU_ARM64_A72, UC_CPU_ARM64_MAX):
        check_native_view(model)
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, PAGE)
    # strb w1,[x0]、strh w1,[x0]、str w1,[x0]、str x1,[x0]
    cpu.mem_write(CODE, struct.pack("<4I", 0x39000001, 0x79000001, 0xb9000001, 0xf9000001))
    cpu.mem_map(DATA, 2 * PAGE, UC_PROT_READ | UC_PROT_WRITE)

    for width in WRITE_SIZES:
        expected = bytes.fromhex("92 aa db ce fa 21 43 65")[:width]
        for offset in (40, 43, PAGE - 1):
            store(cpu, width, DATA + offset, int.from_bytes(expected, "little"))
            assert cpu.mem_read(DATA + offset, width) == expected

    events = []
    hook = cpu.hook_add(UC_HOOK_MEM_WRITE, lambda _, access, addr, size, value, tag:
                        events.append((addr, size, value)), None, DATA, DATA + PAGE - 1)
    store(cpu, 4, DATA, 901)
    assert events == [(DATA, 4, 901)]
    cpu.hook_del(hook)
    store(cpu, 4, DATA, 902)
    assert len(events) == 1 and cpu.mem_read(DATA, 4) == struct.pack("<I", 902)

    # 同一頁依序用於唯讀資料、裝置暫存器與新的可寫資料。
    cpu.mem_protect(DATA, PAGE, UC_PROT_READ)
    try:
        store(cpu, 4, DATA, 903)
    except UcError as error:
        assert error.errno == UC_ERR_WRITE_PROT
    else:
        raise AssertionError("唯讀資料頁接受了寫入")
    assert cpu.mem_read(DATA, 4) == struct.pack("<I", 902)
    cpu.mem_unmap(DATA, PAGE)
    cpu.mmio_map(DATA, PAGE, None, None, lambda _, offset, size, value, tag:
                 events.append((offset, size, value)), None)
    store(cpu, 4, DATA + 12, 904)
    assert events == [(DATA, 4, 901), (12, 4, 904)]
    cpu.mem_unmap(DATA, PAGE)
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    store(cpu, 4, DATA, 905)

    cpu.ctl(UC_CTL_CONTEXT_MODE, UC_CTL_IO_WRITE, ctypes.c_int(UC_CTL_CONTEXT_CPU | UC_CTL_CONTEXT_MEMORY))
    snapshot = cpu.context_save()
    store(cpu, 4, DATA, 906)
    assert cpu.mem_read(DATA, 4) == struct.pack("<I", 906)
    cpu.context_restore(snapshot)
    assert cpu.mem_read(DATA, 4) == struct.pack("<I", 905)
    print("ARM64 資料頁讀寫、跨頁、權限、MMIO、觀察回呼與快照還原均通過。")


if __name__ == "__main__":
    main()
