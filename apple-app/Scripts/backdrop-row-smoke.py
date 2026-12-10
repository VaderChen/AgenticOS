"""用已安裝的 ARM64 桌面比對玻璃取樣列的像素、暫存器與裁切區外的資料。"""
import argparse
import runpy
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


def execute(loop, accelerated, *, grain=True, bar=False, alpha=96, columns=81, left=7, right=73,
            alias=False, change_code=False):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    start = loop["start"]
    code = bytes.fromhex(loop["code"])
    mapped = (start & ~4095) - 4096
    cpu.mem_map(mapped, 16384, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(start, code)
    data, size = 0x38000000, 32768
    cpu.mem_map(data, size, UC_PROT_READ | UC_PROT_WRITE)
    pattern = bytes((index * 131 + index // 9) % 256 for index in range(size))
    cpu.mem_write(data, pattern)
    dest, top, bottom, stack = (data + off for off in (2048, 8192, 16384, 24576))
    cpu.mem_write(stack - 0x50, struct.pack("<Q", 0x123456))
    ids = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    for i, reg in enumerate(ids):
        cpu.reg_write(reg, (i + 37) << 36 | i + 9)
    state = {0: right, 1: left, 2: columns, 3: dest, 4: dest - 4 if alias else top, 5: bottom,
             8: int(bar), 9: alpha, 10: 0xff0000 if bar else 0, 11: 0xc2b2ae35, 14: 255-alpha,
             17: 3, 18: 0x85ebca6b * 3 & 0xffffffff, 21: 0xff00ff, 23: 0x123456,
             24: 0x85ebca6b, 25: int(grain), 26: 0x92bb18, 27: 1, 29: stack}
    for i, value in state.items():
        cpu.reg_write(ids[i], value)
    native = NativeMemory()
    if accelerated:
        native.install_pixel_row(cpu, loop, "backdrop_row", "uc_aos_backdrop_row_install")
    if change_code:
        # 變更不會執行的非模糊分支，驗證執行時仍會比對指令內容。
        cpu.mem_write(start + 0xf4, bytes.fromhex("1f2003d5"))
    branch = struct.unpack_from("<i", code, 16)[0]
    displacement = (branch >> 5) & 0x7ffff
    stop = start + 16 + ((displacement ^ 0x40000) - 0x40000) * 4
    cpu.emu_start(start + 20, stop, count=100000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == stop
    calls = native.operations["backdrop_row"][1].calls if accelerated else 0
    return (cpu.mem_read(data, size), tuple(cpu.reg_read(reg) for reg in ids + [arm.UC_ARM64_REG_NZCV])), calls


def sample_row(loop, span, refract, bar, alias, accelerated):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    start = loop["entry"]
    stop = start + 1024
    cpu.mem_map(start & ~4095, 8192, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(start, bytes.fromhex(loop["code"]))
    base, size = 0x38000000, 32768
    cpu.mem_map(base, size, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(base, bytes((i * 73 + i // 11) % 256 for i in range(size)))
    regs = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    for i, reg in enumerate(regs):
        cpu.reg_write(reg, (i + 11) << 36 | i)
    source = base + 18000
    state = {0: source + 4 if alias else base + 512, 1: source, 3: int(refract), 8: span - 1,
             9: 0, 10: int(bar), 11: 0xff00ff, 12: 0x800080, 13: span, 14: -span & 0xffffffff,
             15: 0xff0000 if bar else 0, 16: 10, 17: 0x55555556, 18: 0xfffffff5, 30: stop}
    for i, value in state.items():
        cpu.reg_write(regs[i], value)
    cpu.reg_write(arm.UC_ARM64_REG_SP, base + size - 64)
    hooks = NativeMemory()
    if accelerated:
        hooks.install_pixel_row(cpu, loop, "backdrop_samples", "uc_aos_backdrop_samples_install")
    cpu.emu_start(start, stop, count=400000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == stop
    registers = [cpu.reg_read(reg) for reg in [*regs, arm.UC_ARM64_REG_SP, arm.UC_ARM64_REG_NZCV]]
    calls = hooks.operations["backdrop_samples"][1].calls if accelerated else 0
    return (cpu.mem_read(base, size), registers), calls


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    image = parser.parse_args().desktop.read_bytes()
    matchers = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))
    loop = matchers["match_backdrop_row"](image)["backdropRow"]
    for bar in (False, True):
        for grain in (False, True):
            for alpha in (0, 32, 224, 255):
                opts = dict(bar=bar, grain=grain, alpha=alpha)
                expect, _ = execute(loop, False, **opts)
                got, calls = execute(loop, True, **opts)
                assert got == expect and calls == 1, opts
    for opts in [dict(alias=True), dict(change_code=True), dict(columns=11, right=9)]:
        expect, _ = execute(loop, False, **opts)
        assert execute(loop, True, **opts) == (expect, 0), opts
    samples = matchers["match_backdrop_samples"](image)["backdropSamples"]
    for span in (1, 7, 8, 9, 10, 11, 16, 17, 129, 4096):
        for refract in (False, True):
            for bar in (False, True):
                args = samples, span, refract, bar, False
                reference, _ = sample_row(*args, accelerated=False)
                assert sample_row(*args, accelerated=True) == (reference, int(span >= 8)), (span, refract, bar)
    args = samples, 33, True, False, True
    reference, _ = sample_row(*args, accelerated=False)
    assert sample_row(*args, accelerated=True) == (reference, 0)
    print("水平取樣 41 組像素、完整暫存器、折射和別名回退比對通過。")
    print("玻璃掃描線 19 組像素、暫存器、裁切邊界與退回路徑比對通過。")


if __name__ == "__main__":
    main()
