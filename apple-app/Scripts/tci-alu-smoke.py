"""核對 ARM64 向量取絕對值、條件選擇、位元欄位擷取與算術旗標。"""
from itertools import product
import struct

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_ERR_EXCEPTION, UC_MODE_ARM
from unicorn.arm64_const import (
    UC_ARM64_REG_NZCV, UC_ARM64_REG_PC, UC_ARM64_REG_Q0, UC_ARM64_REG_SP,
    UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
)

CODE = 0x10000
VALUES = (0, 0xffffffffffffffff, 0x8000000080000000, 0xb7a96c03296d108e)


def check_vector_absolute(cpu):
    base = CODE + 4096
    for index, (bits, wide) in enumerate(product((8, 16), (False, True))):
        address = base + index * 4
        lanes = (128 if wide else 64) // bits
        cpu.mem_write(address, struct.pack("<I", 0x0e20b800 | (wide << 30) | ((bits == 16) << 22)))
        limit = 1 << (bits - 1)
        samples = (-1, 0, -limit, limit - 1, -limit + 1, 1, 0, -1)
        code = "b" if bits == 8 else "h"
        for start in range(len(samples)):
            values = [samples[(start + lane) % len(samples)] for lane in range(lanes)]
            raw = struct.pack(f"<{lanes}{code}", *values).ljust(16, b"\xa5")
            cpu.reg_write(UC_ARM64_REG_Q0, int.from_bytes(raw, "little"))
            cpu.emu_start(address, address + 4)
            expected = struct.pack(f"<{lanes}{code.upper()}", *map(abs, values))
            assert cpu.reg_read(UC_ARM64_REG_Q0) == int.from_bytes(expected, "little"), (bits, wide, values)


def check_select(cpu):
    words = []
    checks = []
    for width in (32, 64):
        for condition in range(16):
            for dest, register in enumerate((UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2)):
                words.append((0x9a800000 if width == 64 else 0x1a800000) |
                             (2 << 16) | (condition << 12) | (1 << 5) | dest)
                checks.append((width, condition, register))
    cpu.mem_write(CODE, struct.pack(f"<{len(words)}I", *words))
    a, b = VALUES[-2:]
    for flags in range(16):
        n, z, c, v = (bool(flags & bit) for bit in (8, 4, 2, 1))
        tests = (z, not z, c, not c, n, not n, v, not v, c and not z, not c or z,
                 n == v, n != v, n == v and not z, n != v or z, True, True)
        cpu.reg_write(UC_ARM64_REG_NZCV, flags << 28)
        for index, (width, condition, register) in enumerate(checks):
            cpu.reg_write(UC_ARM64_REG_X1, a)
            cpu.reg_write(UC_ARM64_REG_X2, b)
            pc = CODE + index * 4
            cpu.emu_start(pc, pc + 4)
            expected = (a if tests[condition] else b) & ((1 << width) - 1)
            assert cpu.reg_read(register) == expected, (flags, width, condition, register)


def check_inverted_logic(cpu):
    base = CODE + 3072
    words = []
    checks = []
    for width in (32, 64):
        for combine_or in (False, True):
            for shift in (0, 1, width - 1):
                opcode = 0x0a200000 | (int(width == 64) << 31) | (int(combine_or) << 29)
                words.append(opcode | 2 << 16 | shift << 10 | 1 << 5)
                checks.append((width, combine_or, shift))
    cpu.mem_write(base, struct.pack(f"<{len(words)}I", *words))
    for a in VALUES:
        for b in VALUES:
            cpu.reg_write(UC_ARM64_REG_X1, a)
            cpu.reg_write(UC_ARM64_REG_X2, b)
            for index, (width, combine_or, shift) in enumerate(checks):
                pc = base + index * 4
                cpu.emu_start(pc, pc + 4)
                inverted = ~(b << shift)
                expected = (a | inverted) if combine_or else (a & inverted)
                assert cpu.reg_read(UC_ARM64_REG_X0) == expected & ((1 << width) - 1)


