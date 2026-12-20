"""驗證 ARM64 描述符傳遞與共享記憶體。"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess


def main():
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        (root / "tmp").mkdir(parents=True)
        (root / "dev").mkdir()
        elf = root / "descriptor-rights-smoke"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2",
                        "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"), "-o", elf], check=True)
        reader, writer = os.pipe()
        try:
            with (profile / "log").open("w+") as log:
                guest = LinuxProcess(root, profile, width=64, height=64, control=reader, diagnostics=log)
                try:
                    guest.load(elf, ["/descriptor-rights-smoke"], ["LANG=C"], "/descriptor-rights-smoke")
                    status = guest.run()
                    assert guest.seqpacket_budget.inflight == 0
                    assert not guest.shared_files
                    log.seek(0)
                    assert status == 0 and "AOS_ARM64_RIGHTS_PASS" in log.read().splitlines(), status
                    print("AOS_ARM64_RIGHTS_PASS")
                finally:
                    guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    main()
