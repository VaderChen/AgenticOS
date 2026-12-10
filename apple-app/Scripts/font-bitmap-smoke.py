"""以已建置 App 的可信字型比對原生點陣化及修改過的客體輪廓回退。"""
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

FONT = 0x60000000
RAM = 0x62010000
STOP = RAM + 3 * PAGE
PIXELS = RAM + PAGE


def font_details(data):
    count, = struct.unpack_from(">H", data, 4)
    tables = dict((tag, offset) for tag, _, offset, _ in
                  struct.iter_unpack(">4sIII", data[12:12 + count * 16]))
    glyphs, = struct.unpack_from(">H", data, tables[b"maxp"] + 4)
    format_index, = struct.unpack_from(">h", data, tables[b"head"] + 50)
    entry = ">I" if format_index else ">H"
    step = struct.calcsize(entry)
    offsets = [tables[b"glyf"] + value * (1 if format_index else 2)
               for (value,) in struct.iter_unpack(entry, data[tables[b"loca"]:tables[b"loca"] + (glyphs + 1) * step])]
    simple, component = None, None
    for glyph, (start, end) in enumerate(zip(offsets, offsets[1:])):
        if end - start < 16:
            continue
        contours, = struct.unpack_from(">h", data, start)
        if contours > 0 and simple is None:
            simple = glyph
        if contours < 0 and component is None:
            flags, child = struct.unpack_from(">HH", data, start + 10)
            child_contours, = struct.unpack_from(">h", data, offsets[child])
            if flags & 2 and child_contours > 0:
                component = glyph, child
        if simple is not None and component:
            break
    info = struct.pack("<2Q14i", 0, FONT, 0, glyphs, tables[b"loca"], tables[b"head"], tables[b"glyf"],
                       0, 0, 0, 0, 0, 0, 0, 0, format_index)
    assert simple is not None and component
    return info + bytes(96), offsets, tables[b"loca"], step, simple, component


def compare(archive, metadata):
    with tarfile.open(archive, "r:gz") as files:
        elf = files.extractfile("./opt/agenticos/agenticos-desktop").read()
        fonts = metadata["fonts"]
        filename = next(path for path in fonts if path.endswith("/NotoSans-Regular.ttf"))
        data = files.extractfile("." + filename).read()
    info, offsets, loca, step, simple, (compound, child) = font_details(data)

    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    map_image(cpu, elf, 0x10000000, 0x40000000)
    cpu.mem_map(FONT, (len(data) + PAGE - 1) & -PAGE, UC_PROT_READ)
    cpu.mem_write(FONT, data)
    cpu.mem_map(RAM, 3 * PAGE, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_map(STOP, PAGE, UC_PROT_EXEC)
    cpu.mem_write(RAM, info)
    memory = NativeMemory()
    memory.install_font_bitmap(cpu, metadata)
    operation = memory.operations["font_bitmap"][1]

    def run(glyph, native):
        entry = metadata["entry"]
        args = (RAM, PIXELS, 64, 32, 72, glyph)
        cpu.mem_write(PIXELS, bytes([233]) * 2304)
        for i, value in enumerate(args):
            cpu.reg_write(arm.UC_ARM64_REG_X0 + i, value)
        scale, = struct.unpack("<I", struct.pack("<f", 0.018))
        for i, value in enumerate((scale, scale, 0, 0)):
            cpu.reg_write(arm.UC_ARM64_REG_S0 + i, value)
        cpu.reg_write(arm.UC_ARM64_REG_SP, STOP - 16)
        cpu.reg_write(arm.UC_ARM64_REG_LR, STOP)
        before = operation.calls
        cpu.emu_start(entry, STOP, count=1)
        assert operation.calls - before == int(native), (glyph, native)
        assert cpu.reg_read(arm.UC_ARM64_REG_PC) == (STOP if native else entry + 4)
        actual = cpu.mem_read(PIXELS, 2304)
        assert all(actual[row * 72 + 64:(row + 1) * 72] == bytes([233]) * 8 for row in range(32))
        if native:
            assert actual != bytes([233]) * 2304
        else:
            assert actual == bytes([233]) * 2304

    def check_modified(glyph, offset):
        cpu.mem_write(FONT + offset, bytes([data[offset] ^ 1]))
        try:
            run(glyph, False)
        finally:
            cpu.mem_write(FONT + offset, data[offset:offset + 1])

    memory.register_font(filename, FONT, data[:-1] + bytes([data[-1] ^ 1]))
    run(simple, False)
    memory.register_font(filename, FONT, data)
    run(simple, True)
    run(compound, True)
    run(0xffffffff, False)
    check_modified(simple, offsets[simple] + 4)
    check_modified(simple, loca + simple * step)
    check_modified(compound, offsets[child] + 4)
    run(compound, True)
    print("通過可信字型、單輪廓、複合字形、修改輪廓與修改索引後的回退測試。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rootfs", type=Path)
    parser.add_argument("metadata", type=Path)
    args = parser.parse_args()
    compare(args.rootfs, json.loads(args.metadata.read_text())["fontBitmap"])
