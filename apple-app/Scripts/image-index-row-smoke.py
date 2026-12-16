"""比對發行版縮放索引迴圈與 Apple 原生實作的畫布、暫存器及旗標。"""

import argparse
import io
import runpy
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_HOOK_MEM_WRITE, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


def execute(loop, columns, offset, native, monitor=False, mutate=False):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    pc = loop["entry"]
    code = bytes.fromhex(loop["code"])
    cpu.mem_map(pc & ~4095, 8192, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(pc, code)
    base, length = 0x38000000, 65536
    cpu.mem_map(base, length, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(base, bytes((i * 13 + i // 7) % 256 for i in range(length)))
    gp = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    simd = [getattr(arm, f"UC_ARM64_REG_Q{i}") for i in range(32)]
    for i, register in enumerate(gp + simd):
        cpu.reg_write(register, 0x104e0000 + i)
    cpu.reg_write(simd[0], int.from_bytes(struct.pack("<4I", 3, 0xfffffffe, 121, 0xff000000), "little"))
    if len(code) == 40:
        source, count, dest = 5, 11, 18
    else:
        # 新版編譯器直接使用迴圈中的暫存器，分配隨桌面版本改變。
        words = struct.unpack("<8I", code)
        source, count, dest = (words[i] >> 5 & 31 for i in (0, 1, 5))
    cpu.reg_write(gp[source], base + 35)
    cpu.reg_write(gp[dest], base + 35 + offset)
    cpu.reg_write(gp[count], columns)
    runtime = NativeMemory()
    if native:
        runtime.install_pixel_row(cpu, loop, "indices", "uc_aos_image_index_row_install")
    if monitor:
        cpu.hook_add(UC_HOOK_MEM_WRITE, lambda *args: None)
    if mutate:
        # 把第一段向量加法改成減法，確認程式變動後仍沿用客體指令。
        cpu.mem_write(loop["resume"] + 12, struct.pack("<I", 0x6ea18401))
    end = pc + len(code)
    cpu.emu_start(pc, end)
    calls = runtime.operations["indices"][1].calls if native else 0
    state = tuple(cpu.reg_read(reg) for reg in (*gp, *simd, arm.UC_ARM64_REG_PC, arm.UC_ARM64_REG_NZCV))
    runtime.close(cpu, io.StringIO())
    return state, bytes(cpu.mem_read(base, length)), calls


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    args = parser.parse_args()
    matcher = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))["match_image_index_row"]
    loop = matcher(args.desktop.read_bytes())["imageIndexRow"]
    cases = [(8, 20001, False, False), (32, 20001, False, False), (2160, 20001, False, False),
             (4088, 20001, False, False), (64, 8, False, False), (64, 0, False, False),
             (64, 20001, True, False), (64, 20001, False, True)]
    for size, offset, monitor, mutate in cases:
        ref = execute(loop, size, offset, False, monitor, mutate)
        fast = execute(loop, size, offset, True, monitor, mutate)
        assert ref[:2] == fast[:2], (size, offset, monitor, mutate)
        assert fast[2] == int(size >= 32 and offset >= size * 4 and not monitor and not mutate)
    print(f"{len(cases)} 組索引重繪比對通過。")
