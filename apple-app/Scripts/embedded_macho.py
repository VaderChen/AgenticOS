"""只處理已複製到 Mac App 內、準備重新簽章的執行檔與動態庫。"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def sign_copy(target: Path, *, standalone: bool = False) -> None:
    if target.is_symlink() or not target.is_file():
        raise ValueError(f"請提供封裝後的一般檔案 {target}")
    # 修改載入路徑後舊簽章已失效。比較未簽章的大小，避免對已精簡的檔案反而增加空間。
    if subprocess.run(["codesign", "-d", target], stderr=subprocess.DEVNULL).returncode == 0:
        subprocess.run(["codesign", "--remove-signature", target], check=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as folder:
        candidate = Path(folder) / target.name
        # 獨立程序只保留動態連結所需符號。動態庫及可能載入外掛的程式仍保留外部定義。
        flags = ["-u", "-r"] if standalone else ["-x"]
        result = subprocess.run(["xcrun", "strip", *flags, "-o", candidate, target],
                                stderr=subprocess.PIPE, text=True)
        if result.returncode:
            print(f"保留 {target.name} 的符號。{result.stderr.strip()}", file=sys.stderr)
        elif candidate.stat().st_size < target.stat().st_size:
            shutil.copymode(target, candidate)
            candidate.replace(target)
    identity = os.getenv("EXPANDED_CODE_SIGN_IDENTITY") or "-"
    subprocess.run(["codesign", "--force", "--sign", identity, target], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--standalone", action="store_true", help="僅適用於不向外掛提供符號的獨立執行檔")
    parser.add_argument("target", type=Path)
    args = parser.parse_args()
    sign_copy(args.target, standalone=args.standalone)
