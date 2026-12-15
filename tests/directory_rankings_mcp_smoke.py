"""以同一棵測試目錄核對 CLI、一般與按需 MCP 的分組排行。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary, monitor = sys.argv[1:3]
name = "directory_file_rankings"


def request(root, mode, deferred):
    command = [binary, "--mcp", "--allow", name]
    if deferred:
        command.append("--defer-tools")
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for rid, (group, limit) in enumerate([(mode, "2"), ("other", "2"), (mode, "9")], 2):
        params = dict(name=name, arguments=dict(path=str(root), group_by=group, limit=limit))
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        messages.append(dict(id=rid, method="tools/call", params=params))
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
    data = subprocess.check_output(command, input=raw, text=True, timeout=30)
    replies = {r["id"]: r["result"] for r in map(json.loads, data.splitlines())}
    assert not replies[2]["isError"], replies[2]
    assert all(replies[i]["isError"] for i in (3, 4))
    return replies[2]["structuredContent"]


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    sub = root / "nested.png"
    sub.mkdir()
    for i in range(1, 5):
        (sub / f"{i}.JPG").write_bytes(b"x" * (i * 16384))
    (root / "note.md").write_text("筆記")
    os.utime(root / "note.md", (1, 1))
    os.link(sub / "1.JPG", root / "alias")
    (root / "shortcut").symlink_to(sub / "2.JPG")
    for mode, flag in (("type", "--types"), ("age", "--ages"), ("size", "--sizes")):
        if mode == "size":
            (root / "one").write_bytes(b"x" * (1 << 20))
            (root / "ten").write_bytes(b"x" * (10 << 20))
            with (root / "sparse").open("wb") as handle:
                handle.truncate(2 << 30)
        command = [monitor, "disk-usage", tmp, "2", flag, "--json"]
        summary = json.loads(subprocess.check_output(command))
        report = json.loads(subprocess.check_output(command + ["--files"]))
        assert report["duplicate_links"] == 1
        if mode == "type":
            assert all("largest_files" not in row for row in summary["categories"])
            groups = {r["kind"]: r for r in report["categories"]}
            assert sum(r["allocated_bytes"] for r in groups.values()) == report["allocated_bytes"]
            assert groups["metadata"]["largest_files"] == []
            assert groups["hard-links"]["files_count"] == 1
            assert groups["images"]["files_count"] == 3
            assert [f["name"] for f in groups["images"]["largest_files"]] == [
                "nested.png/4.JPG", "nested.png/3.JPG"]
        elif mode == "size":
            groups = {r["range"]: r for r in report["sizes"]["buckets"]}
            assert list(groups) == ["zero", "under_1m", "1m_10m", "10m_100m"]
            assert groups["zero"]["largest_files"][0]["name"] == "sparse"
            assert groups["under_1m"]["items"] == 5
            assert len(groups["under_1m"]["largest_files"]) == 2
            assert groups["1m_10m"]["allocated_bytes"] == 1 << 20
            assert groups["10m_100m"]["allocated_bytes"] == 10 << 20
            assert all("largest_files" not in r for r in summary["sizes"]["buckets"])
            assert report["sizes"]["allocated_bytes"] == sum(r["allocated_bytes"] for r in groups.values())
        else:
            groups = {r["period"]: r for r in report["ages"]["buckets"]}
            assert groups["older"]["largest_files"][0]["name"] == "note.md"
        for deferred in (False, True):
            result = request(root, mode, deferred)
            if mode == "size":
                assert result["sizes"] == report["sizes"]
            elif mode == "age":
                assert result["ages"]["buckets"] == report["ages"]["buckets"]
            else:
                assert result["categories"] == report["categories"]
    for term in ("各類型大型檔案", "largest files by age", "檔案大小分布", "files by size range"):
        data = subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"])
        assert json.loads(data)["matches"][0]["tool"]["name"] == name
    print("分組排行、硬連結、工具搜尋及一般與按需 MCP 通過")
