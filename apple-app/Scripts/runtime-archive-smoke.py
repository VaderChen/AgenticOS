"""以本機 Mac App 的解壓庫驗證資源封裝、損毀拒絕和安裝相容性。"""
import ctypes
import gzip
import io
import os
from pathlib import Path
import random
import sys
import tarfile
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

runtime = Path(sys.argv[1]).resolve() / "Contents/Resources/Arm64Userland"
os.environ["LIBUNICORN_PATH"] = str(runtime / "unicorn/lib")
sys.path.insert(0, str(runtime))
import browser_session
import runtime_archive
from linuxarm64 import unpack_embedded
from browser_archive import digest, revision
from venus import MesaRuntime
import pack_runtime

library = runtime_archive.LIBRARY
assert library.samefile(runtime / "extractor/libzstd.1.dylib")
codec = ctypes.CDLL(str(library))
name = "BrowserRuntime"
frame = name + ".tar.zst"


def reject(operation):
    try:
        operation()
    except (ValueError, OSError, tarfile.TarError):
        return
    raise AssertionError("應拒絕不完整或不合規的資源")


def write(source, member):
    # 重複區段大於 gzip 的視窗，每份合成資料跨越多個讀寫區塊。
    data = random.Random(997).randbytes(96 * 1024) * 12
    with tarfile.open(source, "w:gz") as archive:
        entry = tarfile.TarInfo(member)
        entry.size = len(data)
        entry.mode = 0o755
        archive.addfile(entry, io.BytesIO(data))
    return data


with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    old, out, reused, rebuilt = (root / key for key in ("old", "out", "same", "repair"))
    for directory in (old, out, reused, rebuilt):
        directory.mkdir()
    source = old / "BrowserRuntime.tar.gz"
    content = write(source, "usr/bin/tool")
    original = digest(source)
    pack = pack_runtime.stage_compact
    assert not pack(source, old, out, name, root / "missing")
    tiny = old / "tiny.gz"
    tiny.write_bytes(gzip.compress(b"test"))
    assert not pack(tiny, old, out, name, library)
    assert not list(out.iterdir())
    assert pack(source, old, out, name, library)
    assert pack_runtime.identical(source, out / frame, codec)
    assert original == revision(out / frame) == digest(source)
    with patch.object(pack_runtime, "compress", side_effect=AssertionError("未重用已驗證的壓縮檔")):
        assert pack(source, out, reused, name, library)
    assert digest(out / frame) == digest(reused / frame)
    assert not (out / frame).samefile(reused / frame)
    with patch.object(pack_runtime, "clone_archive", return_value=False):
        fallback = root / "fallback"
        pack_runtime.copy_archive(out / frame, fallback)
        assert not fallback.samefile(out / frame) and digest(fallback) == digest(out / frame)
    blob = (out / frame).read_bytes()
    (reused / frame).write_bytes(blob[:-1])
    assert (out / frame).read_bytes() == blob
    reject(lambda: revision(reused / frame))
    assert pack(source, reused, rebuilt, name, library)
    assert digest(rebuilt / frame) == digest(out / frame)

    # 即使檔名、長度與 mtime 相同，換檔後也不能沿用之前的摘要。
    valid = reused / frame
    valid.write_bytes(blob)
    assert revision(valid) == original
    before = valid.stat()
    replace = root / "replace"
    replace.write_bytes(blob[:-1] + bytes([blob[-1] ^ 1]))
    os.utime(replace, ns=(before.st_atime_ns, before.st_mtime_ns))
    replace.replace(valid)
    reject(lambda: revision(valid))

    # 讓格式檢查獨立於外層摘要，驗證 tar 結尾後也會核對完整 frame。
    for i, damaged in enumerate((b"", blob[:9], blob[:-2], valid.read_bytes(),
                                 blob + b"extra", blob + blob)):
        broken = root / ("broken-" + str(i))
        broken.mkdir()
        packed = broken / frame
        packed.write_bytes(damaged)
        (broken / (name + ".sha256")).write_text(digest(packed) + " " + original)
        with patch.object(browser_session, "ARCHIVE", packed):
            reject(lambda: browser_session.install(broken, unpack_embedded))
            assert not list((broken / "Browser").iterdir())
    print("壓縮、快取重建、缺少解壓庫、換檔、截短、校驗碼與多餘資料檢查通過")

    profile = root / "profile"
    profile.mkdir()
    with patch.object(browser_session, "ARCHIVE", source):
        desktop = browser_session.install(profile, unpack_embedded)
    binary = desktop / "usr/bin/tool"
    inode = binary.stat().st_ino
    prefs = desktop / "home/browser/Profile/prefs-test"
    prefs.write_bytes(b"saved")
    with patch.object(browser_session, "ARCHIVE", out / frame):
        browser_session.install(profile, lambda *_: sys.exit("不應重新解開既有資源"))
        fresh = root / "fresh"
        fresh.mkdir()
        browser = browser_session.install(fresh, unpack_embedded)
        assert (browser / "usr/bin/tool").read_bytes() == content
    assert binary.stat().st_ino == inode and prefs.read_bytes() == b"saved"
    assert len(list(desktop.glob("runtime-*"))) == 1

    # 同一 tar 亦可模擬 Mesa，測試舊版單摘要及新版雙摘要。
    (old / "mesa-runtime.tgz").write_bytes(source.read_bytes())
    (old / "mesa-runtime.sha256").write_text(original)
    pack_runtime.stage_mesa(old, old, out, library)
    first, next_version = MesaRuntime(old, sys.stderr), MesaRuntime(out, sys.stderr)
    first.library = next_version.library = runtime
    guest = SimpleNamespace(host_path=lambda path: root / "guest" / path.lstrip("/"))
    previous = first.install(guest)
    with patch.object(runtime_archive, "open_tar", side_effect=AssertionError("不應重裝 Mesa")):
        assert next_version.install(guest) == previous
    fresh_guest = SimpleNamespace(host_path=lambda path: fresh / path.lstrip("/"))
    assert next_version.install(fresh_guest) == previous
    assert (fresh_guest.host_path(previous) / "usr/bin/tool").read_bytes() == content
    (out / "mesa-runtime.sha256").write_text(digest(out / "mesa-runtime.tar.zst") + " ../outside")
    reject(lambda: next_version.install(guest))
    print("新舊瀏覽器與 Mesa 安裝識別碼、設定保留及初次解開通過")

    for index, path in enumerate(("../outside", "/absolute", "usr/../etc/bad")):
        danger = root / ("invalid-" + str(index))
        danger.mkdir()
        write(source, path)
        assert pack(source, old, danger, name, library)
        bad = MesaRuntime(danger, sys.stderr)
        bad.archive = danger / frame
        bad.checksum = danger / (name + ".sha256")
        bad.library = runtime
        reject(lambda: bad.install(guest))
        if not path.startswith("/"):
            reject(lambda: unpack_embedded(danger / frame, danger))
        assert not (root / "outside").exists()
    print("拒絕無效路徑，未發布部分安裝")
