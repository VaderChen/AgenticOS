"""用兩條獨立歷史的合併提交比對 CLI、MCP 和 Git 原始結果。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def check(root):
    def git(*args):
        return subprocess.check_output(
            ["git", "-C", root, "-c", "user.name=QA", "-c", "user.email=qa@example.invalid", *args],
            text=True, timeout=10).strip()

    def agent(query):
        name = "host_git_history_filter"
        args = dict(path=str(root), request=json.dumps(query))
        calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                 dict(method="notifications/initialized"),
                 dict(id=2, method="tools/call", params=dict(name=name, arguments=args))]
        wire = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
        output = subprocess.check_output([sys.argv[1], "--mcp", "--allow", name],
                                         input=wire, text=True, timeout=15)
        result = json.loads(output.splitlines()[-1])["result"]
        assert not result["isError"], result
        return result["structuredContent"]

    git("init", "-q", "-b", "main")
    git("commit", "--allow-empty", "-qm", "主線起點")
    first = git("rev-parse", "HEAD")
    side = git("commit-tree", "HEAD^{tree}", "-m", "獨立起點")
    for i in range(19):
        git("commit", "--allow-empty", "-qm", f"修訂 {i}")
    merge = git("commit-tree", "HEAD^{tree}", "-p", "HEAD", "-p", side, "-m", "合併")
    git("update-ref", "HEAD", merge)
    for mode, flag in [("roots", "--max-parents=0"), ("no-merges", "--no-merges")]:
        expected = git("rev-list", flag, merge).splitlines()
        assert {first, side}.issubset(expected) and merge not in expected
        if mode == "roots":
            assert len(expected) == 2
        cli = json.loads(subprocess.check_output(
            [sys.argv[1], "--git-history", root, "--filter", mode], timeout=10))
        assert [c["id"] for c in cli["commits"]] == expected
        page = agent(dict(filter=mode))
        ids = [c["id"] for c in page["commits"]]
        if mode == "no-merges":
            assert page["next_start"] == 16
            git("commit", "--allow-empty", "-qm", "翻頁時新增")
            page = agent(dict(filter=mode, anchor=page["anchor"], start=page["next_start"]))
            ids.extend(c["id"] for c in page["commits"])
        assert page["anchor"] == merge and page["next_start"] is None and ids == expected
        print(mode, len(ids), "筆提交與 Git 一致")


with TemporaryDirectory() as directory:
    check(Path(directory))
