"""從同一工作區的相符檔案建立獨立 Linux 執行環境。只信任 App 隨附的清單。"""
import ctypes
import json
import os
from pathlib import Path
import stat
import sys
import tempfile

from browser_archive import digest_stream

# Darwin sys/fcntl.h 和 sys/clonefile.h。每層都拒絕連結，包括候選環境本身。
NOFOLLOW_ANY = 0x20000000
CLONE_NOOWNERCOPY = 2
READ = os.O_RDONLY | os.O_NONBLOCK | NOFOLLOW_ANY
DIRECTORY = READ | os.O_DIRECTORY


def locations(profile, relative, mesa, version):
    """先查本環境的另一個客體，再查同一工作區內的安裝。自訂目錄不掃描相鄰目錄。"""
    if mesa:
        names = [Path(base) / "opt/agenticos" / ("mesa-" + version) for base in ("linux-root", "Browser")]
    else:
        names = [Path("Browser") / ("runtime-" + version)]
    if relative not in names:
        return
    for name in names:
        if name != relative:
            yield profile / name

    def installation(value):
        return (len(value) == 36 and value[8] == value[13] == value[18] == value[23] == "-"
                and sum(c in "0123456789abcdefABCDEF" for c in value) == 32)

    if installation(profile.name):
        with os.scandir(profile.parent) as entries:
            for entry in entries:
                if entry.name != profile.name and installation(entry.name):
                    for name in names:
                        yield Path(entry.path) / name


def safe(name):
    if not isinstance(name, str) or "\0" in name or any(part in ("", ".", "..") for part in name.split("/")):
        raise ValueError("清單路徑無效")
    return name


def valid_file(fd, size, mode):
    info = os.fstat(fd)
    return (info.st_mode == stat.S_IFREG | mode and info.st_size == size
            and info.st_uid == os.geteuid() and info.st_nlink == 1 and not info.st_flags)


def copy_file(source, output, row, mode, buffer, clone, attributes, preserve_times):
    _, name, size, permission, modified, expected = row
    if permission not in (0o644, 0o755):
        raise ValueError("檔案權限無效")
    mode = mode if mode is not None else permission
    source_file = os.open(name, READ, dir_fd=source)
    try:
        if not valid_file(source_file, size, mode) or clone(source_file, output, os.fsencode(name), CLONE_NOOWNERCOPY):
            raise ValueError("無法複製執行檔案")
    finally:
        os.close(source_file)
    # 只核對實際複本。準備期間若其他環境改寫原件，不會在核對完成後混入變動。
    with os.fdopen(os.open(name, READ, dir_fd=output), "rb", buffering=0) as item:
        fd = item.fileno()
        if not valid_file(fd, size, mode) or not attributes(fd) or digest_stream(item, buffer) != expected:
            raise ValueError("執行檔案與封裝不符")
        os.utime(fd, (modified, modified) if preserve_times else None)


def populate(catalog, source, output, mesa, version, clone, attributes):
    import tarfile
    preserve_times = not mesa and hasattr(tarfile, "data_filter")
    directory_times = []
    # Mesa 的原解包程序以一般建立檔案的權限寫入，沿用本次實際 umask。
    mode = None
    if mesa:
        fd = os.open(".mode", os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o666, dir_fd=output)
        try:
            mode = stat.S_IMODE(os.fstat(fd).st_mode)
        finally:
            os.close(fd)
        os.unlink(".mode", dir_fd=output)

    with catalog.open("rb") as manifest, memoryview(bytearray(64 * 1024)) as buffer:
        format_id, revision, checksum = manifest.readline(160).decode("ascii").split()
        start = manifest.tell()
        if format_id != "1" or revision != version or digest_stream(manifest, buffer) != checksum:
            raise ValueError("清單與執行環境不符")
        manifest.seek(start)
        links = False
        copied = False
        while line := manifest.readline(8193):
            if len(line) > 8192:
                raise ValueError("清單項目過長")
            row = json.loads(line)
            name = safe(row[1])
            if row[0] == "d" and not links:
                os.mkdir(name, dir_fd=output)
                if preserve_times and row[2] is not None:
                    directory_times.append((name, row[2]))
            elif row[0] == "f" and not links:
                copy_file(source, output, row, mode, buffer, clone, attributes, preserve_times)
                copied = True
            elif row[0] == "l" and not mesa:
                links = True
                os.symlink(safe(row[2]), name, dir_fd=output)
            else:
                raise ValueError("清單項目無效")
        if not copied:
            raise ValueError("清單缺少一般檔案")
    for name, modified in reversed(directory_times):
        os.utime(name, (modified, modified), dir_fd=output, follow_symlinks=False)


def clone_runtime(profile, target, modules, version, *, mesa=False):
    """僅在原封裝已核對且目標尚未安裝時呼叫。任何失敗均捨棄整批，交回原解包流程。"""
    if sys.platform not in ("darwin", "ios") or not profile:
        return False
    catalog = modules / ("mesa-runtime.files" if mesa else "BrowserRuntime.files")
    if not catalog.is_file() or catalog.is_symlink():
        return False
    try:
        from native_memory import _clone
        if _clone is None:
            return False
        flist = ctypes.CDLL(None).flistxattr
        flist.argtypes = (ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int)
        flist.restype = ctypes.c_ssize_t
        allowed = b"com.apple.provenance\0"
        names = ctypes.create_string_buffer(len(allowed))

        def attributes(fd):
            length = flist(fd, names, len(allowed), 0)
            return length == 0 or (length == len(allowed) and names.raw == allowed)
        relative = target.relative_to(profile)
        for location in locations(profile.resolve(strict=True), relative, mesa, version):
            try:
                source = os.open(location, DIRECTORY)
            except OSError:
                continue
            try:
                with tempfile.TemporaryDirectory(dir=target.parent) as folder:
                    staging = Path(folder) / "root"
                    staging.mkdir(mode=0o700 if not mesa else 0o777)
                    output = os.open(staging, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
                    try:
                        populate(catalog, source, output, mesa, version, _clone, attributes)
                    finally:
                        os.close(output)
                    staging.rename(target)
                    return True
            except (OSError, ValueError):
                continue
            finally:
                os.close(source)
    except (OSError, ValueError, TypeError, IndexError, KeyError, AttributeError, ImportError, OverflowError, NotImplementedError):
        pass
    return False
