"""交錯使用 ARM64 的 31 個整數暫存器，比對首次轉譯和重用區塊的結果。"""
import struct
import time

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn import arm64_const as arm


def measure(blocks, width):
    start = 0x10000
    registers = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    expected = [0xffffffffffffffff - i for i in range(31)]
    code = bytearray()
    operations = []
    for block in range(blocks):
        for offset in range(width):
            dst = (block * 7 + offset * 13) % 31
            src = (dst + offset % 4) % 31
            delta = (block * 23 + offset) % 4096
            operations.append((dst, src, delta))
            code.extend(struct.pack("<I", 0x91000000 | delta << 10 | src << 5 | dst))
        # 跳過一條未定義指令，強制產生獨立的區塊。
        code.extend(struct.pack("<II", 0x14000002, 0))
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(start, (len(code) + 4096) & ~4095)
    cpu.mem_write(start, bytes(code))
    for reg, value in zip(registers, expected):
        cpu.reg_write(reg, value)
    times = []
    for _ in range(3):
        before = time.thread_time_ns()
        cpu.emu_start(start, start + len(code), count=blocks * (width + 1) + 1)
        times.append(time.thread_time_ns() - before)
        for dst, src, delta in operations:
            expected[dst] = (expected[src] + delta) & 0xffffffffffffffff
        assert [cpu.reg_read(reg) for reg in registers] == expected
    print("整數區塊", blocks, "每區加法", width, "首次與後兩輪 CPU 奈秒", *times)


if __name__ == "__main__":
    for _ in range(5):
        measure(8192, 2)
        measure(2048, 31)
