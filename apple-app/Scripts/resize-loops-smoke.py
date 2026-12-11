"""核對 ARM64 視窗縮放和配置搬移的畫布、暫存器及客體錯誤。"""

import argparse
import io
import runpy
import struct
import sys
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_WRITE
from unicorn.arm64_const import UC_ARM64_REG_NZCV, UC_ARM64_REG_PC
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


BASE = 0x38000000
SIZE = 0x1a000
REGS = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
VECTORS = [getattr(arm, f"UC_ARM64_REG_Q{i}") for i in range(32)]


def pack(values):
    return struct.pack(f"<{len(values)}I", *values)


def prepare_scale(cpu, scene):
    row, columns, masks, out = (BASE + n for n in (0x1003, 0x6003, 0x9003, 0xb003))
    count = 12 if scene == "short" else 80
    step = -4 if scene == "stretch" else 4
    table = [0] * 4 + [0, 0xffffffff, 0xffffffff, 0xffffffff] + [0, 0, 0xffffffff, 0xffffffff] + [0, 0, 0, 0xffffffff]
    if scene == "other_masks":
        table[5] ^= 1
    cpu.mem_write(masks, pack(table))
    for group in range(count):
        col, cut = 8 + group * 4, 4
        if scene in ("stretch", "shrink", "other_masks"):
            col = 4 + (group * (15 if step < 0 else 17)) // 4
            cut = group % 5
        if scene == "early_alternate" and group < 5:
            cut = 2
        if scene == "read_error" and group == count // 2:
            col = SIZE // 4
        cpu.mem_write(columns + group * 16, pack((col, cut)))
    if scene == "overlap":
        out = row + 100
    return {1: 12 + count * 4, 10: row, 12: 12, 13: columns + 4,
            14: out, 21: step & ((1 << 64) - 1), 22: masks}


def prepare_copy(scene):
    src, dst = BASE + 341, BASE + 0xe017
    size = 32009
    if scene == "short":
        size = 13
    if scene == "overlap":
        dst = src + 2
    if scene == "read_error":
        src = BASE + SIZE - 55
    return {0: dst, 8: size, 26: src}


def execute(op, kind, scene, accelerated):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    pc = op["entry"]
    code = bytes.fromhex(op["code"])
    cpu.mem_map(pc & ~4095, 8192, 5)
    cpu.mem_write(pc, code)
    cpu.mem_map(BASE, SIZE, 3)
    cpu.mem_write(BASE, bytes((i * 37 + i // 11) % 256 for i in range(SIZE)))
    registers = prepare_scale(cpu, scene) if kind == "scale" else prepare_copy(scene)
    for i, reg in enumerate(REGS + VECTORS):
        cpu.reg_write(reg, 0xdf001234 + i)
    for i, value in registers.items():
        cpu.reg_write(REGS[i], value)
    bridge = NativeMemory()
    if accelerated:
        install_symbol = "uc_aos_scale_rgb_row_install" if kind == "scale" else "uc_aos_realloc_copy_install"
        bridge.install_pixel_row(cpu, op, kind, install_symbol)
    events = []
    if scene == "observe":
        cpu.hook_add(UC_HOOK_MEM_WRITE, lambda uc, access, addr, length, val, _: events.append((addr, length, val)))
    if scene == "changed_code":
        # 保持相同迴圈控制，只改資料指令，確認謹慎退回客體路徑。
        offset, instruction = (4, 0x6f0377e0) if kind == "scale" else (8, 0x38aa692b)
        cpu.mem_write(pc + offset, pack((instruction,)))
    error = None
    try:
        cpu.emu_start(pc, pc + len(code))
    except UcError as failure:
        error = failure.errno
    calls = bridge.operations[kind][1].calls if accelerated else 0
    state = tuple(cpu.reg_read(reg) for reg in (*REGS, *VECTORS, UC_ARM64_REG_NZCV, UC_ARM64_REG_PC))
    bridge.close(cpu, io.StringIO())
    return (bytes(cpu.mem_read(BASE, SIZE)), state, error, events), calls


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    args = parser.parse_args()
    match = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))["match_resize_loops"]
    operations = match(args.desktop.read_bytes())
    checks = 0
    for name, kind, normal, alternate in (
        ("scaleRGBRow", "scale", ("shrink", "stretch", "no_alternate", "short"),
         ("overlap", "other_masks", "read_error", "early_alternate", "observe", "changed_code")),
        ("reallocCopy", "copy", ("large",), ("short", "overlap", "read_error", "observe", "changed_code"))
    ):
        for scene in normal + alternate:
            expected, _ = execute(operations[name], kind, scene, False)
            actual, calls = execute(operations[name], kind, scene, True)
            assert actual == expected, (kind, scene)
            assert calls == int(scene in normal), (kind, scene, calls)
            if scene == "read_error":
                assert actual[2] is not None
            checks += 1
    print(f"{checks} 組畫布、暫存器、寫入觀測和缺頁行為比對通過。")
