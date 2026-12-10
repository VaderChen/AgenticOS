"""用同一份 ARM64 字形指令比對原生混色，並驗證常數變動與資料重疊會回退。"""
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

PAGE = 4096
DATA = 0x50000000
PIXELS = DATA + 4
ALPHA = DATA + 5 * PAGE + 1
STOP = DATA + 8 * PAGE


def setup(profile, accelerated):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    pages = {}
    for block in profile["code"]:
        address = block["entry"]
        rights = UC_PROT_READ | (UC_PROT_EXEC if address == profile["entry"] else 0)
        length = len(bytes.fromhex(block["code"]))
        for index in range(address // PAGE, (address + length - 1) // PAGE + 1):
            pages[index] = pages.get(index, 0) | rights
    for index, rights in pages.items():
        cpu.mem_map(index * PAGE, PAGE, rights)
    for block in profile["code"]:
        cpu.mem_write(block["entry"], bytes.fromhex(block["code"]))
    cpu.mem_map(DATA, 8 * PAGE, UC_PROT_READ | UC_PROT_WRITE)
    hooks = NativeMemory()
    if accelerated:
        assert hooks.install_glyph_span(cpu, profile)
    return cpu, hooks


def draw(cpu, profile, pixels, alpha, solid, previous, bold, overlap=False):
    alpha_address = PIXELS + 2 if overlap else ALPHA
    initial = struct.pack(f"<{len(pixels) + 2}I", 0x226688AA, *pixels, 0x355779BB)
    cpu.mem_write(DATA, initial)
    cpu.mem_write(alpha_address, alpha)
    args = (PIXELS, alpha_address, len(pixels), solid, previous, bold)
    for number, value in enumerate(args):
        cpu.reg_write(getattr(arm, f"UC_ARM64_REG_X{number}"), value)
    cpu.reg_write(arm.UC_ARM64_REG_SP, STOP - 16)
    cpu.reg_write(arm.UC_ARM64_REG_LR, STOP)
    cpu.emu_start(profile["entry"], STOP, count=200000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == STOP
    return bytes(cpu.mem_read(DATA, len(initial)))


def verify(profile):
    reference, _ = setup(profile, False)
    native, hooks = setup(profile, True)
    stats = hooks.operations["glyph_span"][1]
    rng = random.Random(690773)
    cases = 0
    for count in (4, 8, 12, 20, 36, 80, 256, 4096):
        for high_byte in (0, 255):
            for bold in (0, 1):
                for previous in (0, 1, 127, 255):
                    pixels = [rng.getrandbits(32) for _ in range(count)]
                    solid = (high_byte << 24) | rng.getrandbits(24)
                    masks = (bytes(count), b"\xff" * count, bytes(rng.randrange(256) for _ in pixels))
                    for alpha in masks:
                        arguments = (profile, pixels, alpha, solid, previous, bold)
                        a = draw(reference, *arguments)
                        b = draw(native, *arguments)
                        assert a == b, (count, high_byte, bold, previous, alpha[:16])
                        assert a[:4] == b"\xaa\x88\x66\x22" and a[-4:] == b"\xbb\x79\x57\x35"
                        cases += 1
    assert stats.calls == cases, (stats.calls, cases)
    arguments = (profile, [0x12345678] * 12, bytes(range(1, 13)), 0xAABBCC, 64, 1)
    assert draw(reference, *arguments, overlap=True) == draw(native, *arguments, overlap=True)
    assert stats.calls == cases

    literal = next((block for block in profile["code"] if block["entry"] != profile["entry"]), None)
    if literal:
        original = bytes.fromhex(literal["code"])
        changed = bytes([original[0] ^ 1]) + original[1:]
        reference.mem_write(literal["entry"], changed)
        native.mem_write(literal["entry"], changed)
        assert draw(reference, *arguments) == draw(native, *arguments)
        assert stats.calls == cases
    print(f"{cases} 組粗體、透明度與狀態列逐像素相同，重疊與常數變動回退通過。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path, help="含 glyphSpan 的桌面加速描述檔")
    verify(json.loads(parser.parse_args().metadata.read_text())["glyphSpan"])
