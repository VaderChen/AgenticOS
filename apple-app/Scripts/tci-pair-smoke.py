"""核對 ARM64 成對載入、儲存、正負號延伸與例外時的可見狀態。"""
import ctypes
import struct
from itertools import product

from unicorn import (
    Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ,
    UC_PROT_READ, UC_PROT_WRITE, UC_CTL_CONTEXT_MODE, UC_CTL_IO_WRITE, UC_CTL_CONTEXT_CPU,
    UC_CTL_CONTEXT_MEMORY, UC_ERR_READ_UNMAPPED, UC_ERR_WRITE_UNMAPPED, UC_ERR_WRITE_PROT,
)
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2

CODE, DATA, PAGE = 0x1000, 0x8000, 0x1000
VALUES = (0x123456789abcd001, 0xfedcba9876543210)
OLD = (0x80000013, 0x71234567)


def pair(load, mode, units, rt=0, rt2=1, rn=31, width=8, signed=False):
    opcode = (2 if width == 8 else int(signed)) << 30
    return (0x28000000 | opcode | mode << 23 | int(load) << 22 |
            (units & 127) << 15 | rt2 << 10 | rn << 5 | rt)


def check_element_aligned_stores():
    # 首位址按單一元素對齊，但不一定按整對或整批長度對齊。
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, PAGE)
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    pc = CODE
    for width, count, reverse in product((4, 8), (1, 3, 5, 8), (False, True)):
        order = list(range(count))
        if reverse:
            order.reverse()
        words = [pair(False, 2, i*2, rt=i*2, rt2=i*2+1, width=width) for i in order]
        cpu.mem_write(pc, struct.pack(f"<{count}I", *words))
        values = bytes(range(1, 2*width*count + 1))
        for i in range(2*count):
            value = int.from_bytes(values[i*width:(i+1)*width], "little")
            cpu.reg_write(UC_ARM64_REG_X0 + i, value)
        for offset in (width, PAGE - len(values) - width, PAGE - len(values)):
            expected = bytearray([0xab]) * PAGE
            cpu.mem_write(DATA, bytes(expected))
            cpu.reg_write(UC_ARM64_REG_SP, DATA + offset)
            cpu.emu_start(pc, pc + count*4)
            expected[offset:offset+len(values)] = values
            assert cpu.mem_read(DATA, PAGE) == expected, (width, count, reverse, offset)
        pc += count*4
    print("32 與 64 位元成對寫入的元素對齊、頁尾與相鄰資料通過。")


