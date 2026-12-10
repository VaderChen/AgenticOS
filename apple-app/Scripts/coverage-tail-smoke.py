"""核對已裁切主像素、邊緣紀錄與四象限混色，涵蓋配置回退。"""
import argparse
import json
import random
import struct
import sys
import tarfile
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from elf_image import PAGE, map_image
from native_memory import NativeMemory

INDEX = 0x58000000
TILES = INDEX + PAGE
EDGES = TILES + PAGE
PIXELS = EDGES + PAGE
STACK = PIXELS + PAGE
X, Y = 13, 9
SLOT = TILES + (8 + X % 8) * 4
MASK = 0x00ff00ff


def run(cpu, profile, bar, seed, variant, operation=None):
    resolved = profile.get("resolvedCoverage")
    info = resolved or profile["coverageTail"]
    globals_ = info["addresses"]
    tile_globals = profile["edgeSlot"]["addresses"]
    cpu.mem_write(INDEX, bytes(PAGE))
    cpu.mem_write(TILES, bytes(PAGE))
    cpu.mem_write(EDGES, b"\x62" * PAGE)
    for key, value in (("index", INDEX), ("tiles", TILES), ("edges", EDGES)):
        cpu.mem_write(globals_[key], struct.pack("<Q", value))
    for key, value in (("columns", 4), ("slots", 12), ("count", 1), ("capacity", 1 if variant == "full" else 12)):
        cpu.mem_write(globals_[key], struct.pack("<I", value))
    for key, value in (("count", 0 if variant == "new_tile" else 1), ("capacity", 8)):
        cpu.mem_write(tile_globals[key], struct.pack("<I", value))
    cpu.mem_write(tile_globals["spans"], bytes(48))
    cpu.mem_write(globals_["bar"], bytes([bar]))
    if variant != "new_tile":
        cpu.mem_write(INDEX + 5 * 2, b"\x01\x00")
    if variant in ("existing", "stale"):
        cpu.mem_write(SLOT, struct.pack("<I", 1))

    rng = random.Random(seed)
    original, current = rng.getrandbits(32), rng.getrandbits(32)
    background, foreground = rng.getrandbits(32), rng.getrandbits(24)
    if not bar:
        background &= 0xffffff
    samples = rng.getrandbits(64)
    colors = [rng.getrandbits(32) for _ in range(4)]
    cpu.mem_write(EDGES, struct.pack("<2H5I", X, Y, original ^ int(variant == "stale"), *colors))
    cpu.mem_write(PIXELS + X * 4, struct.pack("<I", original if resolved else current))
    values = {
        "X2": foreground, "X3": samples, "X8": bar, "X9": 0xff0000 if bar else 0,
        "X19": X, "X20": Y, "X21": PIXELS,
        "X22": original, "X23": foreground & MASK, "X24": (background >> 8) & MASK,
        "X25": (foreground >> 8) & 255, "X26": background & MASK, "X27": background,
        "X28": samples, "FP": STACK + 0x110, "SP": STACK + 0x100,
    }
    if resolved:
        values.update(X0=foreground, X9=samples, X10=0xff0000 if bar else 0, X23=samples, X28=background)
        cpu.mem_write(values["SP"] + 8, struct.pack("<Q", PIXELS))
    for register, value in values.items():
        cpu.reg_write(getattr(arm, f"UC_ARM64_REG_{register}"), value)
    before = operation.calls if operation else 0
    entry = resolved["entry"] if resolved else profile["coverageBlend"]["coverage_pixel"]["entry"]
    cpu.emu_start(entry, globals_["resume"], count=1 if variant == "full" else 20000)
    if variant == "full":
        assert operation.calls == before
        assert cpu.reg_read(arm.UC_ARM64_REG_PC) == (entry + 4 if resolved else info["entry"])
        return None
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == globals_["resume"]
    if operation:
        assert operation.calls - before == int(variant != "new_tile")
    return (bytes(cpu.mem_read(INDEX, 3 * PAGE)), bytes(cpu.mem_read(globals_["count"], 4)),
            bytes(cpu.mem_read(tile_globals["spans"], 48)), bytes(cpu.mem_read(PIXELS + X * 4, 4)))


def verify_desktop(elf, profile):
    guest, host = (Uc(UC_ARCH_ARM64, UC_MODE_ARM) for _ in range(2))
    for cpu in (guest, host):
        map_image(cpu, elf, 0x10000000, 0x40000000)
        cpu.mem_map(INDEX, 5 * PAGE, UC_PROT_READ | UC_PROT_WRITE)
    native = NativeMemory()
    if "resolvedCoverage" in profile:
        assert native.install_resolved_coverage(host, profile["resolvedCoverage"])
        operation = native.operations["resolved_coverage"][1]
    else:
        native.install_coverage(host, profile["coverageBlend"], profile["coverageTail"])
        operation = native.coverage_tail
    assert operation is not None
    cases = 0
    for bar in (0, 1):
        for seed in range(12):
            for variant in ("existing", "empty", "stale", "new_tile"):
                reference = run(guest, profile, bar, seed, variant)
                actual = run(host, profile, bar, seed, variant, operation)
                assert actual == reference, (bar, seed, variant)
                cases += 1
    run(host, profile, 0, 36, "full", operation)
    print(f"{cases} 組四象限混色、邊緣紀錄及一組容量不足回退通過。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rootfs", type=Path)
    parser.add_argument("metadata", type=Path)
    args = parser.parse_args()
    with tarfile.open(args.rootfs, "r:gz") as files:
        elf = files.extractfile("./opt/agenticos/agenticos-desktop").read()
    verify_desktop(elf, json.loads(args.metadata.read_text()))
