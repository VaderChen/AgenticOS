"""核對一般路徑、連結替換、根目錄隔離和不支援核心旗標時的回退。"""
import errno
import os
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import linuxarm64 as runtime
from external_volumes import ExternalVolumes


def check(root):
    guest = SimpleNamespace(root=root, sealed_root=False, volumes=ExternalVolumes())

    def resolve(name):
        return runtime.LinuxProcess.host_path(guest, name)

    def denied(name):
        try:
            resolve(name)
        except OSError as e:
            assert e.errno == errno.EACCES, e
        else:
            raise AssertionError(name)

    folder = root / "目錄"
    folder.mkdir()
    item = folder / "檔案"
    item.write_text("測試")
    assert resolve("/") == root
    assert resolve("/目錄/檔案") == item
    assert resolve("/目錄/新增") == folder / "新增"
    if runtime._NOFOLLOW_ANY:
        assert runtime._plain_guest_path(item)
        assert runtime._plain_guest_path(folder / "新增")
    assert resolve("/尚無目錄/新增") == root / "尚無目錄/新增"
    (root / "斷鏈").symlink_to(root.parent / "不存在")
    denied("/斷鏈/檔案")
    (root / "捷徑").symlink_to("目錄")
    assert resolve("/捷徑/檔案") == item
    assert not runtime._plain_guest_path(root / "捷徑" / "檔案")
    assert resolve("/捷徑/不存在") == folder / "不存在"
    if runtime._NOFOLLOW_ANY:
        prior = os.open
        opened = []

        def capture(*args, **kwargs):
            descriptor = prior(*args, **kwargs)
            opened.append(descriptor)
            return descriptor

        with patch.object(os, "open", side_effect=capture):
            assert runtime._plain_guest_path(item)
            assert runtime._plain_guest_path(folder / "新增")
            with patch.object(os, "stat", side_effect=PermissionError()):
                assert not runtime._plain_guest_path(item)
        assert len(opened) == 3
        for descriptor in opened:
            try:
                os.fstat(descriptor)
            except OSError as error:
                assert error.errno == errno.EBADF
            else:
                raise AssertionError("檢查路徑後描述元未釋放")
    item.unlink()
    item.symlink_to("新增")
    assert resolve("/目錄/檔案") == folder / "新增"
    item.unlink()
    item.symlink_to(root.parent / "外部")
    denied("/目錄/檔案")
    folder.rename(root / "移開")
    folder.symlink_to(root.parent)
    denied("/目錄/檔案")
    denied("/目錄/新增")
    denied("/../外部")
    guest.sealed_root = True
    denied("/移開")
    guest.sealed_root = False
    guest.volumes.by_path["/media/USB"] = object()
    denied("/media/USB/測試")
    with patch.object(runtime, "_NOFOLLOW_ANY", 0):
        assert not runtime._plain_guest_path(root / "移開")
        assert resolve("/移開") == root / "移開"
        denied("/目錄/檔案")
    with patch.object(os, "open", side_effect=OSError(errno.EMFILE, "無描述元")):
        assert resolve("/移開") == root / "移開"
        denied("/目錄/新增")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp).resolve()
        (base / "外部").touch()
        (base / "客體").mkdir()
        check(base / "客體")
    print("客體路徑、符號連結替換、封閉根目錄、外接磁碟與回退均已通過")
