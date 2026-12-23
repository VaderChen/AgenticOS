"""共用桌面加速索引。現用版直接讀取，舊版依完整執行檔摘要逐份解壓。"""
import json
from pathlib import Path


# 已收錄的桌面共用大量字型、圖示與基本繪圖指令。在歷史項目開頭優先放這些欄位，
# 讓 DEFLATE 可直接引用現行索引提供的 32 KiB 字典，不必讀取其他歷史版本。
_SHARED = ("fontBitmap", "iconStroke", "bulkMemory", "orbMask", "edgeClear", "edgeSlot",
           "glyphSpan", "alphaMask", "panelRows", "rectangleFill", "code")
_HEADER = b"AOS1"
_LIMIT = 1024 * 1024


def _common(profile):
    return {name: profile[name] for name in _SHARED if name in profile}


def _encode(profile):
    return json.dumps(profile, separators=(",", ":")).encode()


def _dictionary(current):
    return _encode(_common(current))[-32768:]


def write_index(path, current, previous):
    import zipfile
    import zlib

    from contextlib import ExitStack

    sizes = {}
    with ExitStack() as files:
        for profile in previous:
            if not sizes:
                output = files.enter_context(zipfile.ZipFile(path.with_suffix(".zip"), "w"))
                dictionary = _dictionary(current)
            digest = profile["desktopSHA256"]
            sizes[digest] = profile["desktopBytes"]
            # 固定時間戳，不把建置時間寫進發行檔。
            entry = zipfile.ZipInfo(digest)
            data = _encode({**_common(profile), **profile})
            if len(dictionary) >= 1024 and len(data) <= _LIMIT:
                compressor = zlib.compressobj(zdict=dictionary)
                packed = _HEADER + compressor.compress(data) + compressor.flush()
                # 完整的 zlib 資料流含有字典及原文校驗值。ZIP 只負責索引和外層 CRC。
                if len(packed) < len(zlib.compress(data)) - 6:
                    output.writestr(entry, packed)
                    continue
            output.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)
    index = current.copy()
    if sizes:
        index["archivedSizes"] = sizes
    path.write_text(json.dumps(index, separators=(",", ":")) + "\n")


def lookup(path: Path, index, digest):
    if digest == index.get("desktopSHA256"):
        return index
    if digest not in index.get("archivedSizes", {}):
        return index.get("previous", {}).get(digest, {})
    import zipfile
    import zlib
    try:
        with zipfile.ZipFile(path.with_suffix(".zip")) as archive:
            data = archive.read(digest)
            if data.startswith(_HEADER):
                reader = zlib.decompressobj(zdict=_dictionary(index))
                data = reader.decompress(data[len(_HEADER):], _LIMIT + 1)
                if not reader.eof or reader.unused_data or len(data) > _LIMIT:
                    return {}
            profile = json.loads(data)
    except (OSError, KeyError, ValueError, EOFError, zipfile.BadZipFile, zlib.error):
        return {}
    if (isinstance(profile, dict) and profile.get("desktopSHA256") == digest
            and profile.get("desktopBytes") == index["archivedSizes"][digest]):
        return profile
    return {}
