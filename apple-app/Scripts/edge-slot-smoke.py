"""核對 ARM64 反鋸齒索引查找、圖磚重用、涵蓋區間與回退。"""
import argparse
import json
import struct
import sys
import tarfile
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from elf_image import PAGE, map_image
from native_memory import NativeMemory

INDEX = 0x51000000
TILES = INDEX + PAGE
STACK = TILES + PAGE
STOP = STACK + PAGE
COLUMNS = 9
ROWS = 5
SAVED = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(19, 30)] + [arm.UC_ARM64_REG_SP]


def run(cpu, metadata, x, y, *, create=True, used=2, capacity=8, existing=0,
        empty=False, span=(1, 5), operation=None, fallback=False):
    entry, address = metadata["entry"], metadata["addresses"]
    index = INDEX if not empty else 0
    for key, value in (("index", index), ("tiles", TILES)):
        cpu.mem_write(address[key], struct.pack("<Q", value))
    for key, value in (("columns", COLUMNS), ("slots", COLUMNS * ROWS),
                       ("count", used), ("capacity", capacity)):
        cpu.mem_write(address[key], struct.pack("<I", value))
    row = y // 8
    cpu.mem_write(address["spans"], bytes(ROWS * 4))
    cpu.mem_write(address["spans"] + row * 4, struct.pack("<HH", *span))
    cpu.mem_write(INDEX, b"\0" * PAGE)
    cpu.mem_write(TILES, b"\xa3" * PAGE)
    offset = (row * COLUMNS + x // 8) * 2
    cpu.mem_write(INDEX + offset, struct.pack("<H", existing))

    for pos, register in enumerate(SAVED[:-1]):
        cpu.reg_write(register, 0xabcdefffff000000 + pos)
    cpu.reg_write(arm.UC_ARM64_REG_SP, STOP - 16)
    cpu.reg_write(arm.UC_ARM64_REG_X0, x)
    cpu.reg_write(arm.UC_ARM64_REG_X1, y)
    cpu.reg_write(arm.UC_ARM64_REG_X2, int(create))
    cpu.reg_write(arm.UC_ARM64_REG_LR, STOP)
    before = [cpu.reg_read(r) for r in SAVED]
    previous = (operation.calls, operation.bytes) if operation else (0, 0)
    cpu.emu_start(entry, STOP, count=1 if fallback else 10000)
    if fallback:
        assert cpu.reg_read(arm.UC_ARM64_REG_PC) == entry + 4
        assert previous == (operation.calls, operation.bytes)
        return
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == STOP
    assert [cpu.reg_read(r) for r in SAVED] == before
    if operation:
        allocated = bool(not empty and not existing and create)
        assert operation.calls == previous[0] + int(not allocated)
        assert operation.bytes == previous[1]

    return (cpu.reg_read(arm.UC_ARM64_REG_X0), bytes(cpu.mem_read(INDEX, 2 * PAGE)),
            bytes(cpu.mem_read(address["count"], 4)), bytes(cpu.mem_read(address["spans"], ROWS * 4)))


def verify(archive, metadata):
    with tarfile.open(archive, "r:gz") as files:
        desktop = files.extractfile("./opt/agenticos/agenticos-desktop").read()
    verify_desktop(desktop, metadata)


def verify_desktop(desktop, metadata):
    guest, host = (Uc(UC_ARCH_ARM64, UC_MODE_ARM) for _ in range(2))
    for cpu in (guest, host):
        map_image(cpu, desktop, 0x10000000, 0x40000000)
        cpu.mem_map(INDEX, 3 * PAGE, UC_PROT_READ | UC_PROT_WRITE)
        cpu.mem_map(STOP, PAGE, UC_PROT_EXEC)
    memory = NativeMemory()
    assert memory.install_edge_slot(host, metadata)
    operation = memory.operations["edge_slot"][1]
    cases = [
        (0, 0, {"empty": True}), (7, 3, {"create": False}), (0, 0, {"span": (0, 0)}),
        (7, 7, {"existing": 1}), (9, 7, {"existing": 2, "create": False}),
        (0, 15, {}), (39, 27, {}), (64, 32, {}), (32, 39, {}),
        (71, 39, {"capacity": 8, "used": 7}),
    ]
    for x, y, options in cases:
        assert run(guest, metadata, x, y, **options) == run(host, metadata, x, y, operation=operation, **options)
    run(host, metadata, 10, 10, used=8, capacity=8, operation=operation, fallback=True)
    run(host, metadata, 10, 10, used=0, capacity=0, operation=operation, fallback=True)
    print(f"{len(cases)} 組索引、圖磚與保留暫存器比對，以及 2 組配置回退通過。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rootfs", type=Path)
    parser.add_argument("metadata", type=Path)
    args = parser.parse_args()
    verify(args.rootfs, json.loads(args.metadata.read_text())["edgeSlot"])
