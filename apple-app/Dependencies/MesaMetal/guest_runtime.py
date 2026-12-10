"""依鎖定的 Debian ARM64 套件建立 Linux 圖形函式庫資源。"""
import fcntl
import gzip
import hashlib
import json
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import urlopen
from panel_driver import build as build_driver, fingerprint as panel_fingerprint


def digest(path):
    with path.open("rb") as stream:
        value = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def build(kit):
    lock = Path(__file__).with_name("linux-arm64.json")
    cache = kit / "packages"
    cache.mkdir(exist_ok=True)
    archive = kit / "mesa-runtime.tgz"
    checksum = kit / "mesa-runtime.sha256"
    revision = hashlib.sha256(lock.read_bytes() + Path(__file__).read_bytes() + panel_fingerprint().encode()).hexdigest()
    marker = kit / "guest-revision"
    if (marker.exists() and marker.read_text() == revision and checksum.exists()
            and archive.exists() and digest(archive) == checksum.read_text().strip()):
        return
    with tempfile.TemporaryDirectory(dir=kit) as folder:
        temp = Path(folder)
        staging = temp / "root"
        staging.mkdir()
        for pkg in json.loads(lock.read_text()):
            name = pkg["package"]
            deb = cache / (pkg["sha256"] + ".deb")
            if not deb.is_file():
                try:
                    response = urlopen("https://deb.debian.org/debian/" + pkg["file"], timeout=120)
                except HTTPError as error:
                    if error.code != 404:
                        raise
                    response = urlopen("https://snapshot.debian.org/archive/debian/20261122T000000Z/"
                                       + pkg["file"], timeout=120)
                with response as remote:
                    with (temp / "download").open("wb") as target:
                        shutil.copyfileobj(remote, target)
                if digest(temp / "download") != pkg["sha256"]:
                    raise ValueError(name)
                (temp / "download").replace(deb)
            if digest(deb) != pkg["sha256"]:
                raise ValueError(f"套件驗證失敗 {name}")
            data = next(entry for entry in subprocess.check_output(["ar", "t", deb], text=True).split()
                        if entry.startswith("data.tar."))
            with (temp / "data.tar").open("wb") as output:
                subprocess.run(["ar", "p", deb, data], stdout=output, check=True)
            for member, paths in pkg["members"].items():
                first = staging / paths[0]
                first.parent.mkdir(exist_ok=True, parents=True)
                with first.open("wb") as output:
                    subprocess.run(["bsdtar", "-xOf", temp / "data.tar", "./" + member], stdout=output, check=True)
                for alias in paths[1:]:
                    target = staging / alias
                    target.parent.mkdir(exist_ok=True, parents=True)
                    shutil.copyfile(first, target)
        for zink in (False, True):
            for name, product in build_driver(kit, staging / "lib", zink=zink).items():
                shutil.copyfile(product, staging / name)
        (staging / "panel-wsi").write_text("1\n")
        with (temp / "runtime").open("wb") as output, gzip.GzipFile(fileobj=output, mode="wb", mtime=0, compresslevel=4) as gz:
            with tarfile.open(fileobj=gz, mode="w|") as tar:
                for file in sorted(staging.rglob("*")):
                    if file.is_file():
                        info = tarfile.TarInfo(file.relative_to(staging).as_posix())
                        info.size = file.stat().st_size
                        with file.open("rb") as stream:
                            tar.addfile(info, stream)
        (temp / "runtime").replace(archive)
        checksum.write_text(digest(archive) + "\n")
        marker.write_text(revision)


if __name__ == "__main__":
    kit = Path(sys.argv[1]).resolve()
    with (kit / "guest.lock").open("ab") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        build(kit)
