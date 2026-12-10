"""比對 Apple 批次畫面複製與 ARM64 原始迴圈，涵蓋行距、別名與逐列回退。"""

import argparse
import io
import json
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_HOOK_MEM_READ, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


def execute(loop, memory, data, width, height, stride, layout, accelerated):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    source, dest, stride_address = 0x40003, 0x48009, 0x54024
    if layout == "重疊":
        dest = source + 10
    elif layout == "行距別名":
        stride_address = dest + width
    cpu.mem_map(0x40000, len(data), UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(0x40000, data)
    cpu.mem_write(stride_address, struct.pack("<I", stride))
    ranges = []
    records = (memory["memcpy"], memory["memset"], loop)
    for record in sorted(records, key=lambda item: item["entry"]):
        pc, code = record["entry"], bytes.fromhex(record["code"])
        start, end = pc & ~4095, (pc + len(code) + 4095) & ~4095
        if ranges and start <= ranges[-1][1]:
            ranges[-1] = (ranges[-1][0], max(ranges[-1][1], end))
        else:
            ranges.append((start, end))
    for start, end in ranges:
        cpu.mem_map(start, end - start, UC_PROT_READ | UC_PROT_EXEC)
    for record in records:
        cpu.mem_write(record["entry"], bytes.fromhex(record["code"]))
    native = NativeMemory()
    native.install(cpu, memory)
    if accelerated:
        native.install_panel_rows(cpu, [loop], memory["memcpy"])
    if layout == "逐筆觀測":
        cpu.hook_add(UC_HOOK_MEM_READ, lambda *args: None)
    elif layout == "程式已變更":
        # 將末尾的 b.ne 改為 b.eq。原本的多列迴圈在第一列後退出。
        cpu.mem_write(loop["entry"] + 36, struct.pack("<I", 0x54ffff00))
    registers = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    for i, reg in enumerate(registers):
        cpu.reg_write(reg, 0xa0022 + i)
    for name, value in (("dest", dest), ("source", source), ("width", width), ("height", height),
                        ("strideBase", stride_address - loop["strideOffset"])):
        cpu.reg_write(registers[loop[name]], value)
    cpu.emu_start(loop["entry"], loop["entry"] + len(bytes.fromhex(loop["code"])), count=200000)
    registers.extend((arm.UC_ARM64_REG_NZCV, arm.UC_ARM64_REG_PC))
    state = tuple(cpu.reg_read(reg) for reg in registers)
    hits = sum(timing["calls"] for _, timing in native.graphics_hooks.values())
    native.close(cpu, io.StringIO())
    return (state, bytes(cpu.mem_read(0x40000, len(data)))), hits


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path, help="建置產生的 OrbBlitter.json")
    metadata = json.loads(parser.parse_args().profile.read_text())
    assert metadata.get("panelRows"), "此 ARM64 桌面沒有可批次處理的面板複製迴圈"
    data = bytes((i * 131 + i // 9) % 256 for i in range(0x18000))
    cases = [(257, 7, 282, "一般", 1), (256, 3, 256, "一般", 1), (782, 13, 1432, "一般", 1),
             (257, 2, 300, "小區域", 0), (12, 9, 24, "小區域", 0), (278, 6, 256, "短行距", 0),
             (348, 7, 355, "重疊", 0), (321, 4, 350, "行距別名", 0), (348, 7, 355, "逐筆觀測", 0),
             (257, 7, 282, "程式已變更", 0)]
    for loop in metadata["panelRows"]:
        for width, height, stride, layout, expected in cases:
            args = (loop, metadata["bulkMemory"], data, width, height, stride, layout)
            reference, _ = execute(*args, False)
            result, hits = execute(*args, True)
            assert result == reference and hits == expected, (hex(loop["entry"]), layout, width, hits)
    print(f"通過 {len(cases) * len(metadata['panelRows'])} 組 ARM64 面板複製比對。")


if __name__ == "__main__":
    main()
