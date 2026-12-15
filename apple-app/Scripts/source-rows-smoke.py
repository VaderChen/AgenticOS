"""在 Apple 使用者空間相容層內，比對來源區塊快速路徑與 ARM64 原始指令。"""

import argparse
import ctypes
import subprocess
import tempfile
import hashlib
import io
import json
import runpy
import struct
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_HOOK_MEM_READ, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from native_memory import NativeMemory


def stage_rows(source, target, width, stride, height):
    source, target = memoryview(source).cast("B"), memoryview(target).cast("B")
    changed = 0
    for y in range(height):
        row = source[y * stride:y * stride + width]
        to = target[y * width:(y + 1) * width]
        if to != row:
            to[:] = row
            changed += 1
    return changed


def stage_blocks(source, target, width, stride, height):
    source, target = memoryview(source).cast("B"), memoryview(target).cast("B")
    changed = written = 0
    for y in range(height):
        before = written
        for x in range(0, width, 64):
            size = min(64, width - x)
            row = source[y * stride + x:y * stride + x + size]
            to = target[y * width + x:y * width + x + size]
            if to != row:
                to[:] = row
                written += size
        changed += written > before
    return changed, written


def native_stage(directory):
    """以正式的 FrameSync.h 核對寫入量與 ARM64 逐列複製結果。"""
    path = Path(directory, "rows.dylib")
    include = Path(__file__).resolve().parents[1] / "Native"
    subprocess.run(["clang", "-O2", "-dynamiclib", "-I", str(include), "-x", "c", "-", "-o", str(path)],
                   input=b'#include "FrameSync.h"\nsize_t sync_row(uint8_t *d, const uint8_t *s, size_t n) '
                         b'{return aos_sync_pixel_row(d,s,n);}', check=True)
    sync = ctypes.CDLL(str(path)).sync_row
    sync.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
    sync.restype = ctypes.c_size_t

    def stage(source, target, width, stride, height):
        changed = written = 0
        for y in range(height):
            n = sync(ctypes.addressof(target) + y * width, ctypes.addressof(source) + y * stride, width)
            changed += n != 0
            written += n
        return changed, written

    return stage


