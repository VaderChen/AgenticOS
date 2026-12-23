"""核對 Mac 目錄和 iPad 封存檔的繪圖加速資料來源。"""
import hashlib
from pathlib import Path
import runpy
import sys
import tarfile
import tempfile

load = runpy.run_path(str(Path(__file__).with_name("prepare-orb-blitter.py")))["profile_inputs"]


def check(root, archive):
    direct, fonts = load(root)
    packed, archived = load(archive)
    assert direct == packed and list(fonts.items()) == list(archived.items())
    return fonts


with tempfile.TemporaryDirectory() as folder:
    base = Path(folder)
    root = base / "root"
    archive = base / "rootfs.tar.gz"
    desktop = root / "opt/agenticos/agenticos-desktop"
    desktop.parent.mkdir(parents=True)
    desktop.write_bytes(b"desktop")
    directory = root / "usr/share/fonts/agenticos"
    directory.mkdir(parents=True)
    data = b"\x00\x01" + b"\x00" * (600 * 1024)
    (directory / "test.ttf").write_bytes(data)
    (directory / "short.ttf").write_bytes(data[:100])
    (directory / "wrong.ttf").write_bytes(b"z" * len(data))
    (directory / "nested").mkdir()
    (directory / "nested/test.ttf").write_bytes(data)
    (directory / "alias.ttf").symlink_to(directory / "test.ttf")
    (base / "external.ttf").write_bytes(data)
    (directory / "external.ttf").symlink_to(base / "external.ttf")
    with tarfile.open(archive, "w:gz") as files:
        files.add(root, arcname=".")
    assert check(root, archive) == {
        "/usr/share/fonts/agenticos/test.ttf": {"length": len(data), "sha256": hashlib.sha256(data).hexdigest()}}
    desktop.unlink()
    desktop.symlink_to(base / "external.ttf")
    with tarfile.open(archive, "w:gz") as files:
        files.add(root, arcname=".")
    for source in (root, archive):
        try:
            load(source)
        except ValueError:
            continue
        raise AssertionError("不可載入桌面符號連結")

if len(sys.argv) == 3:
    fonts = check(Path(sys.argv[1]), Path(sys.argv[2]))
    print(f"桌面執行檔與 {len(fonts)} 份字型一致")
print("目錄及壓縮檔來源、字型篩選與連結檢查通過")
