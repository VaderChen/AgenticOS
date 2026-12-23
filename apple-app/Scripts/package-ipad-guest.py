#!/usr/bin/env python3
"""將已準備的 ARM64 發行包裝入 iPad App，保留舊桌面的加速資料。"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

from desktop_history import store_desktop


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def manifest(folder):
    path = folder / "linux-release.json"
    return json.loads(path.read_text()) if path.is_file() else {}


def keep_desktop(guest, history):
    old = manifest(guest)
    checksum = old.get("desktopSHA256")
    if not checksum:
        return
    target = history / (checksum + ".elf")
    if len(checksum) != 64 or any(c not in "0123456789abcdef" for c in checksum):
        raise ValueError("舊桌面 ELF 雜湊格式無效")
    if target.is_file() and digest(target) == checksum:
        return
    archive = guest / "rootfs.tar.gz"
    if digest(archive) != old["rootfsSHA256"]:
        raise ValueError("舊資料包雜湊不符")
    history.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive, "r:gz") as files:
        member = files.getmember("./opt/agenticos/agenticos-desktop")
        if not member.isfile():
            raise ValueError("舊桌面不是一般檔案")
        with tempfile.NamedTemporaryFile(dir=history, delete=False) as saved:
            path = Path(saved.name)
            try:
                shutil.copyfileobj(files.extractfile(member), saved)
                saved.flush()
                if digest(path) != checksum:
                    raise ValueError("舊桌面 ELF 雜湊不符")
                store_desktop(path, target, checksum)
            finally:
                path.unlink(missing_ok=True)


def package(shared, cached, output):
    release = manifest(shared)
    output.mkdir(parents=True, exist_ok=True)
    public_key = subprocess.check_output([
        "openssl", "rsa", "-pubin", "-in", shared / "keys/package.rsa.pub",
        "-RSAPublicKey_out", "-outform", "DER"
    ])
    apk = [shared / "extractor/apk", "--keys-dir", shared / "keys"]
    packages = [shared / name for name in release["packages"]]
    subprocess.run([*apk, "verify", *packages], check=True)
    for folder in (cached, output):
        try:
            keep_desktop(folder, shared.parent / "previous-desktops")
        except (OSError, ValueError, KeyError, EOFError, TypeError, tarfile.TarError) as error:
            print(f"略過舊桌面的加速資料：{error}", file=sys.stderr)

    for folder in (output, cached):
        try:
            old = manifest(folder)
            old.pop("installationCatalogSHA256", None)
            expected = old.pop("rootfsSHA256", None)
            if (old != release or not expected or (folder / "ota-public.der").read_bytes() != public_key or
                    digest(folder / "rootfs.tar.gz") != expected):
                continue
        except (OSError, ValueError):
            continue
        if folder != output:
            for name in ("rootfs.tar.gz", "ota-public.der", "linux-release.json"):
                shutil.copyfile(folder / name, output / name)
        return

    with tempfile.TemporaryDirectory(dir=output.parent) as temporary:
        stage = Path(temporary)
        root = stage / "root"
        root.mkdir()
        subprocess.run([*apk, "extract", "--no-chown", "--destination", root, *packages], check=True)
        for name, key in (("agenticos-desktop", "desktopSHA256"), ("agenticos", "serviceSHA256")):
            if digest(root / "opt/agenticos" / name) != release[key]:
                raise ValueError(f"已驗簽套件中的 {name} 與 ARM64 發行清單不符")
        archive = stage / "rootfs.tar.gz"
        subprocess.run(["bsdtar", "--format", "ustar", "-czf", archive, "-C", root, "."],
                       env=dict(os.environ, COPYFILE_DISABLE="1"), check=True)
        release["rootfsSHA256"] = digest(archive)
        (stage / "ota-public.der").write_bytes(public_key)
        (stage / "linux-release.json").write_text(json.dumps(release, sort_keys=True) + "\n")
        # 首次打包便保留已驗證的 ELF，下一版使用不同建置目錄時仍可加速現有安裝。
        keep_desktop(stage, shared.parent / "previous-desktops")
        for name in ("rootfs.tar.gz", "ota-public.der", "linux-release.json"):
            (stage / name).replace(output / name)


if __name__ == "__main__":
    package(*(Path(arg).resolve() for arg in sys.argv[1:]))
