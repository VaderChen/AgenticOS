"""比對原生筆畫與客體 ARM64 的 8 × 8 覆蓋遮罩及保留暫存器。"""
import argparse
import json
import random
import struct
import sys
import tarfile
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from elf_image import PAGE, map_image
from native_memory import NativeMemory

DATA = 0x59000000
MASK = DATA + 2 * PAGE
END = MASK + 128 * PAGE
GENERAL = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(19, 30)]
FLOATING = [arm.UC_ARM64_REG_D8 + i for i in range(8)]


def run(cpu, entry, size, values, *, invalid=False, operation=None):
    pitch = size + 4
    random_source = random.Random(size)
    bits = [random_source.choice((0, 0, 0, 0xffffffffffffffff, 0x80080000f)) for _ in range(pitch * pitch)]
    original = struct.pack("<Q", 0xa37d87abe155ca01) + struct.pack(f"<{len(bits)}Q", *bits)
    original += struct.pack("<Q", 0x4b9cc4ded350ea2c)
    cpu.mem_write(MASK, original)
    # 同一像素區域在兩次執行前有相同且部分填滿的遮罩。
    cpu.mem_write(DATA, struct.pack("<iiiIQi4x", -5, 11, size, 0x445566, MASK + 8, pitch))
    for idx, value in enumerate(values):
        cpu.reg_write(arm.UC_ARM64_REG_S0 + idx, struct.unpack("<I", struct.pack("<f", value))[0])
    registers = GENERAL + [arm.UC_ARM64_REG_SP] + FLOATING
    for index, register in enumerate(GENERAL + FLOATING):
        cpu.reg_write(register, 0x9abcdef0 + index)
    cpu.reg_write(arm.UC_ARM64_REG_X0, DATA)
    cpu.reg_write(arm.UC_ARM64_REG_LR, END)
    cpu.reg_write(arm.UC_ARM64_REG_SP, MASK - 16)
    before = [cpu.reg_read(r) for r in registers]
    calls = operation.calls if operation else 0
    cpu.emu_start(entry, END, count=1 if invalid and operation else 10_000_000)
    if invalid and operation:
        assert operation.calls == calls and cpu.reg_read(arm.UC_ARM64_REG_PC) == entry + 4
        assert cpu.mem_read(MASK, len(original)) == original
        return None
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == END
    assert [cpu.reg_read(r) for r in registers] == before
    if operation:
        assert operation.calls == calls + 1
    actual = bytes(cpu.mem_read(MASK, len(original)))
    assert actual[:8] == original[:8] and actual[-8:] == original[-8:]
    return actual


def verify(archive, metadata):
    with tarfile.open(archive, "r:gz") as files:
        desktop = files.extractfile("./opt/agenticos/agenticos-desktop").read()
    verify_desktop(desktop, metadata)


def verify_desktop(desktop, metadata):
    cpus = Uc(UC_ARCH_ARM64, UC_MODE_ARM), Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for cpu in cpus:
        map_image(cpu, desktop, 0x10000000, 0x40000000)
        cpu.mem_map(DATA, END - DATA, UC_PROT_READ | UC_PROT_WRITE)
        cpu.mem_map(END, PAGE, UC_PROT_EXEC)
    memory = NativeMemory()
    assert memory.install_native_subroutine(cpus[1], metadata, "icon_stroke")
    operation = memory.operations["icon_stroke"][1]
    entry = metadata["entry"]
    strokes = [(2, 12, 22, 12, 1.8), (12, 3, 12, 21, 1.8), (2, 2, 22, 22, 1.6),
               (20, 18, 2, 13, 2.7), (7, 11, 7, 11, 2.3), (-1.5, -1.5, 26, 25, 1),
               (6.25, 16.5, 8.625, 14.5, 0.75), (25, 24.5, 26, 25.75, 1.4),
               (5, 3, 5.6, 3, 1.4), (23.9, 23.9, 23.7, 23.6, 5.25)]
    sizes = (1, 12, 20, 40, 48, 56, 97)
    for size in sizes:
        for values in strokes:
            expected = run(cpus[0], entry, size, values)
            actual = run(cpus[1], entry, size, values, operation=operation)
            assert actual == expected, (size, values)
    for values in ((0, 0, 1, 1, 0), (1, 3, 1, 5, -1), (float("nan"), 0, 0, 0, 1)):
        run(cpus[1], entry, 48, values, invalid=True, operation=operation)
    print(f"{len(sizes) * len(strokes)} 組筆畫遮罩、暫存器及 3 組回退比對通過。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rootfs", type=Path)
    parser.add_argument("metadata", type=Path)
    args = parser.parse_args()
    verify(args.rootfs, json.loads(args.metadata.read_text())["iconStroke"])