def check_pair_runs():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, PAGE)
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    values = tuple(0x1234000000000000 + i for i in range(16))
    registers = tuple(UC_ARM64_REG_X0 + i for i in range(16))
    pc = CODE
    for count, step in product((2, 5, 8), (1, -1)):
        sequence = list(range(count)) if step > 0 else list(reversed(range(count)))
        # 分別從第一、第二對進入，並在中間切換時間片。
        for load, first in product((False, True), (0, 1)):
            words = [pair(load, 2, 2 * i, rt=i*2, rt2=i*2+1) for i in sequence]
            cpu.mem_write(pc, struct.pack(f"<{count}I", *words))
            start, end = pc + first*4, pc + count*4
            for limit in (1, count - first):
                cpu.mem_write(DATA, struct.pack("<16Q", *(values if load else [0]*16)))
                for reg, value in zip(registers, values):
                    cpu.reg_write(reg, 0 if load else value)
                cpu.reg_write(UC_ARM64_REG_SP, DATA)
                cpu.emu_start(start, end, count=limit)
                executed = set(sequence[first:first+limit])
                assert cpu.reg_read(UC_ARM64_REG_PC) == start + limit*4
                actual = ([cpu.reg_read(reg) for reg in registers] if load else
                          struct.unpack("<16Q", cpu.mem_read(DATA, 128)))
                assert list(actual) == [v if i//2 in executed else 0 for i, v in enumerate(values)]
            pc = end

    # 第一對有效、第二對觸發例外時，第一對已完成，PC 指向第二對。
    for load in (True, False):
        cpu.mem_write(pc, struct.pack("<2I", pair(load, 2, 0), pair(load, 2, 2, rt=2, rt2=3)))
        addr = DATA + PAGE - 16
        cpu.reg_write(UC_ARM64_REG_SP, addr)
        cpu.mem_write(addr, struct.pack("<2Q", *OLD))
        for reg, value in zip(registers, values):
            cpu.reg_write(reg, value)
        try:
            cpu.emu_start(pc, pc+8, count=2)
        except UcError as error:
            assert error.errno == (UC_ERR_READ_UNMAPPED if load else UC_ERR_WRITE_UNMAPPED)
        else:
            raise AssertionError("第二對應觸發跨頁例外")
        assert cpu.reg_read(UC_ARM64_REG_PC) == pc+4
        assert [cpu.reg_read(reg) for reg in registers[:4]] == list(OLD if load else values[:2]) + list(values[2:4])
        assert struct.unpack("<2Q", cpu.mem_read(addr,16)) == (OLD if load else values[:2])
        pc += 8


def check_pair_run_writeback():
    # 三對先遞增儲存，再遞減還原，核對每一個可能的時間片邊界。
    for width, signed in ((4, False), (4, True), (8, False)):
        layout = "<6I" if width == 4 else "<6Q"
        values = (0x80000001, 2, 3, 4, 0xffffffff, 6)
        loaded = tuple(v | 0xffffffff00000000 if signed and v >> 31 else v for v in values)
        for base_index in (10, 31):
            base_reg = UC_ARM64_REG_SP if base_index == 31 else UC_ARM64_REG_X0 + 10
            cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
            cpu.mem_map(CODE, PAGE)
            cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
            words = [pair(False, 3 if i == 0 else 2, -6 if i == 0 else 2*i,
                          2*i, 2*i+1, base_index, width) for i in range(3)]
            words += [pair(True, 1 if i == 0 else 2, 6 if i == 0 else 2*i,
                           2*i, 2*i+1, base_index, width, signed) for i in (2, 1, 0)]
            cpu.mem_write(CODE, struct.pack("<6I", *words))
            bottom = DATA + 64
            top = bottom + width*6
            for limit in range(1, 7):
                cpu.mem_write(bottom, bytes(width*6))
                for i, value in enumerate(values):
                    cpu.reg_write(UC_ARM64_REG_X0+i, value)
                cpu.reg_write(base_reg, top)
                cpu.emu_start(CODE, CODE+24, count=limit)
                assert cpu.reg_read(UC_ARM64_REG_PC) == CODE+4*limit
                assert cpu.reg_read(base_reg) == (top if limit == 6 else bottom)
                stored = min(6, 2*limit)
                assert struct.unpack(layout, cpu.mem_read(bottom, width*6)) == values[:stored] + (0,)*(6-stored)
                restored = max(0, (limit-3)*2)
                actual = tuple(cpu.reg_read(UC_ARM64_REG_X0+i) for i in range(6))
                assert actual == values[:6-restored] + loaded[6-restored:]

            events = []
            hook = cpu.hook_add(UC_HOOK_MEM_WRITE | UC_HOOK_MEM_READ,
                                lambda _, kind, addr, size, value, user: events.append((addr, size)))
            cpu.reg_write(base_reg, top)
            cpu.emu_start(CODE, CODE+24)
            indices = (0, 1, 2, 3, 4, 5, 4, 5, 2, 3, 0, 1)
            assert events == [(bottom+i*width, width) for i in indices]
            cpu.hook_del(hook)

    # 第一對讀取改變後續的基底暫存器，第二對必須使用新位址。
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, PAGE)
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(CODE, struct.pack("<2I", pair(True, 2, 0, 2, 0, 2),
                                   pair(True, 2, 2, 4, 5, 2)))
    cpu.mem_write(DATA, struct.pack("<2Q", DATA+128, 11))
    cpu.mem_write(DATA+144, struct.pack("<2Q", 22, 33))
    cpu.reg_write(UC_ARM64_REG_X2, DATA)
    cpu.emu_start(CODE, CODE+8)
    assert tuple(cpu.reg_read(UC_ARM64_REG_X0+i) for i in (0, 2, 4, 5)) == (11, DATA+128, 22, 33)


