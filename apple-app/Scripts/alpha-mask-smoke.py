"""使用客體的 ARM64 指令核對原生遮罩混色、列間距與重疊回退。"""
import argparse
import json
import random
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory

PAGE = 4096
DATA = 0x50000000
STOP = DATA + PAGE * 8


def setup(profile, native):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    code = bytes.fromhex(profile["code"][0]["code"])
    entry = profile["entry"]
    base = entry // PAGE * PAGE
    cpu.mem_map(base, ((entry - base + len(code) + PAGE - 1) // PAGE) * PAGE, UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(entry, code)
    cpu.mem_map(DATA, PAGE * 8, UC_PROT_READ | UC_PROT_WRITE)
    hooks = NativeMemory()
    if native:
        hooks.install_native_subroutine(cpu, profile, "alpha_mask")
    return cpu, hooks


def draw(cpu, entry, initial, args):
    cpu.mem_write(DATA, initial)
    for index, value in enumerate(args):
        cpu.reg_write(getattr(arm, f"UC_ARM64_REG_X{index}"), value)
    cpu.reg_write(arm.UC_ARM64_REG_SP, STOP - 16)
    cpu.reg_write(arm.UC_ARM64_REG_LR, STOP)
    cpu.emu_start(entry, STOP, count=1000000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == STOP
    return bytes(cpu.mem_read(DATA, len(initial)))


def verify(profile):
    reference, _ = setup(profile, False)
    native, hooks = setup(profile, True)
    stats = hooks.operations["alpha_mask"][1]
    rng = random.Random(9318)
    count = 0
    initial = bytearray(rng.getrandbits(8) for _ in range(PAGE * 4))
    alpha_offset = PAGE * 2 + 1
    for width in (1, 3, 4, 7, 8, 9, 22, 44):
        for height in (1, 2, 17):
            for padding in (0, 5):
                pitch = width + padding
                for high in (0, 255):
                    args = (DATA + 4, DATA + alpha_offset, width, height,
                            width + padding + 3, pitch, (high << 24) | rng.getrandbits(24))
                    for mask in (bytes(pitch * height), b"\xff" * (pitch * height),
                                 bytes(rng.getrandbits(8) for _ in range(pitch * height))):
                        initial[alpha_offset:alpha_offset + len(mask)] = mask
                        results = [draw(cpu, profile["entry"], bytes(initial), args) for cpu in (reference, native)]
                        assert results[0] == results[1], (width, height, padding, high)
                        count += 1
    assert stats.calls == count
    for alpha, solid in ((DATA + 6, 0xff125392), (DATA + alpha_offset, 0x14125392)):
        args = (DATA + 4, alpha, 12, 5, 17, 12, solid)
        assert draw(reference, profile["entry"], bytes(initial), args) == draw(native, profile["entry"], bytes(initial), args)
        assert stats.calls == count
    print(f"{count} 組矩形混色與 ARM64 參考一致，資料重疊及非標準 alpha 均回退。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path)
    verify(json.loads(parser.parse_args().metadata.read_text())["alphaMask"])
