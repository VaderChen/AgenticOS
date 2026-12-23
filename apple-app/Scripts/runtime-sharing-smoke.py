"""在 Mac 的 APFS 暫存區檢查兩套環境與兩個客體的程式檔、隔離和失敗復原。"""
import argparse
import ctypes
import errno
import io
import os
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
from unittest.mock import patch
from uuid import uuid4

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("app", type=Path)
parser.add_argument("--mesa-elf", type=Path)
args = parser.parse_args()
modules = (args.app / "Contents/Resources/Arm64Userland").resolve(strict=True)
sys.path.insert(0, str(modules))
sys.path.append(str(Path(__file__).resolve().parent))
os.environ["LIBUNICORN_PATH"] = str(modules / "unicorn/lib")
from browser_archive import digest
import browser_session
from linuxarm64 import LinuxProcess, unpack_embedded
import native_memory
import runtime_archive
import runtime_inventory
from venus import MesaRuntime


def blocks(path):
    # sys/attr.h 的 ATTR_CMNEXT_PRIVATESIZE、ATTR_CMNEXT_CLONEID。不跟隨連結。
    request = struct.pack("=HH5I", 5, 0, 0, 0, 0, 0, 0x108)
    result = ctypes.create_string_buffer(20)
    assert ctypes.CDLL(None).getattrlist(os.fsencode(path), request, result, 20, 0x21) == 0
    size, private, clone = struct.unpack("=IQQ", result.raw)
    assert size == 20
    return private, clone


def compare(first, *others):
    entries = {path.relative_to(first) for path in first.rglob("*")}
    for root in others:
        assert entries == {path.relative_to(root) for path in root.rglob("*")}
    count = allocated = 0
    for name in entries:
        source = first / name
        files = [source] + [root / name for root in others]
        assert len({p.lstat().st_mode for p in files}) == 1, name
        if source.is_symlink():
            assert len({os.readlink(p) for p in files}) == 1
        elif source.is_file():
            assert len({p.stat().st_ino for p in files}) == len(files)
            assert len({digest(p) for p in files}) == 1, name
            if source.stat().st_blocks:
                private, clone = blocks(source)
                assert not private and clone and all(blocks(p) == (0, clone) for p in files[1:]), name
            count += 1
            allocated += source.stat().st_blocks * 512
    print(f"{first.name.split('-')[0]} 每套 {count} 個一般檔、{allocated} 位元組，共 {len(others)+1} 份，已核對複製識別碼與獨占空間")


def graphics(mesa, profile, base="linux-root"):
    root = profile / base
    process = SimpleNamespace(profile=profile, root=root, host_path=lambda p: root / p.lstrip("/"))
    return process.host_path(mesa.install(process))


def render(profile):
    root = profile / "linux-root"
    (root / "tmp").mkdir()
    control, writer = os.pipe()
    try:
        probe = LinuxProcess(root, profile, control=control, wire=1, diagnostics=sys.stderr, width=64, height=64)
        try:
            probe.load(args.mesa_elf.resolve(strict=True), ["/opt/agenticos/mesa-smoke"])
            assert probe.run() == 0
        finally:
            probe.shutdown()
    finally:
        os.close(control)
        os.close(writer)


def installations(root):
    first, second = root / str(uuid4()), root / str(uuid4())
    first.mkdir()
    second.mkdir()
    mesa = MesaRuntime(modules, sys.stderr)
    desktop = graphics(mesa, first)
    browser = browser_session.install(first, unpack_embedded)
    (browser / "home/browser/Profile/only-first").touch()
    with patch.object(runtime_archive, "open_tar", side_effect=AssertionError("不應重新解包")):
        driver = graphics(mesa, first, "Browser")
        web = browser_session.install(second, unpack_embedded)
        other = graphics(mesa, second, "Browser")
        guest = graphics(mesa, second)
        if args.mesa_elf:
            render(second)
    assert not (web / "home/browser/Profile/only-first").exists()
    compare(next(browser.glob("runtime-*")), next(web.glob("runtime-*")))
    compare(desktop, driver, other, guest)
    for source, target in ((browser, web), (desktop, guest)):
        name = "opt/google/chrome/chrome" if source == browser else "lib/libLLVM.so.19.1"
        before = digest(source / name)
        with (target / name).open("r+b") as stream:
            stream.write(b"!")
        assert blocks(target / name)[0] > 0 and digest(source / name) == before != digest(target / name)
    print("瀏覽器資料獨立，改寫第二套的程式與驅動不影響第一套")


def recovery(root):
    archive = root / "mesa-runtime.tgz"
    catalog = root / "mesa-runtime.files"
    payload = b"A" * 512
    with tarfile.open(archive, "w:gz") as output:
        for name in ("lib/test.so", "etc/test"):
            entry = tarfile.TarInfo(name)
            entry.size = len(payload)
            output.addfile(entry, io.BytesIO(payload))
    (root / "mesa-runtime.sha256").write_text(digest(archive))
    runtime_inventory.generate(root, "mesa-runtime", archive.name)
    original = catalog.read_bytes()
    mesa = MesaRuntime(root, sys.stderr)
    mesa.library = MesaRuntime(modules, sys.stderr).library
    for case in ("custom", "missing", "damaged", "modified", "link", "attributes", "unsupported", "partial", "archive"):
        catalog.write_bytes(original)
        parent = root / case
        source = graphics(mesa, parent / ("custom" if case == "custom" else str(uuid4())))
        target = parent / str(uuid4())
        item = source / "lib/test.so"
        (source / "extra").touch()
        if case == "missing":
            catalog.unlink()
        elif case == "damaged":
            catalog.write_bytes(original[:-1])
        elif case == "modified":
            info = item.stat()
            item.write_bytes(b"B" * len(payload))
            os.utime(item, ns=(info.st_atime_ns, info.st_mtime_ns))
        elif case == "link":
            item.parent.rename(source / "other")
            item.parent.symlink_to("other")
        elif case == "attributes":
            subprocess.run(["xattr", "-w", "org.example.test", "extra", item], check=True)
        elif case == "archive":
            with archive.open("ab") as out:
                out.write(b"!")
            try:
                graphics(mesa, target)
            except OSError as exc:
                assert exc.errno == errno.EIO
                assert not list(target.rglob("mesa-*"))
                continue
            raise AssertionError("未拒絕受損原封裝")

        clone = native_memory._clone
        calls = 0

        def interrupted(*args):
            nonlocal calls
            calls += 1
            return clone(*args) if calls == 1 else -1

        replacement = {"partial": interrupted, "unsupported": None}.get(case, clone)
        with patch.object(native_memory, "_clone", replacement), patch.object(
                runtime_archive, "open_tar", wraps=runtime_archive.open_tar) as unpack:
            result = graphics(mesa, target)
            assert unpack.called and (case != "partial" or calls == 2), case
        assert list(result.parent.iterdir()) == [result]
        assert not (result / "extra").exists()
        assert (result / "lib/test.so").read_bytes() == (result / "etc/test").read_bytes() == payload
    print("自訂目錄、缺少或損壞清單、同長度改寫、來源連結、延伸屬性、無法複製、中途失敗與壞封裝檢查通過")


with tempfile.TemporaryDirectory() as folder:
    scratch = Path(folder).resolve()
    recovery(scratch)
    installations(scratch)
