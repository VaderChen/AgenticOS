"""以同一個目錄核對容量 CLI、檔案總管協定、一般和按需 MCP 的結果。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary, monitor = sys.argv[1:3]
tool = "directory_duplicate_files_by_size"
original = "directory_duplicate_files"


def run(*args, ok=True):
    p = subprocess.run(args, capture_output=True, timeout=20)
    assert (p.returncode == 0) == ok, (args, p.stderr)
    return p.stdout


def call(root, deferred):
    command = [binary, "--mcp", "--allow", tool]
    if deferred:
        command.append("--defer-tools")
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for rid, (name, args) in enumerate([
        (tool, dict(path=root, size="1KiB..2KiB")),
        (tool, dict(path=root, size="3KB..1KB")),
        (tool, dict(path=".", size="1024")),
        (original, dict(path=root)),
        (tool, dict(path=root, size="0")),
    ], 2):
        params = dict(name=name, arguments=args)
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        messages.append(dict(id=rid, method="tools/call", params=params))
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
    data = subprocess.check_output(command, input=raw, text=True, timeout=30)
    replies = {r["id"]: r["result"] for r in map(json.loads, data.splitlines())}
    assert not replies[2]["isError"], replies[2]
    assert all(replies[i]["isError"] for i in (3, 4, 5))
    assert replies[6]["structuredContent"]["bytes_hashed"] == 0
    return replies[2]["structuredContent"]


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    child = root / "備份"
    child.mkdir()
    for i in range(5):
        (child / str(i)).write_bytes(b"A" * 1024)
    (root / "同大小不同內容").write_bytes(b"B" * 1024)
    (root / "大檔").write_bytes(b"C" * 2048)
    bad = b"bad\xff\tname"
    (child / os.fsdecode(bad)).write_bytes(b"C" * 2048)
    (root / "唯一").write_bytes(b"D" * 1250)
    for i in range(2):
        (root / f"小檔{i}").write_bytes(b"ab")
        (root / f"空檔{i}").touch()
    os.link(child / "0", child / "0.link")
    (child / "連結").symlink_to(root)
    (root / "捷徑").symlink_to(root / "大檔")
    os.mkfifo(root / "管線")
    duplicate = [binary, "--storage-report", "--duplicates", tmp]
    disk = [monitor, "disk-duplicates", tmp]
    baseline = json.loads(run(*duplicate))
    assert baseline == json.loads(run(*disk, "--json"))
    assert baseline == json.loads(run(binary, "--local-tool", original, json.dumps({"path":tmp})))
    assert baseline["groups_found"] == 3 and baseline["duplicate_logical_bytes"] == 6146
    expected = json.loads(run(*duplicate, "--size", "1KiB..2KiB"))
    assert expected == json.loads(run(*disk, "--size", "1024..2048", "--progress", "--json"))
    assert expected["bytes_hashed"] == 10240 and expected["excluded_size"] == 2
    assert expected["groups_found"] == 2 and expected["duplicate_logical_bytes"] == 6144
    assert expected["read_errors"] == 0 and expected["skipped_hard_links"] == 1 and not expected["limited"]
    groups = expected["groups"]
    assert [r["copies"] for r in groups] == [5, 2] and len(groups[0]["files"]) == 4
    assert any(f.get("path_hex") == (os.fsencode(child.name) + b"/" + bad).hex() for f in groups[1]["files"])
    for deferred in (False, True):
        assert call(tmp, deferred) == expected
    for command in (duplicate, disk):
        run(*command, "--size", "1.1B", ok=False)
        run(*command, "--size", "2B", "--size", "4B", ok=False)
    stat = root.stat()
    raw = run(*disk, "--ui-report", f"{stat.st_dev}:{stat.st_ino}").decode()
    lines = [s for s in raw.splitlines() if not s.startswith("P\t")]
    assert lines[0] == "D\t3\t6146\t0\t0\t0\t3", lines
    assert len(lines) == 9 and all(len(s.split("\t")) == 6 for s in lines[1:])
    assert run(*disk, "--ui-report", "0:0").strip() == b"E\tchanged"
    for query, name in [("大型重複檔案", tool), ("duplicate files by size", tool), ("找出重複檔案", original)]:
        matches = json.loads(run(binary, "--find-tools", query, "--limit", "1", "--json"))["matches"]
        assert matches[0]["tool"]["name"] == name, (query, matches)
    print("重複檔案分組、唯讀篩選、檔案總管協定、工具搜尋和兩種 MCP 呼叫通過")
