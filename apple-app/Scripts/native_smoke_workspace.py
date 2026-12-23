"""保留 Mac App 測試報告，成功後釋放這次測試解開的 Linux 根目錄。"""
from contextlib import contextmanager
from pathlib import Path
import shutil
from uuid import uuid4


@contextmanager
def smoke_workspace(*, keep_environment=False):
    root = Path(__file__).resolve().parents[1] / ".build/native-smoke" / str(uuid4()).upper()
    root.mkdir(parents=True)
    print("測試資料與畫面", root, flush=True)
    # 發生例外時保留現場。只處理這次新建的目錄，不沿著符號連結走到其他安裝。
    yield root
    profiles = root / "Environments"
    if keep_environment or root.is_symlink() or profiles.is_symlink() or not profiles.is_dir():
        return
    for profile in profiles.iterdir():
        if profile.is_symlink() or not profile.is_dir():
            continue
        guest = profile / "linux-root"
        if not guest.is_symlink() and guest.is_dir():
            shutil.rmtree(guest)
