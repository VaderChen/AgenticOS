#!/usr/bin/env python3
"""以建置索引為基準，驗證獨立更新桌面後的逐項加速與回退。"""

import argparse
import hashlib
import json
import mmap
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from desktop_acceleration import match_desktop, segments
from desktop_profiles import lookup, write_index
import native_memory


def check_history(directory, path, index):
    """跳過完整索引重跑逐項核對，再逐筆與建置結果比較。"""
    history = index.get("archivedSizes", {})
    assert history, "本次建置未收錄歷史版本"
    total = 0
    for digest, length in history.items():
        profile = lookup(path, index, digest)
        assert profile and len(digest) == 64 and all(c in "0123456789abcdef" for c in digest)
        with (directory / (digest + ".elf")).open("rb") as stream:
            with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                assert len(data) == length and hashlib.sha256(data).hexdigest() == digest
                found = match_desktop(data, index["desktopReference"])
                for key, value in found.items():
                    assert value == profile[key], (digest, key)
                # 來源列使用不同於填色的分支與列尾。完整索引有收錄時，重新定位也要命中。
                if "sourceRows" in profile:
                    assert "sourceRows" in found, digest
                total += len(found)
    assert total > 0
    print(f"歷代桌面 {len(history)} 份，逐項重新核對 {total} 個加速項目與完整索引相符。")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("desktop", type=Path)
    parser.add_argument("index", type=Path)
    parser.add_argument("--history", type=Path, help="核對收錄的歷代桌面 ELF 目錄")
    args = parser.parse_args()
    original = args.desktop.read_bytes()
    digest = hashlib.sha256(original).hexdigest()
    index = json.loads(args.index.read_text())
    if args.history:
        check_history(args.history, args.index, index)
    profile = lookup(args.index, index, digest)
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
        # 同一份 ELF 分別作為舊式內嵌設定及新版壓縮設定，兩者必須取回相同指令。
        settings = Path(folder) / "OrbBlitter.json"
        current = settings.read_bytes()
        settings.write_text(json.dumps({"previous": {digest: profile}}))
        assert load(original) == profile
        write_index(settings, {}, iter((profile,)))
        assert load(original) == profile
        assert not load(original + b"other")
        # 一般 JSON 封存與共用字典都必須能還原相同的完整索引，字典不合時不可誤用。
        dictionary = dict(profile, desktopSHA256="0" * 64)
        # 本段只核對封存檔，略過更新後的重新辨識。
        dictionary.pop("desktopReference", None)
        write_index(settings, dictionary, iter((profile,)))
        assert load(original) == profile
        with zipfile.ZipFile(settings.with_suffix(".zip")) as archive:
            if archive.read(digest).startswith(b"AOS1"):
                damaged = json.loads(settings.read_text())
                damaged.pop("code", None)
                damaged.pop("fontBitmap", None)
                assert not lookup(settings, damaged, digest)
        settings.with_suffix(".zip").write_bytes(b"truncated")
        native_memory._previous_acceleration.cache_clear()
        assert not load(original)
        settings.write_bytes(current)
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
            with tempfile.TemporaryFile() as frozen:
                frozen.write(changed)
                frozen.seek(0)
                with patch.object(frozen, "read", side_effect=AssertionError("不應另讀完整快照")):
                    assert native_memory.accelerated_executable(frozen, desktop=True, frozen=True) == (None, matches)
            with path.open("rb") as stream, patch.object(native_memory.mmap, "mmap", side_effect=OSError):
                assert native_memory.accelerated_executable(stream, desktop=True, frozen=True) == (changed, matches)

        reference = index["desktopReference"]
        if "drawing" in reference and digest == index.get("desktopSHA256"):
            for name in ("damage", "rectangleFill", "prepareVideoGlass", "glyphSpan", "alphaMask", "fontBitmap",
                         "fontRaster", "iconStroke", "videoBlendRow", "videoBlendBitmap", "backdropSamples"):
                if name in profile:
                    assert matches.get(name) == profile[name], name
            fallback = match_desktop(original, dict(reference, drawing="broken"))
            assert "damage" not in fallback and fallback["scaleBitmap"] == profile["scaleBitmap"]
            for block in matches.get("damage", {}).get("constants", []):
                data = bytearray(original)
                address = block["entry"]
                base, region = next((base, part) for base, part in segments(original, require=4)
                                    if base <= address < base + len(part))
                data[original.index(region) + address - base] ^= 1
                broken = load(data)
                assert "damage" not in broken and broken["scaleBitmap"] == profile["scaleBitmap"]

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
        if "damage" in matches:
            broken = corrupt(matches["damage"]["code"][0])
            assert "damage" not in broken and broken["scaleBitmap"] == profile["scaleBitmap"]
        assert not load(original[:64], desktop=False)
        assert not load(original[:64])
        assert not load(b"not-elf" + original[7:])
        print("完整與歷史索引、快照映射與備援、同長度重建、不同長度更新、一般程式隔離、唯讀常數與指令回退通過。")


if __name__ == "__main__":
    main()
