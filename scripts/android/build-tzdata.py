#!/usr/bin/env python3
"""把本機 TZif 資料打包為 ART 讀取的 Android 時區索引，不修改系統時區。"""
import argparse
from pathlib import Path
import re
import struct

HEADER = struct.Struct(">12sIII")
ENTRY = struct.Struct(">40sIII")


def pack(root):
    root = root.resolve(strict=True)
    version_file = root / "tzdata.zi"
    version = (version_file if version_file.exists() else root / "+VERSION").read_text().splitlines()[0]
    match = re.match(r"(?:# version )?([0-9]{4}[a-z])(?:-|$)", version)
    if not match:
        raise ValueError("無法辨識 IANA 時區版本")
    version = match.group(1)
    index, payload, offsets = bytearray(), bytearray(), {}
    names = set()
    for path in sorted(root.rglob("*"), key=lambda p: p.relative_to(root).as_posix()):
        name = path.relative_to(root).as_posix()
        if name.split("/")[0] in {"posix", "right", "localtime", "posixrules"}:
            continue
        if not path.is_file() or root not in path.resolve().parents:
            continue
        raw = path.read_bytes()
        if not raw.startswith(b"TZif"):
            continue
        if not re.fullmatch(r"[a-zA-Z0-9_+./-]{1,39}", name) or len(raw) < 44:
            raise ValueError(f"無效時區：{name}")
        gmt, std, leap, times, types, chars = struct.unpack_from(">6I", raw, 20)
        if not types or len(raw) < 44 + times * 5 + types * 6 + chars + leap * 8 + std + gmt:
            raise ValueError(f"時區內容不完整：{name}")
        if name == "America/New_York" and not times:
            raise ValueError("此 ART 需要含 32 位元轉換表的 TZif，請使用 zic -b fat")
        if raw not in offsets:
            offsets[raw] = len(payload)
            payload.extend(raw)
        index.extend(ENTRY.pack(name.encode("ascii"), offsets[raw], len(raw), 0))
        names.add(name)
    if not {"UTC", "Asia/Taipei", "America/New_York"}.issubset(names):
        raise ValueError("時區目錄不完整")
    zones = (root / "zone.tab").read_bytes()
    if not zones:
        raise ValueError("缺少時區對照表")
    start = HEADER.size + len(index)
    header = HEADER.pack(("tzdata" + version).encode("ascii"), HEADER.size, start, start + len(payload))
    return header + index + payload + zones, len(names), version


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="新建的 tzdata 檔案")
    parser.add_argument("--source", type=Path, default=Path("/usr/share/zoneinfo"), help="時區來源目錄")
    args = parser.parse_args()
    data, count, version = pack(args.source)
    with args.output.open("xb") as target:
        target.write(data)
    print(f"IANA {version}，{count} 個時區名稱，{len(data)} 位元組")
