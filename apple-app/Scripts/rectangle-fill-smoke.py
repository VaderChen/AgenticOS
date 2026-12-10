"""以 ARM64 桌面 ELF 比對不同顏色暫存器的原生與逐指令填色結果。"""
import argparse
import runpy
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


def render(loop, left, right, pitch, rows, mixed, accelerate):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    code = bytes.fromhex(loop["code"])
    page = loop["start"] & ~4095
    cpu.mem_map(page, 8192, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(loop["start"], code)

    base, size = 0x28000000, 128 * 1024
    width_page = base + size
    cpu.mem_map(base, size, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(base, b"\x5d" * size)
    cpu.mem_map(width_page, 16384, UC_PROT_READ)
    cpu.mem_write(width_page + loop["widthOffset"], struct.pack("<I", pitch))

    color = 0x1853aabc
    registers = {8: 1, 9: base + 256, 10: rows + 1, 11: right, 12: pitch * 4,
                 13: base + 272, 14: width_page, 19: right, 22: left & 0xffffffff,
                 loop.get("colorRegister", 21): color}
    for index, value in registers.items():
        cpu.reg_write(getattr(arm, f"UC_ARM64_REG_X{index}"), value)
    lanes = int.from_bytes(struct.pack("<4I", *([color] * 4)), "little")
    cpu.reg_write(arm.UC_ARM64_REG_Q0, lanes ^ int(mixed))

    native = NativeMemory()
    if accelerate:
        native.install_rectangle(cpu, loop)
    cpu.emu_start(loop["entry"], loop["resume"], count=500_000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == loop["resume"]
    calls = native.operations["rectangle_fill"][1].calls if accelerate else 0
    return cpu.mem_read(base, size), calls


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path, help="發行套件內的 ARM64 agenticos-desktop")
    image = bytearray(parser.parse_args().desktop.read_bytes())
    matcher = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))["match_rectangle"]
    loop = matcher(image)["rectangleFill"]
    offset = image.index(bytes.fromhex(loop["code"]))
    duplicate, store = offset + 2 * 4, offset + 41 * 4
    duplicate_op = struct.unpack_from("<I", image, duplicate)[0] & ~(31 << 5)
    store_op = struct.unpack_from("<I", image, store)[0] & ~31

    for register in (21, 23, 27):
        struct.pack_into("<I", image, duplicate, duplicate_op | (register << 5))
        struct.pack_into("<I", image, store, store_op | register)
        loop = matcher(image)["rectangleFill"]
        assert loop.get("colorRegister", 21) == register
        # 涵蓋負座標、非整列、列尾餘數，以及須交回客體的小區域與異色向量。
        for case, expected in [((3, 54, 65, 52, False), 1), ((-3, 52, 61, 40, False), 1),
                               ((0, 64, 64, 55, False), 1), ((8, 12, 32, 2, False), 0),
                               ((2, 65, 80, 40, True), 0)]:
            reference, _ = render(loop, *case, accelerate=False)
            actual, calls = render(loop, *case, accelerate=True)
            assert (actual, calls) == (reference, expected), (register, case, calls)

    struct.pack_into("<I", image, store, store_op | 23)
    assert "rectangleFill" not in matcher(image)
    print("三種暫存器配置的像素與保護區均相符，異色與不符的指令組合已驗證。")


if __name__ == "__main__":
    main()
