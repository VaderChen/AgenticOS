"""以發行版的 ARM64 指令比對四象限混色。第一個參數是 App 內的 OrbBlitter.json。"""
import argparse
import json
import random
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))

from native_memory import NativeMemory
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn.arm64_const import UC_ARM64_REG_FP, UC_ARM64_REG_X0

PAGE = 4096
DATA = 0x50000000
MASK = 0x00ff00ff


def setup(info, native):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    code = bytes.fromhex(info["code"])
    literals = (struct.pack("<2q", -32, -36), struct.pack("<4i", -4, -8, -8, -8))
    pages = {}
    records = [(info["entry"], code, UC_PROT_READ | UC_PROT_EXEC),
               (info["bar"], bytes(1), UC_PROT_READ | UC_PROT_WRITE)]
    records.extend((addr, raw, UC_PROT_READ) for addr, raw in zip(info["constants"], literals))
    for address, raw, rights in records:
        for page in range(address // PAGE, (address + len(raw) - 1) // PAGE + 1):
            pages[page] = pages.get(page, 0) | rights
    for page, rights in pages.items():
        cpu.mem_map(page * PAGE, PAGE, rights)
    for address, raw, _ in records:
        cpu.mem_write(address, raw)
    cpu.mem_map(DATA, PAGE, UC_PROT_READ | UC_PROT_WRITE)
    hooks = NativeMemory()
    if native:
        hooks.install_coverage(cpu, {"coverage_quadrants": info})
        assert "coverage_quadrants" in hooks.operations
    return cpu, hooks


def run_case(cpu, info, bar, samples, rgb, colors):
    # 刻意使用不同的預期像素與原來四象限色彩，並保留前後哨兵。
    expected_pixel = 0x78123456
    edge = DATA + 16
    row = DATA + 128
    rb = rgb & MASK
    cpu.mem_write(info["bar"], bytes([bar]))
    cpu.mem_write(DATA, struct.pack("<I", rb))
    cpu.mem_write(edge, struct.pack("<7I", 0xcafe, 0xabad, *colors, 0xbabe))
    cpu.mem_write(row, struct.pack("<I", expected_pixel))
    registers = {9: edge, 10: samples, 13: MASK, 19: 0, 23: row,
                 24: (colors[0] >> 8) & MASK, 25: (rgb >> 8) & 255, 26: colors[0] & MASK}
    for index, value in registers.items():
        cpu.reg_write(UC_ARM64_REG_X0 + index, value)
    cpu.reg_write(UC_ARM64_REG_FP, DATA + 4)
    cpu.emu_start(info["entry"], info["entry"] + len(bytes.fromhex(info["code"])))
    return struct.unpack("<7I", cpu.mem_read(edge, 28))


def main(path):
    info = json.loads(path.read_text())["coverageBlend"]["coverage_quadrants"]
    reference, _ = setup(info, False)
    actual, hooks = setup(info, True)
    rng = random.Random(96105)
    samples = [rng.getrandbits(64) for _ in range(512)]
    for shift in (0, 4, 32, 36):
        pattern = 0
        samples.append(pattern)
        for i in range(16):
            pattern |= 1 << (shift + 8 * (i // 4) + i % 4)
            samples.append(pattern)
    for bar in (0, 1):
        for mask in samples:
            color = rng.getrandbits(24)
            colors = tuple(rng.getrandbits(32) for _ in range(4))
            expected = run_case(reference, info, bar, mask, color, colors)
            observed = run_case(actual, info, bar, mask, color, colors)
            assert expected == observed, (bar, hex(mask), expected, observed)
            assert observed[:2] == (0xcafe, 0x78123456) and observed[-1] == 0xbabe
    tested = len(samples) * 2
    assert hooks.operations["coverage_quadrants"][1].calls == tested
    print(f"四象限混色通過 {tested} 組原始 ARM64 指令比對。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path, help="App 內 LinuxUserland/OrbBlitter.json 的路徑")
    main(parser.parse_args().metadata)
