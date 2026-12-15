#!/usr/bin/env python3
"""測試版桌面獨立部署時，先收錄 ARM64 ELF，建置後核對 App 內的加速索引。"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path, help="即將安裝的 ARM64 桌面")
    parser.add_argument("--app", type=Path, help="指定已建置的 App 時只核對索引")
    args = parser.parse_args()
    data = args.desktop.read_bytes()
    if data[:6] != b"\x7fELF\x02\x01" or data[18:20] != b"\xb7\x00":
        parser.error("需要小端序 ARM64 ELF")
    digest = hashlib.sha256(data).hexdigest()
    if args.app:
        index = json.loads((args.app / "LinuxUserland/OrbBlitter.json").read_text())
        if index.get("desktopSHA256") != digest:
            index = index.get("previous", {}).get(digest, {})
        if index.get("desktopSHA256") != digest or index.get("desktopBytes") != len(data):
            parser.error("App 未收錄這份桌面，請先收錄再重新建置")
        for key in ("bulkMemory", "scaleBitmap", "imageIndexRow", "panelRows"):
            if not index.get(key):
                parser.error(f"缺少原生加速項目 {key}")
        print("已核對桌面加速索引", digest)
        return

    folder = Path(__file__).resolve().parents[1] / ".build/previous-desktops"
    folder.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder) as staging:
        temp = Path(staging) / "desktop"
        temp.write_bytes(data)
        os.replace(temp, folder / (digest + ".elf"))
    print("已收錄桌面，請重新建置 App 並用 --app 核對", digest)


if __name__ == "__main__":
    main()
