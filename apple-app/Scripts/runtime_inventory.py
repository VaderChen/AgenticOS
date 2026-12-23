"""從即將簽入 App 的封裝產生逐檔清單。原始套件和使用者目錄不參與清單編輯。"""
import hashlib
import json
from pathlib import Path, PurePosixPath
import sys


def relative(name):
    path = PurePosixPath(name)
    if path.is_absolute() or ".." in path.parts or not path.parts or "\0" in name:
        raise ValueError("路徑無法安全重建")
    return path.as_posix()


def records(archive, mesa):
    from runtime_archive import members, open_tar
    directories, files, links = {}, {}, {}
    with open_tar(archive, gzip_mode="r|gz") as release:
        for item in members(release):
            if item.isdir() and not PurePosixPath(item.name).parts and not mesa:
                continue
            name = relative(item.name)
            for parent in PurePosixPath(name).parents:
                if parent.parts:
                    directories.setdefault(str(parent), None)
            if name in files or name in links or (name in directories and not item.isdir()):
                raise ValueError("套件含衝突項目")
            if item.isfile() and item.mode in (0o644, 0o755):
                checksum = hashlib.sha256()
                with release.extractfile(item) as stream:
                    for part in iter(lambda: stream.read(128 * 1024), b""):
                        checksum.update(part)
                files[name] = ["f", name, item.size, item.mode, item.mtime, checksum.hexdigest()]
            elif not mesa and item.isdir():
                directories[name] = item.mtime
            elif not mesa and item.issym() and relative(item.linkname) == item.linkname:
                links[name] = item.linkname
            else:
                raise ValueError("含需由原解包程式處理的項目")
    if not files or set(directories).intersection(files.keys() | links.keys()):
        raise ValueError("清單為空或目錄衝突")
    # 大檔先驗證。所有連結最後才建立，不用跟隨任何環境裡的連結。
    for name in sorted(directories):
        yield ["d", name, directories[name]]
    yield from sorted(files.values(), key=lambda record: -record[2])
    for name, target in links.items():
        yield ["l", name, target]


def generate(modules, name, legacy):
    from browser_archive import checksums, digest, preferred, revision
    catalog = modules / (name + ".files")
    catalog.unlink(missing_ok=True)
    archive = preferred(modules / legacy, name)
    if not archive.is_file():
        return
    mesa = name == "mesa-runtime"
    if mesa:
        embedded, version = checksums(modules / (name + ".sha256"), legacy=archive.suffix != ".zst")
        if digest(archive) != embedded:
            raise ValueError("Mesa 封裝與摘要不符")
    else:
        version = revision(archive)
    try:
        payload = b"".join((json.dumps(row, separators=(",", ":"), allow_nan=False) + "\n").encode("ascii")
                           for row in records(archive, mesa))
    except ValueError as error:
        print(f"{name} 沿用完整解包。{error}", file=sys.stderr)
        return
    checksum = hashlib.sha256(payload).hexdigest()
    catalog.write_bytes(f"1 {version} {checksum}\n".encode("ascii") + payload)


if __name__ == "__main__":
    folder = Path(sys.argv[1]).resolve(strict=True)
    sys.path.insert(0, str(folder))
    generate(folder, "BrowserRuntime", "BrowserRuntime.tar.gz")
    generate(folder, "mesa-runtime", "mesa-runtime.tgz")
