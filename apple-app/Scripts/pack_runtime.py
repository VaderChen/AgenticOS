"""在 Mac 封裝階段縮小 Linux 資源，安裝識別碼沿用原始 gzip 的摘要。"""
import ctypes as c
import gzip
import io
import os
from pathlib import Path
import shutil
import stat
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from browser_archive import digest
from runtime_archive import BLOCK, WINDOW_LOG, Buffer, ZstdReader, bind


def clone_archive(source, target):
    """暫存封裝和原件各有獨立檔案編號。只共用普通資料檔的未改動區塊。"""
    if sys.platform != "darwin":
        return False
    libc = c.CDLL(None)
    clone = getattr(libc, "fclonefileat", None)
    if clone is None:
        return False
    clone.argtypes = (c.c_int, c.c_int, c.c_char_p, c.c_uint32)
    attributes = libc.flistxattr
    attributes.argtypes = (c.c_int, c.c_void_p, c.c_size_t, c.c_int)
    attributes.restype = c.c_ssize_t
    try:
        fd = os.open(source, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    except OSError:
        return False
    try:
        info = os.fstat(fd)
        # 避免把來源的特殊權限、資源分支或自訂屬性帶入簽章。
        if info.st_mode != stat.S_IFREG | 0o644 or info.st_flags:
            return False
        allowed = b"com.apple.provenance\0"
        names = c.create_string_buffer(len(allowed))
        length = attributes(fd, names, len(names), 0)
        if length and (length != len(allowed) or names.raw != allowed):
            return False
        # Darwin 的 AT_FDCWD 與 CLONE_NOOWNERCOPY。不複製來源的 ACL。
        return clone(fd, -2, os.fsencode(target), 2) == 0
    finally:
        os.close(fd)


def copy_archive(source, target):
    if not clone_archive(source, target):
        shutil.copyfile(source, target)


def compress(source, output, library):
    create = bind(library, "createCCtx", result=c.c_void_p)
    free = bind(library, "freeCCtx", c.c_void_p)
    setting = bind(library, "CCtx_setParameter", c.c_void_p, c.c_int, c.c_int)
    encode = bind(library, "compressStream2", c.c_void_p, c.POINTER(Buffer), c.POINTER(Buffer), c.c_int)
    failed = bind(library, "isError", c.c_size_t, result=c.c_uint)
    context = create()
    if not context:
        raise MemoryError("無法配置壓縮緩衝區")
    try:
        # zstd.h 的壓縮等級、滑動視窗、雜湊表、鏈表和內容校驗碼。
        for key, value in ((100, 12), (101, WINDOW_LOG), (102, 19), (103, 19), (201, 1)):
            if failed(setting(context, key, value)):
                raise ValueError("不支援指定的封裝參數")
        raw, packed = bytearray(BLOCK), bytearray(BLOCK)
        incoming = Buffer(c.addressof(c.c_char.from_buffer(raw)), 0, 0)
        outgoing = Buffer(c.addressof(c.c_char.from_buffer(packed)), BLOCK, 0)
        with gzip.open(source, "rb") as stream, output.open("xb") as target:
            while True:
                incoming.size = stream.readinto(raw)
                incoming.pos = 0
                while True:
                    outgoing.pos = 0
                    # ZSTD_e_continue，最後一段改用 ZSTD_e_end 直到所有輸出均已寫入。
                    left = encode(context, c.byref(outgoing), c.byref(incoming), 0 if incoming.size else 2)
                    if failed(left):
                        raise ValueError("壓縮資源失敗")
                    if outgoing.pos:
                        target.write(memoryview(packed)[:outgoing.pos])
                    if not incoming.size and not left:
                        return
                    if incoming.size and incoming.pos == incoming.size:
                        break
    finally:
        free(context)


def identical(source, packed, library):
    # 就算是重用上一版 App 的檔案，也要逐塊比對完整資料，不能只靠舊摘要。
    with gzip.open(source, "rb") as original, packed.open("rb") as frame:
        with io.BufferedReader(ZstdReader(frame, library), BLOCK) as decoded:
            while block := original.read(BLOCK):
                if decoded.read(len(block)) != block:
                    return False
            return not decoded.read(1)


def stage_compact(source, previous, work, name, library_path, expected=None):
    if not source.is_file() or not library_path.is_file():
        return False
    try:
        library = c.CDLL(str(library_path.resolve()))
        for fn in ("ZSTD_compressStream2", "ZSTD_DCtx_setParameter", "ZSTD_CCtx_setParameter"):
            getattr(library, fn)
    except (OSError, AttributeError):
        return False
    original = digest(source)
    if expected is not None and original != expected:
        raise ValueError("資源與來源摘要不同")
    packed = work / (name + ".tar.zst")
    prior = previous / packed.name
    if not prior.is_symlink() and prior.is_file() and prior.stat().st_size < source.stat().st_size:
        copy_archive(prior, packed)
        try:
            reusable = identical(source, packed, library)
        except (ValueError, EOFError):
            reusable = False
        if not reusable:
            packed.unlink()
    if not packed.exists():
        compress(source, packed, library)
        if not identical(source, packed, library):
            raise ValueError("壓縮後的資源與原始內容不同")
    if packed.stat().st_size + 4096 >= source.stat().st_size:
        packed.unlink()
        return False
    if digest(source) != original:
        raise ValueError("打包期間資源變動，請重新建置")
    (work / (name + ".sha256")).write_text(f"{digest(packed)} {original}\n", encoding="ascii")
    return True


def stage_mesa(source, previous, work, library_path):
    archive = source / "mesa-runtime.tgz"
    receipt = source / "mesa-runtime.sha256"
    if not stage_compact(archive, previous, work, "mesa-runtime", library_path,
                         receipt.read_text(encoding="ascii").strip()):
        copy_archive(archive, work / archive.name)
        shutil.copyfile(receipt, work / receipt.name)


if __name__ == "__main__":
    stage_mesa(*(Path(arg) for arg in sys.argv[1:]))
