"""驗證新舊瀏覽器封裝的內容、版本辨識、重建及損毀處理。"""
import gzip
from pathlib import Path
import runpy
import sys
import tempfile
from unittest.mock import patch

scripts = Path(__file__).resolve().parent
sys.path.insert(0, str(scripts.parent / "Userland"))
from browser_archive import digest, revision

stage = runpy.run_path(str(scripts / "embed-browser-runtime.py"))["stage"]
package = runpy.run_path(str(scripts / "package-browser-runtime.py"))["package"]


def check(root):
    name = "BrowserRuntime.tar.gz"
    source = root / name
    out, reuse, repair, plain = (root / part for part in ("first", "again", "repair", "plain"))
    for path in (out, reuse, repair, plain):
        path.mkdir()
    stage(source, plain, out)
    assert not list(out.iterdir())
    payload = b"AgenticOS\x00" * 300000
    with gzip.open(source, "wb", compresslevel=1) as writer:
        writer.write(payload)
    original = digest(source)
    stage(source, plain, out)
    assert digest(source) == original == revision(out / name)
    assert (out / name).stat().st_size < source.stat().st_size
    assert gzip.decompress((out / name).read_bytes()) == payload
    with patch("shutil.copyfileobj", side_effect=AssertionError("未沿用相同內容的封裝")):
        stage(source, out, reuse)
    assert digest(reuse / name) == digest(out / name)
    (reuse / name).write_bytes(b"wrong")
    try:
        revision(reuse / name)
    except ValueError:
        pass
    else:
        raise AssertionError("封裝摘要不符仍被接受")
    stage(source, reuse, repair)
    assert digest(repair / name) == digest(out / name)
    (repair / "BrowserRuntime.sha256").write_text(digest(repair / name) + " ../invalid")
    try:
        revision(repair / name)
    except ValueError:
        pass
    else:
        raise AssertionError("摘要格式不符仍被接受")
    # 新封裝的 gzip 標頭不受建置時刻及輸出路徑影響。
    tree = root / "guest"
    for path in ("opt/google/chrome/chrome", "usr/bin/Xtigervnc", "usr/bin/xkbcomp",
                 "usr/lib/ld-linux-aarch64.so.1", "usr/bin/dash", "usr/bin/sh",
                 "etc/passwd", "etc/group", "etc/nsswitch.conf"):
        file = tree / path
        file.parent.mkdir(exist_ok=True, parents=True)
        file.write_bytes(b"\x7fELF\x02\x01" + bytes(12) + b"\xb7\0")
    for path in ("usr/lib/aarch64-linux-gnu", "usr/share/X11", "usr/share/fonts", "etc/fonts"):
        (tree / path).mkdir(parents=True, exist_ok=True)
    package(tree, root / "one")
    package(tree, root / "two")
    assert digest(root / "one") == digest(root / "two")
    stage(root / "one", out, plain)
    assert revision(plain / name) == digest(root / "one")
    assert not (plain / "BrowserRuntime.sha256").exists()


with tempfile.TemporaryDirectory() as work:
    check(Path(work))
print("新舊瀏覽器封裝、摘要及重建檢查通過")
