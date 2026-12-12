#!/usr/bin/env python3
"""以正式 AgenticOS CLI 測試本機 Git 逐行差異。"""
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

binary = Path(sys.argv[1]).resolve()


def check(root):
    def git(*args):
        return subprocess.check_output(
            ["git", "-C", root, "-c", "user.name=QA", "-c", "user.email=qa@example.invalid", *args]
        )

    def inspect(scope, file, *opts, rejected=False, directory=root):
        result = subprocess.run([binary, "--git-diff", directory, scope, file, *opts], capture_output=True, timeout=15)
        if rejected:
            assert result.returncode != 0, scope
        else:
            assert result.returncode == 0, result.stderr.decode(errors="replace")
            return json.loads(result.stdout)

    def lines(report, kind):
        return [line["text"] for line in report["lines"] if line["kind"] == kind]

    def wire(scope, file, *opts):
        response = subprocess.check_output(
            [binary, "--git-diff-ui", root, scope, os.fsencode(file).hex(), *opts], text=True, timeout=15
        )
        header, *body = response.split("\n")
        return header.split("\t"), [row.split("\t", 3) for row in body if row]

    git("init", "-q")
    file = "old name\n中文.txt"
    (root / file).write_text("第一行\n")
    (root / "folder").mkdir()
    (root / "folder" / "other").write_text("保留\n")
    (root / ".gitignore").write_text("ignored*\n")
    git("add", ".")
    assert lines(inspect("staged", file), "addition") == ["+第一行"]
    git("commit", "-qm", "Root")
    initial = git("rev-parse", "HEAD").decode().strip()
    assert lines(inspect("commit", file, "--commit", initial), "addition") == ["+第一行"]
    header, body = wire("commit", file, "--commit", initial)
    assert header[0] == "p2" and header[-1]
    assert ["+", "0", "1", "+第一行"] in body
    git("mv", "--", file, "renamed.txt")
    renamed = inspect("staged", "renamed.txt", "--from", file)
    assert len(renamed["lines"]) == 4 and "rename from" in renamed["lines"][2]["text"]
    git("commit", "-qm", "Rename")
    commit = git("rev-parse", "HEAD").decode().strip()
    renamed = inspect("commit", "renamed.txt", "--from", file, "--commit", commit)
    assert "rename to renamed.txt" in lines(renamed, "header")

    (root / "renamed.txt").write_text("已暫存\n")
    git("add", "renamed.txt")
    (root / "renamed.txt").write_text("工作樹\n" + "".join(f"新增 {n}\n" for n in range(140)))
    (root / "folder" / "other").write_text("改動但不屬於指定檔案\n")
    (root / "ignored-file").write_text("不公開\n")
    (root / "binary.dat").write_bytes(b"\x00\x01\x02")
    (root / "-").write_text("並非標準輸入\n")
    (root / "wide.txt").write_text("測" * 2000 + "\n")
    non_utf8 = b"literal[1]-\xff"
    with open(os.fsencode(root) + b"/" + non_utf8, "wb") as output:
        output.write(b"literal name\n")
    (root / ".gitattributes").write_text("* filter=fixture diff=fixture\n")
    git("config", "filter.fixture.clean", "touch fixture-ran")
    git("config", "filter.fixture.required", "true")
    git("config", "diff.fixture.command", "touch fixture-ran")
    git("config", "diff.fixture.textconv", "touch fixture-ran")
    git("config", "core.fsmonitor", "touch fixture-ran")
    sha = lambda: hashlib.sha256((root / ".git" / "index").read_bytes()).hexdigest()
    initial_index = sha()
    assert lines(inspect("staged", "renamed.txt"), "addition") == ["+已暫存"]
    header, body = wire("staged", "renamed.txt")
    assert not header[-1] and ["-", "1", "0", "-第一行"] in body
    assert ["+", "0", "1", "+已暫存"] in body
    worktree = root / "renamed.txt"
    live = worktree.read_bytes()
    worktree.write_text("已暫存\n")
    assert wire("staged", "renamed.txt")[0][-1]
    worktree.write_bytes(live)
    first = inspect("unstaged", "renamed.txt", directory=root / "folder")
    assert first["filters_disabled"] and first["next_start"] == 64
    assert lines(first, "deletion") == ["-已暫存"] and lines(first, "addition")[0] == "+工作樹"
    deletion = next(line for line in first["lines"] if line["kind"] == "deletion")
    addition = next(line for line in first["lines"] if line["kind"] == "addition")
    assert (deletion["old_line"], deletion["new_line"]) == (1, None)
    assert (addition["old_line"], addition["new_line"]) == (None, 1)
    assert wire("unstaged", "renamed.txt")[0][-1]
    second = inspect("unstaged", "renamed.txt", "--page", "64", first["anchor"])
    last = inspect("unstaged", "renamed.txt", "--page", str(second["next_start"]), second["anchor"])
    assert second["start"] == 64 and last["next_start"] is None
    assert lines(last, "addition")[-1] == "+新增 139"
    assert first["lines"][-1]["new_line"] + 1 == second["lines"][0]["new_line"]
    assert last["lines"][-1]["new_line"] == 141
    with (root / "renamed.txt").open("a") as output:
        output.write("後來的修改\n")
    inspect("unstaged", "renamed.txt", "--page", "64", first["anchor"], rejected=True)
    inspect("unstaged", "folder", rejected=True)
    inspect("untracked", "ignored-file", rejected=True)
    inspect("untracked", "../outer", rejected=True)
    inspect("commit", "renamed.txt", "--commit", "HEAD", rejected=True)
    assert lines(inspect("untracked", "-"), "addition") == ["+並非標準輸入"]
    assert any("Binary files" in line for line in lines(inspect("untracked", "binary.dat"), "header"))
    assert inspect("untracked", "wide.txt")["lines"][-1]["truncated"]
    literal = inspect("untracked", non_utf8)
    assert literal["file"]["path_hex"] == non_utf8.hex() and lines(literal, "addition") == ["+literal name"]
    assert not (root / "fixture-ran").exists()
    assert sha() == initial_index
    print("Git 暫存、工作樹、未追蹤及提交差異通過，含更名、分頁、原始檔名、二進位和索引不變。", flush=True)


