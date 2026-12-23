"""以封裝前的摘要識別 Linux 資源，調整壓縮不會重複解開執行環境。"""
from functools import lru_cache
import hashlib
from pathlib import Path


def digest_stream(stream, buffer):
    value = hashlib.sha256()
    while size := stream.readinto(buffer):
        value.update(buffer[:size])
    return value.hexdigest()


def digest(path):
    with path.open("rb") as stream, memoryview(bytearray(64 * 1024)) as buffer:
        return digest_stream(stream, buffer)


def preferred(legacy, name):
    compact = legacy.with_name(name + ".tar.zst")
    return compact if compact.is_file() else legacy


def checksums(path, *, legacy=False):
    # 兩份摘要都隨 App 簽署。原始摘要只用於安裝目錄，解開前另核對內附檔案。
    fields = path.read_text(encoding="ascii").split()
    if legacy and len(fields) == 1:
        fields *= 2
    if len(fields) != 2 or any(len(h) != 64 or any(c not in "0123456789abcdef" for c in h) for h in fields):
        raise ValueError("執行環境的封裝摘要無效")
    return fields


def identity(archive):
    info = archive.stat()
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


@lru_cache(maxsize=2)
def verified_digest(archive, key):
    value = digest(archive)
    if identity(archive) != key:
        raise ValueError("檢查期間資源已變動")
    return value


def revision(archive):
    archive = Path(archive)
    receipt = archive.with_name("BrowserRuntime.sha256")
    # 同一程序重開瀏覽器時，檔案及其識別資訊均未變動才可沿用已核對的摘要。
    actual = verified_digest(archive, identity(archive))
    if archive.suffix != ".zst" and not receipt.exists():
        return actual
    embedded, original = checksums(receipt)
    if embedded != actual:
        raise ValueError("瀏覽器執行環境與封裝摘要不符")
    return original
