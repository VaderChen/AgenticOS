"""比對 ARM64 原始反鋸齒與原生入口的像素及逐圖磚紀錄。"""
import argparse
import hashlib
import json
import random
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from elf_image import PAGE, map_image
from native_memory import NativeMemory

INDEX = 0x58000000
TILES, EDGES, DISPLAY, STACK, PIXELS = (INDEX + i * PAGE for i in range(1, 6))
STOP = PIXELS + 8 * PAGE
X, Y, TX, TY, WIDTH, HEIGHT, STATUS, STRIDE = 23, 10, -3, 5, 64, 64, 28, 80


def prepare(cpu, profile, bar, rgb, seed, variant):
    entry = profile["coverageEntry"]
    edge = profile["coverageTail"]["addresses"]
    tile = profile["edgeSlot"]["addresses"]
    cpu.mem_write(INDEX, bytes(PAGE))
    cpu.mem_write(TILES, bytes(PAGE))
    cpu.mem_write(EDGES, b"\x62" * PAGE)
    values = {"tx": TX, "ty": TY, "width": WIDTH, "height": HEIGHT, "cw": 28,
              "cx": 10, "cy": 8, "ch": 22, "canvas": PIXELS, "display": DISPLAY,
              "layerCount": 4 if variant == "layer" else 0}
    for key, value in values.items():
        fmt = "<Q" if key in ("canvas", "display") else "<i"
        cpu.mem_write(entry["layout"] + entry["offsets"][key], struct.pack(fmt, value))
    cpu.mem_write(DISPLAY + 16, struct.pack("<IB", STRIDE, rgb))
    cpu.mem_write(entry["barHeight"], struct.pack("<I", STATUS))
    cpu.mem_write(edge["bar"], bytes([bar]))
    for key, value in (("index", INDEX), ("tiles", TILES), ("edges", EDGES)):
        cpu.mem_write(edge[key], struct.pack("<Q", value))
    for key, value in (("columns", 8), ("slots", 128), ("count", 2), ("capacity", 2 if variant == "full" else 8)):
        cpu.mem_write(edge[key], struct.pack("<I", value))
    for key, value in (("count", 1), ("capacity", 8)):
        cpu.mem_write(tile[key], struct.pack("<I", value))

    edge_y = Y if bar else Y + STATUS
    index = (edge_y // 8) * 8 + X // 8
    if variant != "missing_tile":
        cpu.mem_write(INDEX + index * 2, b"\x01\x00")
    slot = TILES + ((edge_y % 8) * 8 + X % 8) * 4
    if variant in ("existing", "stale"):
        cpu.mem_write(slot, struct.pack("<I", 1))

    rand = random.Random(seed)
    original = 0xfe000003 if variant == "layer" else rand.getrandbits(32)
    foreground = rand.getrandbits(24)
    mask = 0 if variant == "empty" else (1 << 64) - 1 if variant == "opaque" else rand.getrandbits(64)
    quadrants = [rand.getrandbits(32) for _ in range(4)]
    cpu.mem_write(EDGES, struct.pack("<2H5I", X, edge_y, original ^ int(variant == "stale"), *quadrants))
    pixel = PIXELS + (Y * (STRIDE if bar else WIDTH) + X) * 4
    cpu.mem_write(pixel - 4, struct.pack("<3I", 0x12345678, original, 0x87654321))
    args = ((0 if variant == "clipped" else X) - TX, Y - TY, foreground, mask)
    for i, value in enumerate(args):
        cpu.reg_write(getattr(arm, f"UC_ARM64_REG_X{i}"), value)
    cpu.reg_write(arm.UC_ARM64_REG_SP, STACK + PAGE - 16)
    cpu.reg_write(arm.UC_ARM64_REG_LR, STOP)
    return pixel, edge["count"]


def render(cpu, profile, bar, rgb, seed, variant):
    pixel, count = prepare(cpu, profile, bar, rgb, seed, variant)
    cpu.emu_start(profile["coverageEntry"]["entry"], STOP, count=30000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == STOP
    data = bytes(cpu.mem_read(pixel - 4, 12))
    assert data[:4] == b"\x78\x56\x34\x12" and data[-4:] == b"\x21\x43\x65\x87"
    return data, bytes(cpu.mem_read(INDEX, 3 * PAGE)), bytes(cpu.mem_read(count, 4))


def verify(elf, profile):
    reference, native = (Uc(UC_ARCH_ARM64, UC_MODE_ARM) for _ in range(2))
    for cpu in reference, native:
        map_image(cpu, elf, 0x10000000, 0x40000000)
        cpu.mem_map(INDEX, STOP - INDEX, UC_PROT_READ | UC_PROT_WRITE)
    hooks = NativeMemory()
    hooks.install_coverage(native, profile["coverageBlend"], profile["coverageTail"])
    assert hooks.install_coverage_entry(native, profile["coverageEntry"])
    operation = hooks.operations["coverage_entry"][1]
    cases = 0
    for bar in (0, 1):
        for rgb in (0, 1):
            for seed in range(16):
                for variant in ("new", "existing", "stale", "clipped"):
                    before = operation.calls
                    args = profile, bar, rgb, seed, variant
                    assert render(reference, *args) == render(native, *args), args[1:]
                    assert operation.calls - before == int(variant != "clipped")
                    cases += 1
    for variant in ("layer", "full", "missing_tile", "opaque", "empty"):
        before = operation.calls
        prepare(native, profile, 0, 1, 10, variant)
        native.emu_start(profile["coverageEntry"]["entry"], STOP, count=1)
        assert operation.calls == before, variant
    print(f"{profile['desktopSHA256'][:12]}：{cases} 組視埠、像素與邊緣紀錄相同，5 組回退通過。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metadata", type=Path)
    parser.add_argument("desktop", type=Path, nargs="+")
    args = parser.parse_args()
    metadata = json.loads(args.metadata.read_text())
    for desktop in args.desktop:
        elf = desktop.read_bytes()
        digest = hashlib.sha256(elf).hexdigest()
        profile = metadata if digest == metadata["desktopSHA256"] else metadata["previous"][digest]
        verify(elf, profile)
