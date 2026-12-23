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
page_tool = "directory_duplicate_files_page"
space_tool = "directory_duplicate_space"


def run(*args, ok=True):
    p = subprocess.run(args, capture_output=True, timeout=20)
    assert (p.returncode == 0) == ok, (args, p.stderr)
    return p.stdout


def call(root, deferred):
    command = [binary, "--mcp", "--allow", f"{tool},{page_tool},{space_tool}"]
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
        (page_tool, dict(path=root, size="", offset="1", limit="1")),
        (page_tool, dict(path=root, size="1KiB..2KiB", offset="0", limit="0")),
        (page_tool, dict(path=root, size="", offset="0", limit="4")),
        (page_tool, dict(path=root, size="", offset="1", limit="0")),
        (page_tool, dict(path=root, size="", offset="-1", limit="1")),
        (space_tool, dict(path=root, size="", offset="0", limit="1")),
        (space_tool, dict(path=root, size="", offset="0", limit="0")),
        (space_tool, dict(path=root, size="", offset="0", limit="4")),
        (space_tool, dict(path=root, size="2MiB..1MiB", offset="0", limit="0")),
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
    assert replies[7]["structuredContent"] == page, replies[7]
    assert replies[8]["structuredContent"] == summary, replies[8]
    assert all(replies[i]["isError"] for i in (9, 10, 11))
    assert replies[12]["structuredContent"] == first_space, replies[12]
    assert replies[13]["structuredContent"] == summary_space, replies[13]
    assert replies[14]["isError"] and replies[15]["isError"]
    # 只授權原有查詢時，即使允許查詢同一目錄，也不能取得額外的磁碟配置資訊。
    command[3] = page_tool
    restricted = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n"
                         for m in messages if m.get("id") in (None, 1, 7, 12))
    data = subprocess.check_output(command, input=restricted, text=True, timeout=30)
    limited = {r["id"]: r["result"] for r in map(json.loads, data.splitlines())}
    assert limited[7]["structuredContent"] == page
    assert limited[12]["isError"] and "structuredContent" not in limited[12]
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
    page = dict(baseline, groups=baseline["groups"][1:2], offset=1, next_offset=2)
    summary = dict(expected, groups=[], summary_only=True)
    assert json.loads(run(*duplicate, "--offset", "1", "--limit", "1")) == page
    assert json.loads(run(*disk, "--offset", "1", "--limit", "1", "--json")) == page
    assert b"#2 " in run(*disk, "--offset", "1", "--limit", "1")
    assert json.loads(run(*duplicate, "--size", "1KiB..2KiB", "--summary")) == summary
    assert json.loads(run(*disk, "--summary", "--size", "1KiB..2KiB", "--json")) == summary
    assert json.loads(run(binary, "--local-tool", page_tool, json.dumps(
        dict(path=tmp, size="", offset="1", limit="1")))) == page
    space = json.loads(run(*duplicate, "--private"))
    assert space == json.loads(run(*disk, "--private", "--json"))
    assert space["groups_found"] == 3 and space["space"]["linked_files"] == 1
    assert not any("space" in g for g in baseline["groups"]) and "space" not in baseline
    assert sum(g["space"]["extra_private_bytes"] for g in space["groups"]) == space["space"]["extra_private_bytes"]
    for item in [space, *space["groups"]]:
        usage = item["space"]
        assert usage["allocated_bytes"] == usage["private_bytes"] + usage["shared_bytes"] + usage["unclassified_bytes"]
        assert usage["extra_private_bytes"] <= usage["private_bytes"] - usage["linked_private_bytes"]
    for group in space["groups"]:
        assert all("space" in f for f in group["files"])
    assert [g["space"]["extra_private_bytes"] for g in space["groups"]] == sorted(
        (g["space"]["extra_private_bytes"] for g in space["groups"]), reverse=True)
    summary_space = dict(space, groups=[], summary_only=True)
    first_space = dict(space, groups=space["groups"][:1], offset=0, next_offset=1)
    assert json.loads(run(*duplicate, "--summary", "--private")) == summary_space
    assert json.loads(run(*disk, "--private", "--offset", "0", "--limit", "1", "--json")) == first_space
    assert json.loads(run(binary, "--local-tool", space_tool, json.dumps(
        dict(path=tmp, size="", offset="1", limit="2")))) == dict(space, groups=space["groups"][1:], offset=1)
    for deferred in (False, True):
        assert call(tmp, deferred) == expected
    for command in (duplicate, disk):
        for invalid in [("--private", "--private"), ("--limit", "0"), ("--limit", "17"), ("--offset", "-1"), ("--offset", "16385"),
                        ("--summary", "--limit", "1"), ("--offset", "0", "--summary"), ("--summary", "--summary"),
                        ("--offset", "1", "--offset", "2"), ("--limit", "2", "--limit", "1")]:
            run(*command, *invalid, ok=False)
        run(*command, "--size", "1.1B", ok=False)
        run(*command, "--size", "2B", "--size", "4B", ok=False)
    stat = root.stat()
    raw = run(*disk, "--ui-report", f"{stat.st_dev}:{stat.st_ino}").decode()
    lines = [s for s in raw.splitlines() if not s.startswith("P\t")]
    assert lines[0] == "D\t3\t6146\t0\t0\t0\t3", lines
    assert len(lines) == 9 and all(len(s.split("\t")) == 6 for s in lines[1:])
    assert run(*disk, "--ui-report", "0:0").strip() == b"E\tchanged"
    for query, name in [("重複檔案獨占空間", space_tool), ("duplicate files private space", space_tool), ("大型重複檔案", tool), ("duplicate files by size", tool), ("找出重複檔案", original), ("重複檔案摘要", page_tool), ("duplicate files next page", page_tool)]:
        matches = json.loads(run(binary, "--find-tools", query, "--limit", "1", "--json"))["matches"]
        assert matches[0]["tool"]["name"] == name, (query, matches)
    large = root / "大型"
    large.mkdir()
    length = 4 * 1024**2
    for i, pos in enumerate([None, None, 1024**2, length - 1]):
        with (large / str(i)).open("wb") as handle:
            handle.truncate(length)
            if pos is not None:
                handle.seek(pos)
                handle.write(b"X")
    sample = json.loads(run(binary, "--storage-report", "--duplicates", large))
    assert sample == json.loads(run(monitor, "disk-duplicates", large, "--json"))
    assert sample["sampled_out"] == 1 and sample["bytes_hashed"] == 4 * 48 * 1024 + 3 * length
    assert sample["groups"][0]["files"] == [{"path":"0"}, {"path":"1"}]
    assert json.loads(run(binary, "--local-tool", page_tool, json.dumps(
        dict(path=str(large), size=">=4MiB", offset="0", limit="0")))) == dict(sample, groups=[], summary_only=True)
    sparse = json.loads(run(*duplicate[:3], large, "--private"))
    assert sparse["space"]["extra_private_bytes"] == sparse["space"]["allocated_bytes"] == 0
    assert sparse["space"]["unclassified_files"] == 0
    print("重複檔案獨占與共享區塊、硬連結、稀疏檔、內容分組、取樣與完整比對、篩選、分頁、摘要、檔案總管協定、工具搜尋和兩種 MCP 呼叫通過")
