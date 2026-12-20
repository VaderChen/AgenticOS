"""驗證安裝 Linux 根檔案系統後，從套件內不同目錄都能讀到同一個服務檔案。"""
import io
import sys
import tarfile
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import unpack_embedded

with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    archive = directory / "rootfs.tar.gz"
    root = directory / "guest"
    root.mkdir()
    with tarfile.open(archive, "w:gz") as package:
        for name in ("opt", "opt/agenticos", "usr", "usr/local", "usr/local/bin"):
            entry = tarfile.TarInfo(name)
            entry.type = tarfile.DIRTYPE
            package.addfile(entry)
        payload = b"AgenticOS"
        service = tarfile.TarInfo("opt/agenticos/agenticos")
        service.size = len(payload)
        package.addfile(service, io.BytesIO(payload))
        for name, target in (
            ("bin", "usr/local/bin"),
            ("bin/agenticos", "/opt/agenticos/agenticos"),
            ("usr/local/bin/current", "agenticos"),
            ("usr/local/bin/root", "/"),
            ("/usr/local/bin/absolute-name", "/opt/agenticos/agenticos"),
        ):
            link = tarfile.TarInfo(name)
            link.type = tarfile.SYMTYPE
            link.linkname = target
            package.addfile(link)

    assert unpack_embedded(archive, root) == 0
    target = root / "opt/agenticos/agenticos"
    for name in ("bin/agenticos", "usr/local/bin/current", "usr/local/bin/absolute-name"):
        link = root / name
        assert link.is_symlink() and link.samefile(target) and link.read_bytes() == payload
    assert (root / "bin/root").samefile(root)
    print("客體絕對連結、相對連結與透過連結目錄的安裝均通過。")

    for name, kind, link in (("../outside", tarfile.REGTYPE, ""),
                             ("external", tarfile.SYMTYPE, "../outside"),
                             ("special", tarfile.FIFOTYPE, "")):
        with tarfile.open(archive, "w:gz") as package:
            entry = tarfile.TarInfo(name)
            entry.type, entry.linkname = kind, link
            package.addfile(entry)
        try:
            unpack_embedded(archive, root)
        except (ValueError, tarfile.TarError):
            pass
        else:
            raise AssertionError(f"未拒絕無效項目 {name}")
        assert not (directory / "outside").exists()
        assert not (root / name).is_symlink() and not (root / name).exists()
    print("已拒絕越界路徑、外部連結和特殊檔案。")
