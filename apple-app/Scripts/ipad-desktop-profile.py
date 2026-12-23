#!/usr/bin/env python3
"""核對 iPad App 對 ARM64 桌面的完整索引或更新後的指令加速。"""

import argparse
import hashlib
import json
from pathlib import Path
import sys
import tempfile

from desktop_history import store_desktop
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from desktop_profiles import lookup
from desktop_acceleration import match_desktop


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path, help="即將安裝的 ARM64 桌面")
    parser.add_argument("--app", type=Path, help="核對已建置的 App，不變更任何檔案")
    args = parser.parse_args()
    data = args.desktop.read_bytes()
    if data[:6] != b"\x7fELF\x02\x01" or data[18:20] != b"\xb7\x00":
        parser.error("需要小端序 ARM64 ELF")
    digest = hashlib.sha256(data).hexdigest()
    if args.app:
        runtime = args.app / "LinuxUserland"
        index = json.loads((runtime / "OrbBlitter.json").read_text())
        profile = lookup(runtime / "OrbBlitter.json", index, digest)
        mode = "完整索引"
        if profile.get("desktopSHA256") != digest or profile.get("desktopBytes") != len(data):
            if len(data) > 128 * 1024 * 1024:
                parser.error("超過逐項核對上限，請先收錄完整索引")
            if not (runtime / "desktop_acceleration.py").is_file() or not index.get("desktopReference"):
                parser.error("App 缺少這份桌面的索引與指令範本，請重新建置")
            profile = match_desktop(data, index["desktopReference"])
            mode = "更新後逐項核對"
        for key in ("scaleBitmap", "imageIndexRow", "panelRows"):
            if not profile.get(key):
                parser.error(f"缺少原生加速項目 {key}")
        if not {"memcpy", "memset"}.issubset(profile.get("bulkMemory", {})):
            parser.error("缺少原生記憶體複製或填色")
        print("桌面加速核對通過", mode, digest)
        return

    folder = Path(__file__).resolve().parents[1] / ".build/previous-desktops"
    folder.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder) as staging:
        temp = Path(staging) / "desktop"
        temp.write_bytes(data)
        store_desktop(temp, folder / (digest + ".elf"), digest)
    print("已收錄桌面，請重新建置 App 並用 --app 核對", digest)


if __name__ == "__main__":
    main()
