"""將使用者已解開的可信 ARM64 Linux Chrome、X11 與相依庫封裝供本機使用。"""
import argparse
import gzip
import os
import tempfile
from pathlib import Path
import tarfile


def package(root, output):
    root = root.resolve(strict=True)
    for path in ("opt/google/chrome/chrome", "usr/bin/Xtigervnc", "usr/bin/xkbcomp",
                 "usr/lib/ld-linux-aarch64.so.1"):
        binary = (root / path).resolve(strict=True)
        if not binary.is_relative_to(root):
            raise ValueError(path)
        with binary.open("rb") as stream:
            header = stream.read(20)
        if header[:6] != b"\x7fELF\x02\x01" or header[18:] != b"\xb7\0":
            raise ValueError(f"需要 ARM64 ELF {path}")

    def checked(member):
        path = root / member.name
        if not path.resolve().is_relative_to(root) or not (member.isfile() or member.isdir() or member.issym()):
            raise ValueError(member.name)
        if member.issym() and member.linkname.startswith("/"):
            raise ValueError(f"請改用相對連結 {member.name}")
        member.uid = member.gid = 0
        member.uname = member.gname = ""
        member.mode &= 0o755
        return member

    if output.resolve().is_relative_to(root):
        raise ValueError("輸出必須放在來源目錄外")
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        archive = Path(work) / "BrowserRuntime.tar.gz"
        with archive.open("xb") as output_file, \
                gzip.GzipFile(filename="", fileobj=output_file, mode="wb", compresslevel=6, mtime=0) as compressed, \
                tarfile.open(fileobj=compressed, mode="w|") as tar:
            for path in ("usr/bin/Xtigervnc", "usr/bin/xkbcomp", "usr/bin/dash", "usr/bin/sh",
                         "usr/lib/ld-linux-aarch64.so.1", "usr/lib/aarch64-linux-gnu",
                         "usr/share/X11", "usr/share/fonts", "opt/google/chrome",
                         "etc/fonts", "etc/passwd", "etc/group", "etc/nsswitch.conf"):
                tar.add(root / path, arcname=path, filter=checked)
            if (root / "usr/lib/os-release").is_file():
                tar.add(root / "usr/lib/os-release", arcname="usr/lib/os-release", filter=checked)
        # 完成後才建立輸出，不覆蓋使用者既有的檔案。
        os.link(archive, output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    package(args.root, args.output)
