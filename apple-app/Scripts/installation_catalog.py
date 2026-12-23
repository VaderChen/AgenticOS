"""從已驗章的發行內容建立安裝清單，不包含機器識別資料或使用者檔案。"""

import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import posixpath
import stat
import sys
import tarfile


def digest(stream):
    sha = hashlib.sha256()
    for block in iter(lambda: stream.read(256 * 1024), b""):
        sha.update(block)
    return sha.hexdigest()


def directory_entries(root):
    for path in root.rglob("*"):
        name = path.relative_to(root).as_posix()
        info = path.lstat()
        mode = stat.S_IMODE(info.st_mode)
        if stat.S_ISLNK(info.st_mode):
            yield name, os.readlink(path)
        elif stat.S_ISDIR(info.st_mode) and mode == 0o755:
            yield name, None
        elif stat.S_ISREG(info.st_mode) and info.st_nlink == 1 and mode in (0o644, 0o755):
            with path.open("rb") as stream:
                yield name, dict(mode=mode, size=info.st_size, modified=int(info.st_mtime), sha256=digest(stream))
        else:
            raise ValueError(name)


def archive_entries(archive):
    # iPad 的 unpack_embedded 把客體絕對連結改成同一根目錄下的相對連結。
    with tarfile.open(archive, "r|gz") as files:
        for entry in files:
            path = PurePosixPath(entry.name)
            if not path.parts and entry.isdir():
                continue
            if path.is_absolute() or ".." in path.parts:
                raise ValueError(entry.name)
            name = path.as_posix()
            if entry.issym():
                link = entry.linkname
                if link.startswith("/"):
                    link = posixpath.join(posixpath.relpath(".", str(path.parent)), link.lstrip("/"))
                yield name, link
            elif entry.isdir():
                yield name, None
            elif entry.isfile() and entry.mode in (0o644, 0o755):
                with files.extractfile(entry) as stream:
                    yield name, dict(mode=entry.mode, size=entry.size, modified=int(entry.mtime), sha256=digest(stream))
            else:
                raise ValueError(name)


def catalog(resources, root=None):
    release = json.loads((resources / "linux-release.json").read_text())
    if root:
        packages = {}
        if sorted(release["packages"]) != sorted(p.name for p in resources.glob("*.apk")):
            raise ValueError("封裝套件與清單不符")
        for name in release["packages"]:
            with (resources / name).open("rb") as stream:
                packages[name] = digest(stream)
        entries = directory_entries(root)
    else:
        packages = {"rootfs.tar.gz": release["rootfsSHA256"]}
        entries = archive_entries(resources / "rootfs.tar.gz")
    directories, links, files = [], {}, {}
    for name, item in entries:
        if item is None:
            directories.append(name)
        elif isinstance(item, str):
            links[name] = item
        else:
            files[name] = item
    for name, key in (("agenticos-desktop", "desktopSHA256"), ("agenticos", "serviceSHA256")):
        if files["opt/agenticos/" + name]["sha256"] != release[key]:
            raise ValueError("執行檔與發行版不符")
    return dict(format=1, packages=packages, directories=sorted(directories), files=files, links=links)


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    output = folder / "installation-files.json"
    try:
        data = catalog(folder, Path(sys.argv[2]) if len(sys.argv) > 2 else None)
    except (ValueError, KeyError) as error:
        output.unlink(missing_ok=True)
        print(f"套件無法建立共享清單，安裝時將依原方式解包。{error}", file=sys.stderr)
    else:
        content = (json.dumps(data, ensure_ascii=False, sort_keys=True, separators=(",", ":")) + "\n").encode()
        output.write_bytes(content)
        # 只更新輸出 App 中的清單。建置快取及發行來源維持原狀。
        manifest = folder / "linux-release.json"
        release = json.loads(manifest.read_text())
        release["installationCatalogSHA256"] = hashlib.sha256(content).hexdigest()
        manifest.write_text(json.dumps(release, sort_keys=True) + "\n")
