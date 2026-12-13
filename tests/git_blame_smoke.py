"""用本機 Git 工作樹核對 AgenticOS 行號來源與提交固定功能。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

cli = sys.argv[1]
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    sub = root / "子目錄"
    sub.mkdir()

    def git(*args):
        return subprocess.check_output(
            ["git", "-C", root, "-c", "user.name=測試作者", "-c", "user.email=test@example.invalid", *args],
            timeout=15,
        ).strip().decode()

    def blame(*args, rejected=False):
        result = subprocess.run([cli, "--git-blame", sub, *args], capture_output=True, timeout=15)
        if rejected:
            assert result.returncode and not result.stdout, (args, result)
            return
        assert not result.returncode, (args, result.stderr)
        assert b"test@example.invalid" not in result.stdout and b"private_line" not in result.stdout
        return json.loads(result.stdout)

    git("init", "-q")
    old = '開頭\t"舊"\\名.txt'
    name = "-新[1].txt"
    raw = b"raw-\xff.txt"
    (root / old).write_text("private_line1\nprivate_line2\nprivate_line3\nprivate_line4\n")
    (root / os.fsdecode(raw)).write_text("raw\n")
    git("add", ".")
    git("commit", "-qm", "建立檔案")
    origin = git("rev-parse", "HEAD")
    git("mv", "--", old, name)
    git("commit", "-qm", "更名")
    (root / name).write_text("private_line1\nnew\nprivate_line2\nprivate_line3\nprivate_line4\n")
    git("add", ".")
    git("commit", "-qm", "新增第二行")
    head = git("rev-parse", "HEAD")
    (root / name).write_text("尚未提交\n")
    data = blame(name, "1", "32")
    assert data["anchor"] == head and data["repository"]["path"] == str(root)
    spans = data["ranges"]
    assert [s["id"] for s in spans] == [origin, head, origin], spans
    assert [s["original_file"]["path"] for s in spans] == [old, name, old]
    assert [(s["first"], s["original_first"], s["count"]) for s in spans] == [(1, 1, 1), (2, 2, 1), (3, 2, 3)]
    assert all(s["author"] == "測試作者" for s in spans)
    assert [s["subject"] for s in spans] == ["建立檔案", "新增第二行", "建立檔案"]
    assert blame(name, "2", "1")["ranges"] == [spans[1]]
    assert blame(raw, "1", "1")["ranges"][0]["original_file"]["path_hex"] == raw.hex()
    git("add", ".")
    git("commit", "-qm", "更新工作樹")
    assert blame(name, "1", "32", head) == data
    assert blame(name, "1", "1")["anchor"] != head

    def preview(scope, *args):
        command = [cli, "--git-diff-ui", root, scope, name.encode().hex(), *args]
        rows = subprocess.check_output(command, timeout=15).decode().splitlines()
        anchor = rows[0].split("\t")[1]

        public = [cli, "--git-diff", root, scope, name, *args]
        for options in (["--origin", "0"], ["--page", "0", anchor, "--origin", str(len(rows))]):
            bad = subprocess.run([*public, *options], capture_output=True, timeout=15)
            assert bad.returncode and not bad.stdout

        def trace(text, rejected=False):
            index = next(i for i, line in enumerate(rows[1:]) if line.endswith(text))
            result = subprocess.run([*command, "--page", "0", anchor, "--origin", str(index)],
                                    capture_output=True, timeout=15)
            response = subprocess.run([*public, "--page", "0", anchor, "--origin", str(index)],
                                      capture_output=True, timeout=15)
            if rejected:
                assert response.returncode and not response.stdout, response
                assert result.returncode and not result.stdout, result
            else:
                assert not result.returncode, result.stderr
                assert not response.returncode, response.stderr
                report = json.loads(response.stdout)
                assert (report["anchor"], report["start"], report["origin"]) == (anchor, 0, index)
                label, source, commit = result.stdout.decode().strip().split("\t")
                assert label.startswith(commit[:12]) and source
                assert report["attribution"]["ranges"][0]["id"] == commit
                assert "text" not in report
                shifted = json.loads(subprocess.check_output(
                    [*public, "--page", str(index), anchor, "--origin", "0"], timeout=15))
                assert shifted["start"] == index and shifted["origin"] == 0
                assert shifted["attribution"] == report["attribution"]
                return label
        return trace

    latest = git("rev-parse", "HEAD")
    trace = preview("commit", "--commit", latest)
    assert trace("private_line1").startswith(origin[:12])
    assert trace("new").startswith(head[:12])
    assert trace("尚未提交").startswith(latest[:12])
    (root / name).write_text("第一個修改\n")
    trace = preview("unstaged")
    assert trace("尚未提交").startswith(latest[:12])
    trace("第一個修改", rejected=True)
    (root / name).write_text("另一個修改\n")
    trace("尚未提交", rejected=True)
    git("add", ".")
    assert preview("staged")("尚未提交").startswith(latest[:12])
    (root / name).write_text("尚未暫存的內容\n")
    preview("unstaged")("另一個修改", rejected=True)
    for args in [(name, "0", "1"), (name, "1", "0"), (name, "1", "33"),
                 (name, "9", "1"), ("../outside", "1", "1"), (str(root / name), "1", "1"),
                 (name, "1", "1", "HEAD"), (name, "1", "1", "0"*40)]:
        blame(*args, rejected=True)

    for query in ["查 Git 行號作者", "git blame", "Git 行の変更者", "Git 줄별 작성자"]:
        found = json.loads(subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"]))
        assert found["matches"][0]["tool"]["name"] == "host_git_blame", (query, found)
    print("行號區間、跨更名、版本固定、特殊檔名及四語工具搜尋通過")