def check_merge(root):
    def git(*args, status=0):
        ran = subprocess.run(
            ["git", "-C", root, "-c", "user.name=QA", "-c", "user.email=qa@example.invalid", *args],
            capture_output=True,
        )
        assert ran.returncode == status, ran.stderr.decode(errors="replace")
        return ran.stdout.decode().strip()

    git("init", "-q", "-b", "main")
    file = root / '合併\t"note".txt'
    file.write_text("初稿\n")
    git("add", ".")
    git("commit", "-qm", "Base")
    git("checkout", "-qb", "topic")
    file.write_text("分支的字\n")
    git("commit", "-qam", "Branch")
    git("checkout", "-q", "main")
    file.write_text("主線的字\n")
    git("commit", "-qam", "Main")
    git("merge", "topic", status=1)
    compare = lambda *args: json.loads(subprocess.check_output([binary, "--git-diff", root, *args]))
    conflicted = compare("unstaged", file.name)
    file_lines = file.read_text().splitlines()
    target = [line for line in conflicted["lines"] if line["new_line"] is not None]
    assert target and all(line["text"][2:] == file_lines[line["new_line"]-1] for line in target)
    assert any("<<<<<<<" in line["text"] for line in target)
    assert all(line["old_line"] is None for line in target)
    file.write_text("合併的字\n")
    git("add", ".")
    git("commit", "-qm", "Merge")
    merged = compare("commit", file.name, "--commit", git("rev-parse", "HEAD"))
    assert [line["text"] for line in merged["lines"] if line["kind"] == "deletion"] == ["-主線的字"]
    assert [line["text"] for line in merged["lines"] if line["kind"] == "addition"] == ["+合併的字"]
    print("衝突標記可預覽，合併提交以第一個父提交比較。", flush=True)


with TemporaryDirectory() as directory:
    check(Path(directory))

with TemporaryDirectory() as directory:
    check_merge(Path(directory))
