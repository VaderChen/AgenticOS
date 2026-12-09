"""使用已建置的 Mac App 執行 ARM64 Linux 圖形測試，不讀寫使用者的桌面。"""
import argparse
import os
import sys
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("app", type=Path)
parser.add_argument("elf", type=Path)
args = parser.parse_args()
sys.path.insert(0, str((args.app / "Contents/Resources/Arm64Userland").resolve()))
from linuxarm64 import run_mesa_smoke

control, writer = os.pipe()
try:
    with tempfile.TemporaryDirectory() as folder:
        result = run_mesa_smoke(Path(folder), args.elf.resolve(), control, 1, sys.stderr)
    sys.exit(result)
finally:
    os.close(control)
    os.close(writer)
