#!/usr/bin/env python3
"""開發時用 ICU 建立文字方向表。執行端不查詢主機的語系或載入 ICU。"""
import argparse
import ctypes as c
import ctypes.util
import itertools
from pathlib import Path
import re
import string


def table():
    library = c.util.find_library("icuuc") or c.util.find_library("icucore")
    if not library:
        raise RuntimeError("找不到 ICU")
    lib = c.CDLL(library)
    version = re.search(r"\.so\.(\d+)", library)

    def symbol(name, result, *args):
        fn = getattr(lib, name if hasattr(lib, name) or not version else name + "_" + version[1])
        fn.argtypes, fn.restype = args, result
        return fn

    rtl = symbol("uloc_isRightToLeft", c.c_int8, c.c_char_p)
    script_rtl = symbol("uscript_isRightToLeft", c.c_int8, c.c_int)
    short = symbol("uscript_getShortName", c.c_char_p, c.c_int)
    regions = symbol("uloc_getISOCountries", c.POINTER(c.c_char_p))()
    langs = symbol("uloc_getISOLanguages", c.POINTER(c.c_char_p))()
    languages = set(itertools.takewhile(bool, langs))
    countries = list(itertools.takewhile(bool, regions))
    rows = {}
    for index in range(512):
        if script_rtl(index) and (script := short(index)):
            rows[script.decode()] = 1
    # 也涵蓋 ICU 可辨認但未列在 ISO 表內的語言與舊代碼。
    for size in (2, 3):
        for chars in itertools.product(string.ascii_lowercase, repeat=size):
            code = "".join(chars)
            if rtl(code.encode()):
                rows[code] = 1
    for lang in languages:
        for region in countries:
            tag = lang + b"_" + region
            if (direction := rtl(tag)) != rows.get(lang.decode(), 0):
                rows[tag.decode()] = direction
    assert rows["ar"] == rows["Arab"] == rows["iw"] == rows["az_IR"] == 1
    assert "zh" not in rows and "Latn" not in rows
    return "".join(f"{name}\t{value}\n" for name, value in sorted(rows.items()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generate", action="store_true", help="更新文字方向表")
    args = parser.parse_args()
    output = Path(__file__).resolve().parents[1] / "assets/android-rtl.tsv"
    data = table()
    if args.generate:
        output.write_text(data)
    if output.read_text() != data:
        raise ValueError("ICU 語系資料與目前的文字方向表不一致")
    print("文字方向表比對通過，共", len(data.splitlines()), "筆")
