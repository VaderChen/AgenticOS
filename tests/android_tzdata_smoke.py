"""離線核對 Android 時區索引、內容邊界和夏令時間轉換。"""
from datetime import datetime, timedelta
from io import BytesIO
from pathlib import Path
import re
import struct
import sys
from zoneinfo import ZoneInfo

raw = Path(sys.argv[1]).read_bytes()
magic, start, data, end = struct.unpack_from(">12sIII", raw)
assert re.fullmatch(rb"tzdata[0-9]{4}[a-z]\0", magic)
assert start == 24 and start < data < end < len(raw) and (data - start) % 52 == 0
zones = {}
previous = ""
for pos in range(start, data, 52):
    entry, offset, size, unused = struct.unpack_from(">40sIII", raw, pos)
    name = entry.rstrip(b"\0").decode("ascii")
    assert previous < name and unused == 0 and data + offset + size <= end
    previous = name
    body = raw[data + offset:data + offset + size]
    assert body[:4] == b"TZif" and len(body) >= 44
    zones[name] = ZoneInfo.from_file(BytesIO(body), name)
for name, winter, summer in (("Asia/Taipei",8,8), ("America/New_York",-5,-4), ("UTC",0,0)):
    for month, expected in ((1,winter), (7,summer)):
        assert datetime(2026,month,1,tzinfo=zones[name]).utcoffset() == timedelta(hours=expected)
print(f"已核對 {len(zones)} 筆時區索引、台北、紐約與 UTC 冬夏偏移")
