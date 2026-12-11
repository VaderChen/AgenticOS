"""共用唯讀 Strata 執行環境中內容及屬性完全相同的檔案。"""
import argparse
import os
from pathlib import Path
import secrets
import stat
import sys


def stable(info):
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns,
            info.st_mode, info.st_uid, info.st_gid)


def immutable_directory(path):
    info = path.lstat()
    return stat.S_ISDIR(info.st_mode) and info.st_uid == os.geteuid() and not info.st_mode & 0o022


def runtime_files(bundle):
    for component in ("control", "lib", "engine"):
        root = bundle / component
        if not root.exists() or not immutable_directory(root):
            continue
        for folder, dirs, files in os.walk(root):
            folder = Path(folder)
            dirs[:] = [name for name in dirs if immutable_directory(folder / name)]
            for name in files:
                path = folder / name
                info = path.lstat()
                if (stat.S_ISREG(info.st_mode) and info.st_uid == os.geteuid()
                        and not info.st_mode & 0o022 and info.st_size and info.st_blocks):
                    yield path.relative_to(bundle), info


def attributes(fd):
    return {key: os.getxattr(fd, key) for key in os.listxattr(fd)}


def identical(source, target, old, new):
    flags = os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK
    with os.fdopen(os.open(source, flags), "rb") as left, os.fdopen(os.open(target, flags), "rb") as right:
        if stable(os.fstat(left.fileno())) != stable(old) or stable(os.fstat(right.fileno())) != stable(new):
            return False
        xattrs = attributes(left.fileno())
        if xattrs != attributes(right.fileno()) or (old.st_gid != new.st_gid and "system.posix_acl_access" in xattrs):
            return False
        while True:
            data = left.read(1024 * 1024)
            if data != right.read(1024 * 1024):
                return False
            if not data:
                return (stable(os.fstat(left.fileno())) == stable(old)
                        and stable(os.fstat(right.fileno())) == stable(new))


def replace_file(source, target, old, new):
    staging = target.with_name(f".agenticos-link-{secrets.token_hex(8)}")
    os.link(source, staging, follow_symlinks=False)
    try:
        if stable(staging.lstat()) != stable(old) or stable(target.lstat()) != stable(new):
            return False
        os.replace(staging, target)
        return True
    finally:
        staging.unlink(missing_ok=True)


def compact(base, target=None, apply=False):
    if not immutable_directory(base):
        raise ValueError("Strata 套件目錄須由執行者管理，且群組及其他使用者不得寫入")
    bundles = [p for p in base.iterdir() if immutable_directory(p) and (p / "ready").is_file()]
    bundles.sort(key=lambda p: (p.lstat().st_gid == 0, p.name))
    if target is not None and target not in bundles:
        raise ValueError("找不到待發布的 Strata 套件")
    if target is not None:
        bundles.remove(target)
        bundles.append(target)
    catalog = {}
    files = blocks = skipped = 0
    for bundle in bundles:
        for relative, info in runtime_files(bundle):
            # 位元組及屬性檢查於最後執行，檔名、大小及時間只作為篩選條件。
            # 舊套件使用 root 群組。只有群組與其他使用者的權限相同，且無特殊模式位元時，
            # 才可沿用新的服務群組。identical 另外拒絕有存取 ACL 的跨群組檔案。
            same_access = not info.st_mode & 0o7000 and (info.st_mode >> 3 & 7) == (info.st_mode & 7)
            group = None if same_access else info.st_gid
            key = relative, info.st_dev, info.st_size, info.st_mtime_ns, info.st_mode, info.st_uid, group
            path = bundle / relative
            sources = catalog.setdefault(key, [])
            matched = False
            if target is None or bundle == target:
                for source in sources:
                    try:
                        old = source.lstat()
                        if os.path.samestat(old, info):
                            matched = True
                            break
                        # 多個名稱共用待置換的 inode 時，逐個取代不一定立即回收磁區。
                        if info.st_nlink != 1 or not identical(source, path, old, info):
                            continue
                        if apply and not replace_file(source, path, old, info):
                            continue
                    except OSError:
                        skipped += 1
                        continue
                    files += 1
                    blocks += info.st_blocks
                    matched = True
                    break
            if not matched:
                sources.append(path)
    return files, blocks * 512, skipped


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundles", type=Path)
    parser.add_argument("--target", type=Path)
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    files, size, skipped = compact(args.bundles, args.target, args.apply)
    print(f"{'已共用' if args.apply else '可共用'} Strata 檔案 {files} 個，"
          f"磁碟位元組 {size}，略過無法存取的候選 {skipped} 個")
    if skipped:
        print("未能核對的檔案保留原樣。", file=sys.stderr)


if __name__ == "__main__":
    main()
