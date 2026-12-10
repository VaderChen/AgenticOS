"""比對 ARM64 原始粗體混色及主機加速的像素、圖層狀態、邊緣資料與函式返回。"""
import argparse
import json
import random
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory

RAM = 0x30000000
STOP = RAM + 0x10000
REGISTERS = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]


def run(loop, left, count, trailing, previous, bar, edges, layer, accelerate, negative_end=False):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    code = bytes.fromhex(loop["code"])
    start = loop["entry"]
    base = start & ~4095
    cpu.mem_map(base, (start + len(code) + 4095 & ~4095) - base, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(start, code)
    cpu.mem_map(RAM, 0x10000, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_map(STOP, 4096, UC_PROT_READ | UC_PROT_EXEC)
    # 只有讀取影像圖層的原始指令會改動這個全域頁面。
    words = struct.unpack(f"<{len(code) // 4}I", code)
    adr = next(i for i, w in enumerate(words) if w & 0x9f000000 == 0x90000000)
    inst = words[adr]
    displacement = ((inst >> 5 & 0x7ffff) << 2) | (inst >> 29 & 3)
    page = ((start + 4 * adr) & ~4095) + ((displacement ^ 0x100000) - 0x100000) * 4096
    cpu.mem_map(page, 4096, UC_PROT_READ | UC_PROT_WRITE)

    row, source, indices, tiles, image, stack = [RAM + i * 0x1000 for i in range(1, 7)]
    right = left + count
    rng = random.Random(437 + count)
    colors = [rng.getrandbits(32) for _ in range(right + 2)]
    if layer:
        colors[left] = 0xfe000001
    alpha = bytes((127, 255, 139, 0, 254, 1, 0, 64, 183)[i % 9] for i in range(right + 2))
    cpu.mem_write(row, struct.pack(f"<{len(colors)}I", *colors))
    cpu.mem_write(source, alpha)
    cpu.mem_write(tiles, b"\xa7" * 256)
    if edges == "active":
        cpu.mem_write(indices + (left // 8) * 2, struct.pack("<H", 1))
    cpu.mem_write(image, struct.pack("<II", 0, 0x33ddec))
    cpu.mem_write(stack, struct.pack("<12Q", STOP, *range(1, 12)))
    cpu.reg_write(arm.UC_ARM64_REG_SP, stack)
    solid = (0xff000000 if bar else 0) | 0xc5419c
    values = {0:0, 1:0, 2:solid & 0xff00ff, 3:source, 4:2 if layer else 0, 5:image, 6:1,
              7:0xffffffffffffffff if negative_end else right - int(trailing), 8:right, 9:int(bar), 10:row, 12:0xff00ff00, 13:0xff00ff,
              14:0x800080, 15:tiles - 256, 16:previous, 17:(solid >> 8) & 0xff00ff, 18:indices,
              19:int(edges == "none"), 21:solid, 25:right << 32 | left}
    for i, value in values.items():
        cpu.reg_write(REGISTERS[i], value)
    hooks = NativeMemory()
    if accelerate:
        hooks.install_glyph_row(cpu, loop, "bold_glyph_row")
    cpu.emu_start(start, STOP, count=150000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == STOP
    if accelerate:
        assert hooks.operations["bold_glyph_row"][1].calls == int(not negative_end and edges != "active" and (not layer or bar))
    saved = [cpu.reg_read(r) for r in REGISTERS[19:] + [arm.UC_ARM64_REG_SP]]
    return bytes(cpu.mem_read(RAM, 0x10000)), bytes(cpu.mem_read(page, 4096)), saved


def verify(loop):
    cases = [(0, 1, True), (1, 2, False), (7, 7, False), (8, 9, True), (13, 29, True),
             (20, 75, False)]
    tested = 0
    for left, count, trailing in cases:
        for previous in (0, 112, 255):
            for bar in (False, True):
                for edges, layer in (("none", False), ("empty", False), ("active", False), ("none", True)):
                    args = (loop, left, count, trailing, previous, bar, edges, layer)
                    assert run(*args, False) == run(*args, True), args[1:]
                    tested += 1
    args = (loop, 1, 2, False, 155, False, "none", False)
    assert run(*args, False, negative_end=True) == run(*args, True, negative_end=True)
    tested += 1
    print(f"{tested} 組粗體字列混色、裁切與回退比對通過。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path)
    verify(json.loads(parser.parse_args().metadata.read_text())["boldGlyphRow"])
