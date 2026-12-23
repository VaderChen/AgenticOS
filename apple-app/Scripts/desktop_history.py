"""保留可直接讀取的歷代桌面 ELF，在支援的檔案系統上透明壓縮。"""
import hashlib
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def store_desktop(source, target, checksum):
    # 來源已經過 SHA-256 核對。只有內容相同、配置區塊變少才採用壓縮檔。
    if sys.platform == "darwin":
        with tempfile.TemporaryDirectory(dir=target.parent) as work:
            packed = Path(work) / target.name
            try:
                subprocess.run(["/usr/bin/ditto", "--noclone", "--hfsCompression", source, packed], check=True)
                if packed.stat().st_blocks < source.stat().st_blocks:
                    digest = hashlib.sha256()
                    with packed.open("rb") as stream:
                        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                            digest.update(chunk)
                    if digest.hexdigest() == checksum:
                        os.replace(packed, target)
                        return
            except (OSError, subprocess.CalledProcessError):
                pass
    os.replace(source, target)
