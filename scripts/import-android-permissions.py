#!/usr/bin/env python3
"""從 Android 9 的系統清單匯出權限保護等級，不授予任何權限。"""
import argparse
import hashlib
from pathlib import Path
from xml.etree import ElementTree

# android-9.0.0_r1 的 core/res/AndroidManifest.xml 及 core/java/android/content/pm/PermissionInfo.java
SHA256 = "852611e4731db36977f6a090cc0cab9dc97980d70a1891403cb0ed718928e82d"
ANDROID = "{http://schemas.android.com/apk/res/android}"
LEVELS = {
    "normal": 0, "dangerous": 1, "signature": 2, "privileged": 0x10, "development": 0x20,
    "appop": 0x40, "pre23": 0x80, "installer": 0x100, "verifier": 0x200,
    "preinstalled": 0x400, "setup": 0x800, "instant": 0x1000, "runtime": 0x2000,
    "vendorPrivileged": 0x8000, "textClassifier": 0x10000,
}


def export(manifest):
    data = manifest.read_bytes()
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("Android 9 系統清單版本不符")
    rows = {}
    for item in ElementTree.fromstring(data).findall("permission"):
        name = item.attrib[ANDROID + "name"]
        protection = 0
        for word in item.get(ANDROID + "protectionLevel", "normal").split("|"):
            protection |= LEVELS[word]
        group = item.get(ANDROID + "permissionGroup", "")
        if name in rows:
            raise ValueError(f"權限重複 {name}")
        rows[name] = f"{name}\t{protection}\t{group or '-'}\n"
    return "".join(rows[name] for name in sorted(rows))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--output", type=Path,
                        default=Path(__file__).resolve().parents[1] / "assets/android-permissions.tsv")
    args = parser.parse_args()
    args.output.write_text(export(args.manifest), encoding="utf-8")
