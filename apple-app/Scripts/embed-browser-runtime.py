"""保留使用者的原始封裝，依平台與可用解壓庫選擇打包方式。"""
import gzip
from pathlib import Path
import shutil
import sys
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from browser_archive import digest
from pack_runtime import copy_archive, stage_compact


def same_tar(source, previous):
    # 不能只依據舊建置的摘要重用檔案。逐段比對完整 tar，包含中繼資料和結尾。
    try:
        with gzip.open(source, "rb") as left, gzip.open(previous, "rb") as right:
            while chunk := left.read(256 * 1024):
                if right.read(len(chunk)) != chunk:
                    return False
            return not right.read(1)
    except (OSError, EOFError, zlib.error):
        return False


def stage(source, previous, work, library_path=None):
    if not source.is_file():
        return
    if library_path is not None and stage_compact(source, previous, work, "BrowserRuntime", library_path):
        return
    archive = work / "BrowserRuntime.tar.gz"
    with source.open("rb") as stream:
        header = stream.read(10)
    # gzip 的 XFL 4 代表快速壓縮。新封裝、其他壓縮設定都直接沿用。
    if header[:3] != b"\x1f\x8b\x08" or header[8:9] != b"\x04":
        copy_archive(source, archive)
        return
    original = digest(source)
    old = previous / archive.name
    if not old.is_symlink() and old.is_file() and old.stat().st_size < source.stat().st_size:
        copy_archive(old, archive)
        if not same_tar(source, archive):
            archive.unlink()
    if not archive.exists():
        with gzip.open(source, "rb") as data, archive.open("xb") as output:
            with gzip.GzipFile(filename="", fileobj=output, mode="wb", compresslevel=6, mtime=0) as packed:
                shutil.copyfileobj(data, packed, 256 * 1024)
    if archive.stat().st_size + 4096 >= source.stat().st_size:
        archive.unlink()
        copy_archive(source, archive)
        return
    if digest(source) != original:
        raise ValueError("封裝期間瀏覽器來源變動，請重新建置")
    (work / "BrowserRuntime.sha256").write_text(f"{digest(archive)} {original}\n", encoding="ascii")


if __name__ == "__main__":
    stage(*(Path(arg) for arg in sys.argv[1:]))