def check_addsub_flags():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, 2 * 4096)
    pc = CODE
    for width, subtract, set_flags in product((32, 64), (False, True), (False, True)):
        modulus = 1 << width
        mask = modulus - 1
        sign = modulus // 2

        def signed(value):
            return value - modulus if value & sign else value

        # 左移、邏輯右移及算術右移的兩端，以及立即數的兩種位移。
        forms = [(0x0b000000 | kind << 22 | shift << 10, kind, shift)
                 for kind, shift in product(range(3), (0, 1, width - 1))]
        forms.extend((0x11000000 | shift << 22 | 0xfff << 10, 3, shift)
                     for shift in (0, 1))
        for (bits, kind, shift), rn, rd in product(forms, (0, 31), (0, 1, 31)):
            immediate = kind == 3
            rm = 31 if rd == 1 else 1
            word = bits | ((width == 64) << 31) | (subtract << 30) | (set_flags << 29) | rn << 5 | rd
            if not immediate:
                word |= rm << 16
            # ADC X2,XZR,XZR 與 CSET W3,VS 在同一區塊或續跑時讀取旗標。
            cpu.mem_write(pc, struct.pack("<3I", word, 0x9a1f03e2, 0x1a9f77e3))
            for index, (x, y) in enumerate(product((0, 1, sign - 1, sign, mask), repeat=2)):
                left = x if width == 64 else x | (0x91234567 << 32)
                right = y if width == 64 else y | (0xe3141592 << 32)
                sp = (left ^ 0x10) & ~15
                cpu.reg_write(UC_ARM64_REG_X0, left)
                cpu.reg_write(UC_ARM64_REG_X1, right)
                cpu.reg_write(UC_ARM64_REG_SP, sp)
                cpu.reg_write(UC_ARM64_REG_NZCV, 0xb0000000)
                if immediate:
                    a, b = (sp & mask if rn == 31 else x), 0xfff << (12 * shift)
                else:
                    a, source = (0 if rn == 31 else x), (0 if rm == 31 else y)
                    b = (source << shift, source >> shift, signed(source) >> shift)[kind] & mask
                full = a - b if subtract else a + b
                result = full & mask
                carry = full >= 0 if subtract else full >= modulus
                total = signed(a) - signed(b) if subtract else signed(a) + signed(b)
                overflow = not -sign <= total < sign
                flags = (8 * bool(result & sign) + 4 * (result == 0) + 2 * carry + overflow) << 28
                if not set_flags:
                    flags, carry, overflow = 0xb0000000, True, True
                if index % 2:
                    cpu.emu_start(pc, pc + 12, count=1)
                    assert cpu.reg_read(UC_ARM64_REG_PC) == pc + 4
                    cpu.emu_start(pc + 4, pc + 12, count=3)
                else:
                    cpu.emu_start(pc, pc + 12, count=3)
                assert cpu.reg_read(UC_ARM64_REG_PC) == pc + 12
                assert cpu.reg_read(UC_ARM64_REG_NZCV) == flags, (hex(word), x, y)
                assert cpu.reg_read(UC_ARM64_REG_X0) == (result if rd == 0 else left)
                assert cpu.reg_read(UC_ARM64_REG_X1) == (result if rd == 1 else right)
                expected_sp = result if immediate and rd == 31 and not set_flags else sp
                assert cpu.reg_read(UC_ARM64_REG_SP) == expected_sp
                assert cpu.reg_read(UC_ARM64_REG_X2) == carry
                assert cpu.reg_read(UC_ARM64_REG_X3) == overflow
            pc += 12

    # 32 位元位移超出範圍、保留的暫存器位移類型及立即數編碼都應保留原例外。
    for word in (0x2b018000, 0xabc10000, 0x31800000):
        cpu.mem_write(pc, struct.pack("<I", word))
        cpu.reg_write(UC_ARM64_REG_NZCV, 0x60000000)
        try:
            cpu.emu_start(pc, pc + 4, count=1)
        except UcError as error:
            assert error.errno == UC_ERR_EXCEPTION
        else:
            raise AssertionError(hex(word))
        assert cpu.reg_read(UC_ARM64_REG_PC) == pc
        assert cpu.reg_read(UC_ARM64_REG_NZCV) == 0x60000000
        pc += 4


