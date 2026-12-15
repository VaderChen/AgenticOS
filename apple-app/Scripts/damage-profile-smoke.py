"""用目前的 ARM64 桌面 ELF 核對 Apple 原生圖層比對索引及唯讀常數。"""
from pathlib import Path
import os
import runpy
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
profile = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))
binary = Path(sys.argv[1]).read_bytes()
with tempfile.TemporaryDirectory() as directory:
    def compile_object(source):
        output = str(Path(directory) / (Path(source).stem + ".o"))
        subprocess.run([os.getenv("AGENTICOS_ZIG", "zig"), "cc", "-target", "aarch64-linux-musl",
                        "-O2", "-fno-builtin", "-c", root / source, "-iquote", root / "build",
                        "-o", output], check=True)
        return output

    runtime = compile_object("kernel/runtime.c")
    damage = compile_object("linux/graphics/damage.c")
    memory = {name: profile["symbol"](runtime, name) for name in ("memcpy", "memset")}

    def match(data):
        return profile["match_damage"](data, damage, memory).get("damage", {})

    record = match(binary)
    assert record.get("layerRedraw") and record.get("layerUpdate"), "此桌面未啟用原生圖層比對"
    for block in record["constants"]:
        address = block["entry"]
        base, segment = next((base, data) for base, data in profile["segments"](binary, require=4)
                             if base <= address < base + len(data))
        altered = bytearray(binary)
        altered[binary.index(segment) + address - base] ^= 1
        assert not match(bytes(altered)).get("layerRedraw"), "唯讀常數改變後仍套用加速索引"
    print("ARM64 桌面圖層比對、列重繪與唯讀常數核對通過")
