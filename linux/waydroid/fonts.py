"""由本機 Android 映像匯出原始字型，核對清單與長度。只保留同目錄的別名。"""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def export(image, dest):
    listing = subprocess.check_output(["debugfs","-R","ls -p /system/fonts",str(image)],text=True)
    entries = {}
    for row in listing.splitlines():
        if not row.startswith("/"):
            continue
        _, inode, attrs, uid, gid, name, size, _ = row.split("/")
        if name in (".", "..") or not name:
            continue
        if not name.endswith((".otf", ".ttc", ".ttf")) or not attrs.startswith(("100", "120")):
            raise ValueError(f"無法共用 {name}")
        entries[name] = int(size) if attrs.startswith("100") else None
    if not {"Roboto-Regular.ttf", "NotoSansCJK-Regular.ttc"} <= entries.keys():
        raise ValueError("映像未提供 Android 主要字型")
    with tempfile.TemporaryDirectory(dir=dest) as temp:
        path = Path(temp)
        # debugfs 保留 Android uid 的操作在 macOS 一般使用者身分可能失敗，逐份另驗內容。
        subprocess.run(["debugfs","-R","rdump /system/fonts .",str(image.resolve())],cwd=path,
                       check=True, capture_output=True)
        source = path / "fonts"
        if set(entries) != {p.name for p in source.iterdir()}:
            raise ValueError("匯出的字型清單不完整")
        manifest = []
        for name, size in sorted(entries.items()):
            file = source / name
            if size is None:
                if not file.is_symlink() or entries.get(os.readlink(file)) is None:
                    raise ValueError("不安全的字型連結")
            elif file.is_symlink() or file.stat().st_size != size or not 1024 <= size <= 32*1024*1024:
                raise ValueError(f"字型大小異常 {name}")
            else:
                file.chmod(0o444)
            manifest.append(hashlib.sha256(file.read_bytes()).hexdigest()+"  "+name+"\n")
        manifest = "".join(manifest).encode()
        catalog = dest / ("fonts-" + hashlib.sha256(manifest).hexdigest())
        if not catalog.exists():
            source.rename(catalog)
        for name in ("font-list", "font-source"):
            new = path / name
            new.write_bytes(manifest if name=="font-list" else catalog.name.encode())
            new.replace(dest / name)
        print(f"已準備 {len(entries)} 項 Android 字型及別名")


if __name__ == "__main__":
    export(Path(sys.argv[1]),Path(sys.argv[2]))
