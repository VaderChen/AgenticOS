"""在支援區塊複製的檔案系統上核對重複檔案與獨占量，使用一般帳號執行。"""
import ctypes
import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def clone(source, target):
    if sys.platform == "darwin":
        libc = ctypes.CDLL(None, use_errno=True)
        if libc.clonefile(os.fsencode(source), os.fsencode(target), 0):
            raise OSError(ctypes.get_errno(), "clonefile")
    else:
        with source.open("rb") as src, target.open("xb") as dst:
            fcntl.ioctl(dst.fileno(), 0x40049409, src.fileno())  # Linux FICLONE


def write(path, body):
    with path.open("wb") as stream:
        stream.write(body)
        stream.flush()
        os.fsync(stream.fileno())


def scan(root, *options):
    return json.loads(subprocess.check_output(
        [sys.argv[1], "--storage-report", "--duplicates", root, *options], timeout=30))


with tempfile.TemporaryDirectory() as temp:
    root = Path(temp, "下載")
    root.mkdir()
    unit = 1 << 20
    data = os.urandom(unit)
    write(root / "a", data)
    for i in range(5):
        clone(root / "a", root / f"b{i}")
    # 最後一個檔名才是獨立的副本，應出現在前四名。
    write(root / "z", data)
    write(root / "archive", data * 2)
    clone(root / "archive", root / "backup")
    write(root / "left", data[:unit // 2])
    write(root / "right", data[:unit // 2])
    os.link(root / "left", Path(temp, "範圍外硬連結"))
    for name in ("sparse", "sparse-copy"):
        with (root / name).open("xb") as stream:
            stream.truncate(8 * unit)
    baseline = scan(root)
    assert "space" not in baseline and baseline["groups"][0]["file_bytes"] == 8 * unit
    full = scan(root, "--private")
    assert full["entries_scanned"] == 13 and full["groups_found"] == 4
    assert not full["limited"] and full["read_errors"] == full["skipped_hard_links"] == 0
    assert full["bytes_hashed"] == baseline["bytes_hashed"]
    assert full["duplicate_logical_bytes"] == baseline["duplicate_logical_bytes"]
    space = full["space"]
    assert space["linked_files"] == 1 and space["linked_private_bytes"] == unit // 2, space
    assert space["allocated_bytes"] == sum(f.stat().st_blocks * 512 for f in root.iterdir())
    assert space["shared_bytes"] == 10 * unit and space["private_bytes"] == 2 * unit, space
    assert space["extra_private_bytes"] == 3 * unit // 2 and space["unclassified_files"] == 0
    a, b, sparse, archived = full["groups"]
    assert a["copies"] == 7 and len(a["files"]) == 4 and a["files"][0]["path"] == "z"
    assert a["files"][0]["space"]["private_bytes"] == unit
    assert b["files"][0]["path"] == "right" and b["files"][1]["space"]["links"] == 2
    assert sparse["space"]["allocated_bytes"] == 0 and archived["space"]["extra_private_bytes"] == 0
    assert scan(root, "--private", "--summary") == dict(full, groups=[], summary_only=True)
    assert scan(root, "--private", "--offset", "2", "--limit", "2") == dict(
        full, groups=[sparse, archived], offset=2)
    assert scan(root, "--private", "--offset", "4") == dict(full, groups=[], offset=4)
    # 改寫相同內容打破局部共享，檔案長度和雜湊不變。
    with (root / "backup").open("r+b") as stream:
        stream.write(data[:4096])
        stream.flush()
        os.fsync(stream.fileno())
    changed = scan(root, "--private", "--size", "2MiB")
    assert changed["groups_found"] == 1
    # 原始區塊仍可能由其他快照持有。只要求寫入端打破局部共享，並以逐檔查詢獨立核對。
    parts = {member["path"]: member["space"]["private_bytes"] for member in changed["groups"][0]["files"]}
    assert 0 < parts["backup"] < 2 * unit and 0 <= parts["archive"] < 2 * unit, changed
    reference = json.loads(subprocess.check_output(
        [sys.argv[1], "--storage-report", "--footprint", root, "--size", "2MiB", "--sort", "private"],
        timeout=30))
    assert parts == {item["name"]: item["sharing"]["private_bytes"] for item in reference["items"]}
    assert changed["space"]["extra_private_bytes"] == max(parts.values())
    print("獨立副本、部分和完全共享、掃描範圍外硬連結、稀疏檔、四條路徑上限、分頁與摘要通過")
