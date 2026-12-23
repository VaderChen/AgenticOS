#!/usr/bin/env python3
"""匯入 RustyDroid 的常數資料，以 Android SDK 公開宣告核對。日常建置不需要上游原始碼或 SDK。"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from zipfile import ZipFile

# 僅讀取固定版本的資料表，不編譯任何執行器或建置腳本。
REVISION = "02ff8a395c3b2959b40a67a1a0f74e2aa8a64633"
SOURCE = "a743a08237861d39b5a372d59200e76ed1356a21d68346f694efd80adba7911f"
LICENSE = "34e870aba7921d9a0e225cfb9551afe1a03ca9beddf2a5923d704cf55aee8fa8"
ROOT = Path(__file__).resolve().parents[1]
EXPORT = r"""
#[path="tables.rs"]
mod tables;
use tables::*;
fn main() {
    for class in STATIC_CONST_CLASSES {
        for v in &STATIC_CONST_FIELDS[class.start as usize..(class.start+class.len) as usize] {
            let (ty, val) = match v.kind {
                0 => ("I", v.payload.to_string()),
                1 => ("J", LONG_POOL[v.payload as usize].to_string()),
                2 => ("F", (v.payload as u32).to_string()),
                3 => ("Ljava/lang/String;", StrId(v.payload as u32).as_str().to_string()),
                _ => panic!("不支援的常數類型"),
            };
            assert!(!val.contains(['\n','\t','\r']));
            println!("{}\t{}\t{}\t{}",class.owner.as_str(),v.field.as_str(),ty,val);
        }
    }
}
"""


def verified(path, digest):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"上游檔案不符，請核對提交 {REVISION}")
    return data


def extract(source):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        (folder / "tables.rs").write_bytes(source)
        (folder / "export.rs").write_text(EXPORT)
        subprocess.run(["rustc", "--edition", "2021", "-A", "dead_code", "-F", "unsafe-code",
                        "export.rs", "-o", "export"], cwd=tmp, check=True)
        return subprocess.check_output([folder / "export"], text=True).splitlines()


def match(sdk, owner, field, kind, value):
    # 僅納入 SDK 也有相同字面值的靜態欄位。省略繼承、別名及無法還原的運算式。
    path = owner[1:-1].split("$")[0] + ".java"
    if path not in sdk.namelist():
        return False
    java = {"I": "int", "J": "long", "F": "float", "Ljava/lang/String;": "java.lang.String"}[kind]
    pattern = rf"public static final {re.escape(java)} {re.escape(field)} = (.+?);(?: //.*)?$"
    literals = set(re.findall(pattern, sdk.read(path).decode(), re.M))
    if len(literals) != 1:
        return False
    literal = literals.pop()
    try:
        if kind == "Ljava/lang/String;":
            return json.loads(literal) == value
        if kind == "F":
            return struct.pack("<f", float(literal.rstrip("fF"))) == struct.pack("<I", int(value))
        return int(literal.rstrip("lL"), 0) == int(value)
    except ValueError:
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rustydroid", type=Path)
    parser.add_argument("sdk", type=Path, help="Android 36 的 android-stubs-src.jar")
    args = parser.parse_args()
    source = verified(args.rustydroid / "crates/rd-stub-tables/src/lib.rs", SOURCE)
    license_text = verified(args.rustydroid / "LICENSE-MIT", LICENSE)
    rows = extract(source)
    with ZipFile(args.sdk) as sdk:
        accepted = sorted(row for row in rows if match(sdk, *row.split("\t")))
    if not accepted or len({tuple(r.split("\t")[:3]) for r in accepted}) != len(accepted):
        raise ValueError("沒有常數或欄位重複")
    (ROOT / "assets/RustyDroid-MIT.txt").write_bytes(license_text)
    (ROOT / "assets/android-constants.tsv").write_text("".join(line + "\n" for line in accepted))
    print(f"核對 {len(rows)} 筆，採用 {len(accepted)} 筆，略過 {len(rows) - len(accepted)} 筆")


if __name__ == "__main__":
    main()
