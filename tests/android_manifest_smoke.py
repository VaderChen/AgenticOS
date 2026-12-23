"""產生不含程式碼的 AXML 測試檔，在隔離環境以 --check 驗證。"""
import json
import struct
import sys
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

def pack(fmt, *values):
    return struct.pack("<" + fmt, *values)

def chunk(kind, header, payload):
    return pack("HHI", kind, 8 + len(header), 8 + len(header) + len(payload)) + header + payload

def document(utf8, invalid):
    strings = ["manifest", "package", "org.example.test", "versionName",
               "http://schemas.android.com/apk/res/android", "測試版"]
    offsets = []
    blob = bytearray()
    for value in strings:
        offsets.append(len(blob))
        if utf8:
            data = value.encode()
            blob += bytes([len(value), len(data)]) + data + bytes(1)
        else:
            blob += pack("H", len(value)) + value.encode("utf-16le") + bytes(2)
    blob += bytes(-len(blob) % 4)
    if invalid:
        offsets[2] = 0xffffffff
    pool = chunk(1, pack("5I", len(strings), 0, 256 if utf8 else 0, 28 + 4*len(strings), 0),
                 pack("6I", *offsets) + blob)
    none = 0xffffffff
    node = pack("II", 1, none)
    attrs = pack("IIIHBBI", none, 1, 2, 8, 0, 3, 2) + pack("IIIHBBI", 4, 3, 5, 8, 0, 3, 5)
    start = chunk(0x102, node, pack("II6H", none, 0, 20, 20, 2, 0, 0, 0) + attrs)
    end = chunk(0x103, node, pack("II", none, 0))
    return chunk(3, b"", pool + start + end)

if __name__ == "__main__":
    if sys.argv[1] == "--verify":
        results = [json.loads(line) for line in sys.stdin]
        assert len(results) == 4
        assert all(item["executed"] is False for item in results)
        expected = {"package": "org.example.test", "version_name": "測試版", "activities": []}
        assert [item["manifest"] for item in results] == [expected, expected, None, None]
        print("UTF-8、UTF-16、無效字串偏移與零長度區塊通過")
        sys.exit(0)
    out = Path(sys.argv[1])
    out.mkdir(exist_ok=True)
    for name, data in [("utf8", document(True, False)), ("utf16", document(False, False)),
                       ("invalid", document(True, True)), ("zero", chunk(3, b"", bytes(8)))]:
        with ZipFile(out / (name + ".apk"), "w", compression=ZIP_DEFLATED) as archive:
            archive.writestr("AndroidManifest.xml", data)
