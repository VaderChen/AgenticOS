"""以一般使用者測試壓縮檔編輯、跨頁解壓及失敗時保留原檔。"""
import base64
import json
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path


def files(*args, ok=True):
    result = subprocess.run([sys.argv[1], "--files", *args], text=True,
                            capture_output=True, timeout=20)
    assert (result.returncode == 0) == ok, (args, result.returncode, result.stderr)
    return result.stdout.rstrip("\n")


def info(path):
    return json.loads(files("archive-list-json", path))


# 以 7zz 產生的固實壓縮檔，含 empty、one、two。
sample = "N3q8ryccAASUrOsMcgAAAAAAAAAgAAAAAAAAAAX3OQsBAAVvbmV0d28AAACBMweuD85vVl76Dfokg9wXd2LyF6CdJkEox+XyA52USiSaGMEYd0mNi9zZAAWY2ZLHY90Eq9OhDbOn+zgGeOSylyf+kC5FLbz2zJM76IPyzOhabJS69UAzzw15QtVFVztTdPgAAAAXBgoBCWgABwsBAAEjAwEBBV0AEAAADHoKASLpdywAAA=="
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    dest = root / "解壓"
    dest.mkdir()
    extra = root / "新 檔案.txt"
    extra.write_text("新資料")
    for ext in ("zip", "7z"):
        path = root / ("測試." + ext)
        if ext == "zip":
            with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
                for name in ("empty", "one", "two"):
                    z.writestr(name, "" if name == "empty" else name)
                for i in range(30):
                    z.writestr("dir/" + str(i), str(i))
        else:
            path.write_bytes(base64.b64decode(sample))
        assert files("--ui", "open", path).startswith("H\tz\t")
        before = info(path)
        rev = before["revision"]
        for row in before["entries"][:3]:
            preview=json.loads(files("archive-preview",path,str(row["index"]),rev))
            assert preview["entry"]==row and preview["text"]==("" if row["name"]=="empty" else row["name"])
        if ext == "zip":
            folder = Path(files("archive-extract-to", path, rev, "1,32", dest))
            assert (folder / "dir/29").read_text() == "29" and not (folder / "two").exists()
        after = json.loads(files("archive-add", path, rev, extra))
        assert after == info(path) and after["total"] == before["total"] + 1
        current = after["revision"]
        saved = path.read_bytes()
        files("archive-add", path, current, extra, ok=False)
        for version, selection in [(rev, "1"), (current, "1,1"), (current, "all"), (current, "65000")]:
            files("archive-remove", path, version, selection, ok=False)
        assert path.read_bytes() == saved
        indices = {e["name"]: str(e["index"]) for e in after["entries"]}
        assert Path(files("archive-extract-to", path, current, indices["empty"], dest)).read_bytes() == b""
        after = json.loads(files("archive-remove", path, current, indices["one"]))
        assert json.loads(files("archive-test", path))["checked_entries"] == before["total"]
        folder = Path(files("archive-extract-to", path, after["revision"], "all", dest))
        assert (folder / extra.name).read_text() == "新資料"
        assert not (folder / "one").exists() and (folder / "two").read_text() == "two"
        print(ext, "編輯及版本核對通過")
    for ext in ("tar.xz", "txz", "tar.bz2", "tbz", "tbz2"):
        path = root / ("報表." + ext)
        with tarfile.open(path, "w:xz" if "x" in ext else "w:bz2") as archive:
            archive.add(extra, arcname="子目錄/" + extra.name)
        assert files("--ui", "open", path).startswith("H\tz\t")
        assert json.loads(files("archive-test", path))["checked_entries"] == 1
        version = info(path)["revision"]
        assert Path(files("archive-extract-to", path, version, "0", dest)).read_text() == "新資料"
        files("archive-remove", path, version, "0", ok=False)
        print(ext, "預覽、驗證與解壓通過")
