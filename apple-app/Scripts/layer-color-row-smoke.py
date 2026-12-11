"""比對已簽署 ARM64 桌面的圖層查表與 Apple 原生轉色，含客體錯誤路徑。"""

import argparse
import io
import runpy
import struct
import sys
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_READ, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


def execute(op, scene, accelerated):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    pc = op["entry"]
    code = bytes.fromhex(op["code"])
    cpu.mem_map(pc & ~4095, 8192, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(pc, code)
    base, size = 0x38000000, 0x20000
    cpu.mem_map(base, size, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(base, bytes((n * 37 + n // 7) % 256 for n in range(size)))
    n = {"短列": 15, "最小列": 16, "完整列": 4096, "超寬列": 4097}.get(scene, 189)
    row, layer, dst = base + 19, base + 0x7001, base + 0x15003
    if scene == "索引與輸出重疊":
        dst = row
    if scene == "色表與輸出重疊":
        dst = layer + 4
    bias = 0x02000000
    indices = [(i * 7) % 127 for i in range(n)]
    if scene == "重複索引":
        indices = [55] * n
    if scene == "中途缺頁":
        indices[n // 2] = size // 4 + 1
    cpu.mem_write(row, struct.pack(f"<{n}I", *((index - bias) & 0xffffffff for index in indices)))
    gp = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    simd = [getattr(arm, f"UC_ARM64_REG_Q{i}") for i in range(32)]
    for i, reg in enumerate(gp + simd):
        cpu.reg_write(reg, 0x12345000 + i)
    for i, value in {8:n, 9:dst, 10:row-7, 11:7, 15:bias, 27:layer}.items():
        cpu.reg_write(gp[i], value)
    runtime = NativeMemory()
    if accelerated:
        runtime.install_pixel_row(cpu, op, "color", "uc_aos_layer_color_row_install")
    if scene == "程式變動":
        cpu.mem_write(pc+12, struct.pack("<I", 0x4b0f016b))
    observed = []
    if scene == "記憶體觀測":
        cpu.hook_add(UC_HOOK_MEM_READ, lambda uc, access, addr, size, val, _: observed.append((addr,size)))
    error = None
    try:
        cpu.emu_start(pc, pc + len(code))
    except UcError as e:
        error = e.errno
    calls = runtime.operations["color"][1].calls if accelerated else 0
    state = tuple(cpu.reg_read(reg) for reg in (*gp, *simd, arm.UC_ARM64_REG_PC, arm.UC_ARM64_REG_NZCV))
    runtime.close(cpu, io.StringIO())
    return (state, bytes(cpu.mem_read(base,size)), error, observed), calls


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    args = parser.parse_args()
    matcher = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))["match_layer_color_rows"]
    variants = matcher(args.desktop.read_bytes())
    assert set(variants) == {"layerRGBRow", "layerRGBARow"}
    normal = ("最小列", "完整列", "不連續索引", "重複索引")
    fallback = ("短列", "超寬列", "索引與輸出重疊", "色表與輸出重疊", "記憶體觀測", "程式變動", "中途缺頁")
    for name, op in variants.items():
        for scene in normal + fallback:
            expected, _ = execute(op, scene, False)
            result, calls = execute(op, scene, True)
            assert result == expected and calls == int(scene in normal), (name, scene, calls)
            if scene == "中途缺頁":
                assert result[2] is not None
    print(f"{len(variants)*(len(normal)+len(fallback))} 組畫布、暫存器、記憶體觀測與錯誤狀態比對通過。")
