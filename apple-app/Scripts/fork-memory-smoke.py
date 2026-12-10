"""用已建置的 macOS App 核對 ARM64 fork 的私有頁、共用頁和頁面權限。"""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    args = parser.parse_args()
    userland = args.app.resolve() / "Contents/Resources/Arm64Userland"
    sys.path.insert(0, str(userland))
    from linuxarm64 import LinuxProcess

    smoke = Path(__file__).resolve().parents[1] / "Guest/fork-memory-smoke.c"
    with tempfile.TemporaryDirectory() as temporary:
        profile = Path(temporary)
        root = profile / "root"
        root.mkdir()
        binary = root / "fork-memory-smoke"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-O2", "-static",
                        "-Wall", "-Wextra", "-Werror", smoke, "-o", binary], check=True)
        reader, writer = os.pipe()
        try:
            guest = LinuxProcess(root, profile, control=reader, width=64, height=64)
            try:
                guest.load(binary, ["/fork-memory-smoke"])
                return guest.run()
            finally:
                guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    sys.exit(main())
