#!/usr/bin/env python3
"""以建置索引為基準，驗證獨立更新桌面後的逐項加速與回退。"""

import argparse
import hashlib
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import native_memory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    parser.add_argument("index", type=Path)
    args = parser.parse_args()
    original = args.desktop.read_bytes()
    digest = hashlib.sha256(original).hexdigest()
    index = json.loads(args.index.read_text())
    profile = index if index.get("desktopSHA256") == digest else index["previous"][digest]
    with tempfile.TemporaryDirectory() as folder, patch.object(native_memory, "__file__", str(Path(folder) / "native_memory.py")):
        # 僅保留一份完整索引，避免剛好有其他同長度的歷史版本。
        (Path(folder) / "OrbBlitter.json").write_text(json.dumps({
            **profile, "previous": {}, "desktopReference": index["desktopReference"]}))
        path = Path(folder) / "desktop"

        def load(binary, desktop=True):
            path.write_bytes(binary)
            with path.open("rb") as stream:
                data, matches = native_memory.accelerated_executable(stream, desktop=desktop)
            if matches:
                assert data == binary
            return matches

        assert load(original)["desktopSHA256"] == digest
        # ELF 標頭的填補位元與檔尾資料不影響映射。
        same_size = bytearray(original)
        same_size[15] ^= 1
        for changed in (same_size, original + b"update"):
            assert not load(changed, desktop=False)
            matches = load(changed)
            assert "desktopSHA256" not in matches
            for name in ("bulkMemory", "scaleBitmap", "imageIndexRow", "panelRows"):
                assert matches[name] == profile[name], name
            for name, record in matches.items():
                assert record == profile[name], name

        # 篡改單一呼叫目的地或函式內容時，相依路徑必須停用。
        def corrupt(record, offset=0):
            code = bytes.fromhex(record["code"])
            assert original.count(code) == 1
            data = bytearray(original)
            data[original.index(code) + offset] ^= 1
            return load(data)

        broken = corrupt(profile["panelRows"][0], 20)
        assert profile["panelRows"][0] not in broken.get("panelRows", [])
        assert broken["scaleBitmap"] == profile["scaleBitmap"]
        broken = corrupt(profile["bulkMemory"]["memcpy"])
        assert "memcpy" not in broken["bulkMemory"] and "memset" in broken["bulkMemory"]
        assert "panelRows" not in broken and "sourceRows" not in broken and "scaleBitmap" not in broken
        assert not load(original[:64])
        assert not load(b"not-elf" + original[7:])
        print("完整索引、同長度重建、不同長度更新、一般程式隔離、分支及指令回退均通過。")


if __name__ == "__main__":
    main()