def check_high_program_counter():
    # 讓基本區塊起點跨過 4 GiB，分別經過 32 位元及 64 位元的 PC 常數。
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    boundary = 1 << 32
    cpu.mem_map(boundary - 4096, 8192)
    cpu.mem_write(boundary - 4, struct.pack("<3I", 0x14000001, 0x91000400, 0x91000400))
    for pc in range(boundary - 4, boundary + 8, 4):
        cpu.emu_start(pc, boundary + 8, count=1)
        assert cpu.reg_read(UC_ARM64_REG_PC) == pc + 4
    assert cpu.reg_read(UC_ARM64_REG_X0) == 2


def check_zero_branches():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, 5 * 4096)
    # 每一段的第一個跳躍橫跨頁界。刻意使用僅高 32 位元為 1 的數值區分 W 與 X。
    for index, (wide, nonzero) in enumerate(((False, False), (False, True),
                                              (True, False), (True, True))):
        branch = CODE + (index + 1) * 4096 - 8
        opcode = 0x34000000 | int(wide) << 31 | int(nonzero) << 24 | 3 << 5
        # cbz/cbnz w0/x0,+12；mov w1,#11；b +8；mov w1,#22
        cpu.mem_write(branch, struct.pack("<4I", opcode, 0x52800161, 0x14000002, 0x528002c1))
        for value in (0, 1, 1 << 32, 1 << 63, (1 << 64) - 1):
            bits = value if wide else value & 0xffffffff
            taken = (bits != 0) == nonzero
            cpu.reg_write(UC_ARM64_REG_X0, value)
            cpu.reg_write(UC_ARM64_REG_X1, 99)
            cpu.emu_start(branch, branch + 16, count=1)
            pc = cpu.reg_read(UC_ARM64_REG_PC)
            assert pc == branch + (12 if taken else 4), (wide, nonzero, value, hex(pc), hex(branch))
            assert cpu.reg_read(UC_ARM64_REG_X1) == 99
            cpu.emu_start(pc, branch + 16)
            assert cpu.reg_read(UC_ARM64_REG_X1) == (22 if taken else 11)


def check_extract(cpu):
    base = CODE + 4096
    words = []
    checks = []
    for width in (32, 64):
        for offset in range(width):
            for length in sorted({1, (width - offset + 1) // 2, width - offset}):
                for signed in (False, True):
                    opcode = 0x13000000 if signed else 0x53000000
                    if width == 64:
                        opcode |= 0x80400000
                    words.append(opcode | offset << 16 | (offset + length - 1) << 10 | 1 << 5)
                    checks.append((width, offset, length, signed))
    cpu.mem_write(base, struct.pack(f"<{len(words)}I", *words))
    for value in VALUES:
        cpu.reg_write(UC_ARM64_REG_X1, value)
        for index, (width, offset, length, signed) in enumerate(checks):
            pc = base + index * 4
            cpu.emu_start(pc, pc + 4)
            field = (value >> offset) & ((1 << length) - 1)
            if signed and field & (1 << (length - 1)):
                field -= 1 << length
            assert cpu.reg_read(UC_ARM64_REG_X0) == field & ((1 << width) - 1), (width, offset, length, signed)


if __name__ == "__main__":
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, 8192)
    check_vector_absolute(cpu)
    check_select(cpu)
    check_extract(cpu)
    check_inverted_logic(cpu)
    check_zero_branches()
    check_high_program_counter()
    check_addsub_flags()
    print("ARM64 8 位元及 16 位元向量取絕對值通過。")
    print("ARM64 條件選擇、目的暫存器重疊及帶符號、無符號位元欄位擷取、反相位元運算及零值分支續跑、加減法旗標均通過。")
