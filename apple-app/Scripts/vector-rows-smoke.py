"""用相同的 ARM64 迴圈比對主機填色與逐指令執行的像素、暫存器和條件旗標。"""
import argparse
import json
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory

RAM = 0x30000000
SIZE = 32 * 4096
REGISTERS = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
OBSERVED = REGISTERS + [arm.UC_ARM64_REG_SP, arm.UC_ARM64_REG_Q0, arm.UC_ARM64_REG_PC, arm.UC_ARM64_REG_NZCV]


def run(loop, columns, rows, padding, *, accelerate, split=False, mixed=False, disabled=False):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    start = loop["entry"]
    code = bytes.fromhex(loop["code"])
    branch = struct.unpack_from("<I", code, 20)[0]
    offset = (branch >> 5) & 0x7ffff
    stop = start + 20 + ((offset ^ 0x40000) - 0x40000) * 4
    base = min(start, stop) & ~4095
    end = (max(start + len(code), stop + 4) + 4095) & ~4095
    cpu.mem_map(base, end - base, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(start, code)
    ranges = [(0, 4096), (4096, SIZE - 4096)] if split else [(0, SIZE)]
    for address, length in ranges:
        cpu.mem_map(RAM + address, length, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(RAM, b"\xd5" * SIZE)
    row = RAM + 128
    stride = columns * 4 + padding
    color = 0xa529fac3
    for i, register in enumerate(REGISTERS):
        cpu.reg_write(register, 0x9100 + i)
    for i, value in {8:columns - 1, 9:color, 10:7 + rows - 1, 11:row, 12:stride,
                     13:columns & ~7, 14:7, 15:row + 16, 16:columns, 19:0xffffffff if disabled else columns // 2}.items():
        cpu.reg_write(REGISTERS[i], value)
    vector = color * 0x1000000010000000100000001
    cpu.reg_write(arm.UC_ARM64_REG_Q0, vector ^ int(mixed))
    cpu.reg_write(arm.UC_ARM64_REG_NZCV, 0x90000000)
    hooks = NativeMemory()
    if accelerate:
        hooks.install_rectangle(cpu, loop, "vector_rows")
    cpu.emu_start(start, stop, count=400000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == stop
    actual = bytes(cpu.mem_read(RAM, SIZE))
    expected = bytearray(b"\xd5" * SIZE)
    if not disabled:
        for y in range(rows):
            begin = row - RAM + y * stride
            vector_pixels = (columns & ~7) if columns >= 9 else 0
            expected[begin:begin + columns * 4] = (vector ^ int(mixed)).to_bytes(16, "little") * (vector_pixels // 4) + struct.pack("<I", color) * (columns - vector_pixels)
    assert actual == expected
    if accelerate:
        operation = hooks.operations["vector_rows"][1]
        used = rows > 1 and columns >= 9 and not (disabled or split or mixed)
        assert operation.calls == int(used)
        assert operation.bytes == (columns * (rows - 1) * 4 if used else 0)
    return actual, tuple(cpu.reg_read(reg) for reg in OBSERVED)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path)
    loops = json.loads(parser.parse_args().metadata.read_text())["vectorRows"]
    cases = [(9, 2, 0, {}), (17, 10, 16, {}), (255, 77, 28, {}), (1025, 10, 0, {}),
             (127, 1, 4, {}), (5, 15, 0, {}), (95, 19, 8, {"split": True}),
             (17, 31, 4, {"mixed": True}), (31, 11, 0, {"disabled": True})]
    for loop in loops:
        for columns, rows, padding, options in cases:
            args = (loop, columns, rows, padding)
            assert run(*args, accelerate=False, **options) == run(*args, accelerate=True, **options)
    print(f"{len(loops) * len(cases)} 組 ARM64 填色與回退比對通過。")


if __name__ == "__main__":
    main()