def execute(loop, program, bulk, scene, accelerated, stage, width):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    entry = loop["entry"]
    tail = loop["code"][-1]
    end = tail["entry"] + len(bytes.fromhex(tail["code"]))
    # 映射完整的已驗章執行區段，以便未採用加速時能進入圖層搜尋與一般 memcpy。
    for base, data in program:
        start = base & ~4095
        size = (base - start + len(data) + 4095) & ~4095
        cpu.mem_map(start, size, UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(base, data)
    low, size = 0x38000000, 0x18000
    source, target = low + 0x143, low + 0x8007
    sp, fp, tile, frame = (low + off for off in (0x13000, 0x13120, 0x13900, 0x14800))
    height, pitch = 17, width + 74
    if scene == "來源重疊":
        target = source + 10
    elif scene == "屬性別名":
        tile = target + width * 4 * (height - 1) - 8
    elif scene == "短行距":
        pitch = width - 7
    elif scene == "小高度":
        height = 2
    elif scene == "小寬度":
        width = 14
    cpu.mem_map(low, size, UC_PROT_READ | UC_PROT_WRITE)
    cpu.mem_write(low, bytes((i * 83 + i // 7) % 256 for i in range(size)))
    cpu.mem_write(sp + 44, struct.pack("<IQQ", 0, tile, frame))
    cpu.mem_write(fp - 48, struct.pack("<Q", frame))
    cpu.mem_write(tile + 8, struct.pack("<II", width, height))
    cpu.mem_write(frame, struct.pack("<I", pitch))
    cpu.mem_write(frame + 48, struct.pack("<I", 3000))
    if scene == "屬性別名":
        cpu.mem_write(source + (height - 1) * pitch * 4, struct.pack("<II", width, height))
    if scene in ("相同", "單列變動", "分散變動"):
        for i in range(height):
            cpu.mem_write(target + i * width * 4, bytes(cpu.mem_read(source + i * pitch * 4, width * 4)))
        if scene == "單列變動":
            cpu.mem_write(target + 5 * width * 4 + 10, b"xyz")
        if scene == "分散變動":
            for x in (0, 308, width * 4 - 1):
                address = target + 5 * width * 4 + x
                cpu.mem_write(address, bytes([cpu.mem_read(address, 1)[0] ^ 1]))
    native = NativeMemory()
    native.install(cpu, bulk)
    if accelerated:
        native.install_source_loop(cpu, loop, bulk["memcpy"], stage)
    if scene == "程式變更":
        cpu.mem_write(entry + 4, struct.pack("<I", 0x2a1f03f3))
    elif scene == "逐筆觀測":
        cpu.hook_add(UC_HOOK_MEM_READ, lambda *args: None)
    regs = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    for i, reg in enumerate(regs):
        cpu.reg_write(reg, 0xa0022 + i)
    state = {8: width, 20: frame, 23: int(scene in ("搜尋圖層", "已知圖層")), 24: target,
             25: source, 28: int(scene == "已知圖層"), 29: fp}
    for i, value in state.items():
        cpu.reg_write(regs[i], value)
    cpu.reg_write(arm.UC_ARM64_REG_SP, sp)
    cpu.emu_start(entry, end, count=1000000)
    assert cpu.reg_read(arm.UC_ARM64_REG_PC) == end
    regs.extend([arm.UC_ARM64_REG_PC, arm.UC_ARM64_REG_NZCV] + [getattr(arm, f"UC_ARM64_REG_Q{i}") for i in range(32)])
    result = (tuple(cpu.reg_read(reg) for reg in regs), bytes(cpu.mem_read(low, size)))
    stats = next((v[1] for v in native.graphics_hooks.values()), {})
    native.close(cpu, io.StringIO())
    return result, stats


def check(binary, profile, stage=stage_rows):
    matchers = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))
    loops = matchers["match_source_rows"](binary, profile["bulkMemory"]["memcpy"])["sourceRows"]
    assert loops == profile["sourceRows"]
    segments = tuple(matchers["segments"](binary))
    scenes = ("一般", "已知圖層", "相同", "單列變動", "分散變動", "搜尋圖層", "來源重疊", "屬性別名", "短行距",
              "小高度", "小寬度", "程式變更", "逐筆觀測")
    wide = ("一般", "相同", "單列變動", "分散變動")
    for loop in loops:
        # 612 位元組只走短尾路徑，1564 位元組同時覆蓋完整區塊與短尾。
        for width, scene in [(153, name) for name in scenes] + [(391, name) for name in wide]:
            args = (loop, segments, profile["bulkMemory"], scene)
            reference, _ = execute(*args, False, stage, width)
            result, stats = execute(*args, True, stage, width)
            assert result == reference, (hex(loop["entry"]), scene)
            assert stats["calls"] == int(scene in ("一般", "已知圖層", "相同", "單列變動", "分散變動")), scene
            if scene in ("相同", "單列變動", "分散變動"):
                expected = width * 4 if stage is stage_rows else 64
                if scene == "分散變動" and stage is not stage_rows:
                    expected = 2 * 64 + width * 4 % 64
                assert stats["written"] == (0 if scene == "相同" else expected)
                assert stats["reused"] + stats["written"] == 16 * width * 4
    return len(loops) * (len(scenes) + len(wide))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path, help="ARM64 Linux 桌面 ELF")
    parser.add_argument("profile", type=Path, help="建置產生的 OrbBlitter.json")
    parser.add_argument("--native", action="store_true", help="在 Mac 上另以正式的 C 同步函式測試")
    args = parser.parse_args()
    binary = args.desktop.read_bytes()
    profile = json.loads(args.profile.read_text())
    digest = hashlib.sha256(binary).hexdigest()
    if digest != profile["desktopSHA256"]:
        profile = profile["previous"][digest]
    total = sum(check(binary, profile, stage) for stage in (stage_rows, stage_blocks))
    if args.native:
        with tempfile.TemporaryDirectory() as directory:
            total += check(binary, profile, native_stage(directory))
    print(f"通過 {total} 組來源區塊測試。")
