"""以實際 ARM64 桌面指令核對混合圖層資料列，涵蓋回退及部分寫入。"""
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


def execute(op, scene, fast):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    pc = op["entry"]
    code = bytes.fromhex(op["code"])
    # b.hs 的目的地由已核對的條件分支解出。
    stop = pc + 20 + (((struct.unpack_from("<I", code, 20)[0] >> 5) & 0x7ffff) - 0x80000) * 4
    cpu.mem_map(stop & ~4095, 8192, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(pc, code)
    base, size = 0x38000000, 0x20000
    cpu.mem_map(base, size, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(base, bytes(range(256)) * (size // 256))
    n = {"短列": 15, "最小列": 16, "整列": 4096, "過長": 4097}.get(scene, 191)
    row, table, dest = base + 3, base + 0x6001, base + 0x10003
    tile, frame = base + 0x16000, base + 0x17000
    limit, bias = 128, 0x02000000
    if scene == "重疊":
        dest = row + 4
    if scene == "色表重疊":
        dest = table
    if scene == "寬度重疊":
        dest = tile + 8
    if scene == "欄位重疊":
        dest = frame + 40
    if scene == "色表缺頁":
        table = base + size - 16
    if scene == "目的缺頁":
        dest = base + size - 45
    if scene == "色表上限":
        limit = 0
    pixels = [((i * 7 % 128 - bias) & 0xffffffff) if i % 3 else i for i in range(n)]
    if scene == "純色":
        pixels = list(range(n))
    if scene == "末尾純色":
        pixels[-1] = 123
    cpu.mem_write(row, struct.pack(f"<{n}I", *pixels))
    cpu.mem_write(tile + 8, struct.pack("<I", n))
    cpu.mem_write(frame + 40, struct.pack("<II", limit, int(scene == "轉色")))
    gp = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    simd = [getattr(arm, f"UC_ARM64_REG_Q{i}") for i in range(32)]
    for i, reg in enumerate(gp + simd):
        cpu.reg_write(reg, 0x12345000 + i)
    for i, value in {8:int(scene == "中間起點"), 9:row, 15:bias, 19:dest, 22:tile, 24:frame, 27:table}.items():
        cpu.reg_write(gp[i], value)
    memory = NativeMemory()
    if fast:
        memory.install_pixel_row(cpu, op, "mixed", "uc_aos_mixed_layer_install")
    if scene == "指令變更":
        cpu.mem_write(pc + 32, struct.pack("<I", 0x4b0f014b))
    observed = []
    if scene == "記憶體觀測":
        cpu.hook_add(UC_HOOK_MEM_READ, lambda uc, access, addr, size, val, _: observed.append((addr, size)))
    error = None
    try:
        cpu.emu_start(pc, stop)
    except UcError as exc:
        error = exc.errno
    calls = memory.operations["mixed"][1].calls if fast else 0
    state = tuple(cpu.reg_read(r) for r in (*gp, *simd, arm.UC_ARM64_REG_PC, arm.UC_ARM64_REG_NZCV))
    memory.close(cpu, io.StringIO())
    return (state, bytes(cpu.mem_read(base, size)), error, observed), calls


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    args = parser.parse_args()
    matcher = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))["match_mixed_layer_row"]
    op = matcher(args.desktop.read_bytes())
    assert op, "桌面沒有唯一符合的混合圖層迴圈"
    direct = ("最小列", "整列", "混合", "轉色", "色表上限", "純色", "末尾純色")
    fallback = ("短列", "過長", "重疊", "色表重疊", "寬度重疊", "欄位重疊",
                "色表缺頁", "目的缺頁", "中間起點", "指令變更", "記憶體觀測")
    for scene in direct + fallback:
        expected, _ = execute(op, scene, False)
        result, calls = execute(op, scene, True)
        assert result == expected and calls == int(scene in direct), (scene, calls)
        assert (result[2] is not None) == scene.endswith("缺頁"), scene
    print(f"{len(direct + fallback)} 組混合圖層資料列測試通過")
