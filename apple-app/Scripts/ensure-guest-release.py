"""比對 Apple App 快取與專案發行版，兩個平台共用同一次套件準備。"""

import argparse
import fcntl
import json
import os
from pathlib import Path
import subprocess


APP = Path(__file__).resolve().parents[1]


def current(folder, version):
    try:
        manifest = json.loads((folder / "linux-release.json").read_text())
        return (manifest["version"] == version and manifest["architecture"] == "arm64"
                and manifest["launcher"] == "linux-arm64-desktop")
    except (OSError, ValueError, KeyError, TypeError):
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", type=Path, help="只檢查指定的 App 資源目錄")
    parser.add_argument("--fallback", type=Path, help="只有 iPad 預先封裝資源時使用的目錄")
    args = parser.parse_args()
    version = (APP.parent / "VERSION").read_text().strip()
    if args.check:
        return 0 if current(args.check, version) else 1

    build = APP / ".build"
    build.mkdir(exist_ok=True)
    shared = build / "Arm64Userland"
    with (build / "arm64-release.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        source = shared if (shared / "linux-release.json").is_file() else args.fallback
        if source is None or not current(source, version):
            env = os.environ.copy()
            env["PATH"] += ":/opt/homebrew/bin:/usr/local/bin"
            subprocess.run(["sh", APP / "Scripts/prepare-arm64-userland.sh"], env=env, check=True)
            if not current(shared, version):
                raise RuntimeError("準備完成後的 ARM64 套件與專案版號不符")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