def main():
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(CODE, PAGE)
    u.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    words = []

    def run(word):
        if word not in words:
            words.append(word)
            u.mem_write(CODE + 4 * (len(words) - 1), struct.pack("<I", word))
        pc = CODE + words.index(word) * 4
        u.emu_start(pc, pc + 4)

    for width, signed in ((4, False), (4, True), (8, False)):
        layout = "<2Q" if width == 8 else "<2I"
        mask = (1 << (width * 8)) - 1
        loaded = tuple(v | 0xffffffff00000000 if signed and v & 0x80000000 else v for v in OLD)
        for mode, units, load in product(range(4), (-3, 0, 4), (False, True)):
            if signed and (not load or mode == 0):
                continue  # LDPSW 沒有儲存或非暫存版本。
            for displacement, zero, base_register in product((0, 1, width), (False, True), (2, 31)):
                base = DATA + PAGE // 2 + displacement
                address = base if mode == 1 else base + units * width
                reg = UC_ARM64_REG_SP if base_register == 31 else UC_ARM64_REG_X2
                u.reg_write(reg, base)
                u.reg_write(UC_ARM64_REG_X0, VALUES[0])
                u.reg_write(UC_ARM64_REG_X1, VALUES[1])
                u.mem_write(address, struct.pack(layout, *OLD))
                run(pair(load, mode, units, rt2=31 if zero else 1, rn=base_register,
                         width=width, signed=signed))
                actual = struct.unpack(layout, u.mem_read(address, 2 * width))
                assert actual == (OLD if load else (VALUES[0] & mask, 0 if zero else VALUES[1] & mask))
                assert u.reg_read(UC_ARM64_REG_X0) == (loaded[0] if load else VALUES[0])
                assert u.reg_read(UC_ARM64_REG_X1) == (loaded[1] if load and not zero else VALUES[1])
                assert u.reg_read(reg) == (base + units * width if mode & 1 else base)

    address = DATA + PAGE - 8
    u.reg_write(UC_ARM64_REG_SP, address)
    u.reg_write(UC_ARM64_REG_X0, VALUES[0])
    u.reg_write(UC_ARM64_REG_X1, VALUES[1])
    try:
        run(pair(True, 1, 2))
    except UcError as exc:
        assert exc.errno == UC_ERR_READ_UNMAPPED
    else:
        raise AssertionError("跨頁讀取理應失敗")
    assert (u.reg_read(UC_ARM64_REG_X0), u.reg_read(UC_ARM64_REG_X1)) == VALUES
    assert u.reg_read(UC_ARM64_REG_SP) == address
    u.mem_map(DATA + PAGE, PAGE, UC_PROT_READ)
    try:
        run(pair(False, 1, 2))
    except UcError as exc:
        assert exc.errno == UC_ERR_WRITE_PROT
    else:
        raise AssertionError("唯讀頁寫入理應失敗")
    assert struct.unpack("<Q", u.mem_read(address, 8))[0] == VALUES[0]
    assert u.reg_read(UC_ARM64_REG_SP) == address
    events = []
    u.reg_write(UC_ARM64_REG_SP, DATA)
    hook = u.hook_add(UC_HOOK_MEM_WRITE, lambda _, kind, addr, size, value, user: events.append((addr, size)))
    run(pair(False, 2, 0))
    assert events == [(DATA, 8), (DATA + 8, 8)]
    u.hook_del(hook)
    events.clear()
    hook = u.hook_add(UC_HOOK_MEM_READ, lambda _, kind, addr, size, value, user: events.append((addr, size)))
    run(pair(True, 2, 0))
    assert events == [(DATA, 8), (DATA + 8, 8)]
    u.hook_del(hook)

    events.clear()
    io = DATA + 2 * PAGE
    u.mmio_map(io, PAGE, None, None, lambda _, offset, size, value, user: events.append((offset, size, value)), None)
    u.reg_write(UC_ARM64_REG_SP, io)
    run(pair(False, 2, 0, width=4))
    assert events == [(0, 4, VALUES[0] & 0xffffffff), (4, 4, VALUES[1] & 0xffffffff)]

    u.reg_write(UC_ARM64_REG_SP, DATA)
    u.ctl(UC_CTL_CONTEXT_MODE, UC_CTL_IO_WRITE, ctypes.c_int(UC_CTL_CONTEXT_CPU | UC_CTL_CONTEXT_MEMORY))
    snapshot = u.context_save()
    u.reg_write(UC_ARM64_REG_X0, 77)
    u.reg_write(UC_ARM64_REG_X1, 91)
    run(pair(False, 2, 0))
    assert bytes(u.mem_read(DATA, 16)) == struct.pack("<2Q", 77, 91)
    u.context_restore(snapshot)
    assert bytes(u.mem_read(DATA, 16)) == struct.pack("<2Q", *VALUES)
    print("ARM64 成對讀寫、符號延伸、回寫、跨頁例外、觀察回呼、裝置與快照測試通過。")


if __name__ == "__main__":
    main()
    check_element_aligned_stores()
    check_pair_runs()
    check_pair_run_writeback()
    print("連續成對指令的遞增、遞減、時間片、回寫、基底重疊與記憶體回呼測試通過。")
