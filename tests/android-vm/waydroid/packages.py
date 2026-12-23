#!/usr/bin/env python3
"""把本機已簽署的 APK 或同一套件的 XAPK 分包整理到唯讀測試磁碟。"""

import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile


def inspect(path):
    badging = subprocess.check_output(["aapt2", "dump", "badging", path], text=True)
    package = re.search(r"^package: name='([A-Za-z0-9_.]+)' versionCode='(\d+)' versionName='([^']*)'", badging, re.M)
    if not package:
        raise ValueError(f"無法確認套件名稱或版本 {path}")
    verified = subprocess.check_output([
        "apksigner", "verify", "--min-sdk-version", "33", "--max-sdk-version", "33",
        "--print-certs", path], text=True)
    certs = re.findall(r"^Signer .*certificate SHA-256 digest: (\w+)", verified, re.M)
    if not certs:
        raise ValueError(f"沒有簽署者 {path}")
    with zipfile.ZipFile(path) as apk:
        abis = sorted({n.split("/")[1] for n in apk.namelist() if re.fullmatch(r"lib/[^/]+/[^/]+\.so", n)})
    return package.groups(), sorted(certs), abis


def unpack(source, root, key):
    if source.suffix.lower() == ".apk":
        path = root / f"{key}-00.apk"
        path.symlink_to(source.resolve(strict=True))
        return [path]
    if source.suffix.lower() != ".xapk":
        raise ValueError(f"未支援的檔案 {source}")
    paths = []
    with zipfile.ZipFile(source) as archive:
        if any(n.lower().endswith(".obb") for n in archive.namelist()):
            raise ValueError("測試機未設定 OBB 資料匯入")
        files = [i for i in archive.infolist() if i.filename.lower().endswith(".apk")]
        if not 1 <= len(files) <= 99 or sum(i.file_size for i in files) > 2 * 1024**3:
            raise ValueError("XAPK 分包數或解壓容量超出測試磁碟限制")
        for index, member in enumerate(files):
            # 不採用封存檔中的路徑，所有名稱都由測試程式產生。
            path = root / f"{key}-{index:02}.apk"
            with archive.open(member) as src, path.open("xb") as dst:
                shutil.copyfileobj(src, dst, 1024**2)
            paths.append(path)
    return paths


def stage(root, out, sources):
    records = []
    files = []
    for index, source in enumerate(sources, 1):
        key = f"app{index:02}"
        parts = unpack(source, root, key)
        infos = [inspect(p) for p in parts]
        (name, code, _), certs, _ = infos[0]
        # 密度與 ABI 分包的 versionName 可留空，安裝時以 versionCode 識別版本。
        version = next((meta[2] for meta, _, _ in infos if meta[2]), "")
        if any(meta[:2] != (name, code) or signer != certs for meta, signer, _ in infos[1:]):
            raise ValueError(f"{source} 的套件、版本或簽署者不一致")
        abis = sorted({abi for _, _, arch in infos for abi in arch})
        size = sum(part.stat().st_size for part in parts)
        records.append(dict(key=key, file=source.name, package=name, code=code, version=version,
                            abis=abis, signers=certs, count=len(parts), size=size))
        files.extend(parts)
        print(key, name, code, abis, flush=True)
    (out / "packages.json").write_text(json.dumps(records, ensure_ascii=False, indent=2) + "\n")
    listing = root / "packages.tsv"
    listing.write_text("".join("{key}\t{package}\t{size}\n".format(**row) for row in records))
    files.append(listing)
    blocks = sum(path.stat().st_size for path in files) // 4096
    subprocess.run(["mke2fs", "-q", "-t", "ext4", "-b", "4096", "-O", "^has_journal",
                    "-m0", "-L", "apps", "apps.img", str(blocks + blocks // 10 + 16384)],
                   cwd=root, check=True)
    commands = "".join(f"write {path.name} /{path.name}\n" for path in files)
    subprocess.run(["debugfs", "-w", "-f", "-", "apps.img"], cwd=root, input=commands,
                   text=True, check=True, stdout=subprocess.DEVNULL)
    for path in files:
        with subprocess.Popen(["debugfs", "-R", f"cat /{path.name}", "apps.img"], cwd=root,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as reader:
            match = subprocess.run(["cmp", path, "-"], stdin=reader.stdout)
            if match.returncode or reader.wait():
                raise ValueError(f"測試磁碟內容不符 {path.name}")


if __name__ == "__main__":
    stage(Path(sys.argv[1]).resolve(), Path(sys.argv[2]), list(map(Path, sys.argv[3:])))
