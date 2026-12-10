"""檢查 ARM64 TCI 的原生函式呼叫、暫存器保留與分段執行。"""

import struct

from unicorn import (Uc, UcError, UC_ARCH_ARM64, UC_ERR_READ_UNMAPPED, UC_HOOK_BLOCK, UC_HOOK_INTR, UC_HOOK_TCG_OPCODE,
                     UC_MODE_ARM, UC_TCG_OP_SUB)
from unicorn.arm64_const import (UC_ARM64_REG_FP, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_Q3,
                                 UC_ARM64_REG_SP, UC_ARM64_REG_W0, UC_ARM64_REG_X0,
                                 UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
                                 UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6)

CODE = 0x1000
DATA = 0x2000
MASK = (1 << 64) - 1
PROGRAM = struct.pack("<8I",
    0xad400400,  # ldp q0, q1, [x0]
    0x3dc00022,  # ldr q2, [x1]
    0xca040068,  # eor x8, x3, x4
    0x4e022003,  # tbl v3.16b, {v0.16b, v1.16b}, v2.16b
    0xcb040065,  # sub x5, x3, x4
    0x8b0800a6,  # add x6, x5, x8
    0x3d800043,  # str q3, [x2]
    0xd4000001,  # svc #0
)


def check(budget, left, right):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, 4096)
    cpu.mem_map(DATA, 4096)
    cpu.mem_write(CODE, PROGRAM)
    table = bytes((i * 7 + 1) % 256 for i in range(32))
    indices = bytes([31, 16, 0, 32, 9, 4, 255, 18, 1, 3, 24, 2, 27, 30, 21, 17])
    expected = bytes(table[i] if i < len(table) else 0 for i in indices)
    cpu.mem_write(DATA, table + indices)
    for reg, value in ((UC_ARM64_REG_X0, DATA), (UC_ARM64_REG_X1, DATA + 32),
                       (UC_ARM64_REG_X2, DATA + 48), (UC_ARM64_REG_X3, left),
                       (UC_ARM64_REG_X4, right)):
        cpu.reg_write(reg, value)

    operands = []
    interrupts = []

    def subtraction(_cpu, _pc, a, b, bits, tag):
        operands.append((a, b, bits, tag))

    def interrupt(engine, number, _):
        interrupts.append(number)
        engine.emu_stop()

    # TBL 會呼叫五個參數的輔助函式，減法的觀察回呼使用六個參數。
    cpu.hook_add(UC_HOOK_TCG_OPCODE, subtraction, "sub", 1, 0, UC_TCG_OP_SUB, 0)
    cpu.hook_add(UC_HOOK_INTR, interrupt)
    pc = CODE
    for _ in range(8):
        cpu.emu_start(pc, 0, count=budget)
        pc = cpu.reg_read(UC_ARM64_REG_PC)
        if interrupts:
            break
    assert interrupts == [2] and pc == CODE + len(PROGRAM)
    assert operands == [(left, right, 64, "sub")], operands
    assert cpu.mem_read(DATA + 48, 16) == expected
    assert cpu.reg_read(UC_ARM64_REG_Q3) == int.from_bytes(expected, "little")
    assert cpu.reg_read(UC_ARM64_REG_X5) == (left - right) & MASK
    assert cpu.reg_read(UC_ARM64_REG_X6) == ((left - right) + (left ^ right)) & MASK


def check_fault_resume():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    program = struct.pack("<6I",
        0x529fd561,  # mov w1, #0xfeab
        0xd2f579a2,  # mov x2, #0xabcd000000000000
        0x8b010043,  # add x3, x2, x1
        0xf9400004,  # ldr x4, [x0]
        0x8b030085,  # add x5, x4, x3
        0xf9000405,  # str x5, [x0, #8]
    )
    cpu.mem_map(CODE, 4096)
    cpu.mem_write(CODE, program)
    cpu.reg_write(UC_ARM64_REG_X0, DATA)
    end = CODE + len(program)
    try:
        cpu.emu_start(CODE, end, count=80000)
    except UcError as error:
        assert error.errno == UC_ERR_READ_UNMAPPED
    else:
        raise AssertionError("讀取未映射頁面時應回報錯誤")
    resume = cpu.reg_read(UC_ARM64_REG_PC)
    assert resume == CODE + 12
    assert cpu.reg_read(UC_ARM64_REG_X3) == 0xabcd00000000feab
    cpu.mem_map(DATA, 4096)
    cpu.mem_write(DATA, struct.pack("<Q", 42))
    cpu.emu_start(resume, end, count=80000)
    assert cpu.mem_read(DATA + 8, 8) == struct.pack("<Q", 0xabcd00000000feab + 42)


def check_register_batch():
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    # 混合整數、別名、向量與特殊暫存器，並檢查同一批次內的寫入順序。
    writes = ((UC_ARM64_REG_X0, MASK), (UC_ARM64_REG_FP, 0x34567890abcdef12),
              (UC_ARM64_REG_Q3, (MASK << 64) | 0xface), (UC_ARM64_REG_W0, 17),
              (UC_ARM64_REG_LR, 0xcd00), (UC_ARM64_REG_SP, DATA),
              (UC_ARM64_REG_X6, MASK - 45), (UC_ARM64_REG_PC, CODE))
    cpu.reg_write_batch(writes)
    registers = tuple(reg for reg, _ in writes)
    reference = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for reg, value in writes:
        reference.reg_write(reg, value)
    assert cpu.reg_read_batch(registers) == tuple(reference.reg_read(reg) for reg in registers)


def check_block_budget(observed):
    # 跨越 32 位元範圍的 PC，在區塊中途耗盡時間片後繼續執行。
    start = (1 << 32) + CODE
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(start, 4096)
    increment = 0x91000400  # add x0, x0, #1
    cpu.mem_write(start, struct.pack("<8I", *([increment] * 7), 0xd4000001))
    interrupts = []

    def interrupt(engine, number, _):
        interrupts.append(number)
        engine.emu_stop()

    cpu.hook_add(UC_HOOK_INTR, interrupt)
    blocks = []
    if observed:
        cpu.hook_add(UC_HOOK_BLOCK, lambda _cpu, pc, size, _: blocks.append((pc, size)))
    cpu.reg_write(UC_ARM64_REG_X0, 0)
    executed = 0
    for budget in (2, 1, 3, 1, 80000):
        cpu.emu_start(start + 4 * executed, 0, count=budget)
        executed += min(budget, 8 - executed)
        assert cpu.reg_read(UC_ARM64_REG_X0) == min(7, executed)
        assert cpu.reg_read(UC_ARM64_REG_PC) == start + 4 * executed
    assert interrupts == [2]
    if observed:
        assert blocks and all(start <= pc < start + 32 and
                              0 < size <= start + 32 - pc and size % 4 == 0
                              for pc, size in blocks), blocks


if __name__ == "__main__":
    for observed in (False, True):
        check_block_budget(observed)
    check_fault_resume()
    check_register_batch()
    for budget in (1, 3, 80000):
        for left, right in ((0, 1), (0xdeadbeef99887766, 0xffff111123456789)):
            check(budget, left, right)
    print("ARM64 原生函式參數、暫存器、記憶體與時間片續跑均通過。")
