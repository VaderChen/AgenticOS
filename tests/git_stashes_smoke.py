"""在獨立工作樹核對擱置分頁、MCP 與三份快照，不改動使用者資料。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def check(root):
    binary = sys.argv[1]
    def git(*args):
        return subprocess.check_output(["git", "-C", root, "-c", "user.name=QA",
            "-c", "user.email=qa@example.invalid", *args], text=True, timeout=15).strip()

    def read(*page, stale=False):
        cmd = [binary, "--git-history", root, "--filter", "stashes", *page]
        result = subprocess.run(cmd, capture_output=True, timeout=15)
        if stale:
            assert result.returncode and not result.stdout
            return
        assert result.returncode == 0, result.stderr
        return json.loads(result.stdout)

    def mcp(name, **args):
        params = dict(name=name, arguments=dict(path=str(root), **args))
        wire = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),
                dict(id=2, method="tools/call", params=params)]
        output = subprocess.check_output([binary, "--mcp", "--allow", name], timeout=20,
            input="".join(json.dumps(dict(jsonrpc="2.0", **item))+"\n" for item in wire), text=True)
        result = json.loads(output.splitlines()[-1])["result"]
        assert not result["isError"], result
        return result["structuredContent"]

    git("init", "-q", "-b", "main")
    assert read()["commits"] == []
    file = root / "原始.txt"
    file.write_text("base\n")
    git("add", ".")
    git("commit", "-qm", "起點")
    file.write_text("index\n")
    git("add", ".")
    file.write_text("worktree\n")
    (root / "新檔.txt").write_text("untracked\n")
    git("stash", "push", "-qu", "-m", "測試擱置")
    before = git("status", "--porcelain"), git("stash", "list")
    row = read()["commits"][0]
    info = row["stash"]
    assert info["selector"] == "stash@{0}" and row["subject"].endswith("測試擱置")
    assert info["base"] == git("rev-parse", "HEAD")
    for i, (oid, path, value) in enumerate([(row["id"], file.name, "worktree"),
            (info["index"], file.name, "index"), (info["untracked"], "新檔.txt", "untracked")]):
        assert oid == git("rev-parse", "refs/stash"+("" if not i else f"^{i+1}"))
        changes = mcp("host_git_commit_changes", commit=oid, start="0")
        assert changes["total"] == 1, changes
        patch = mcp("host_git_diff", request=json.dumps(dict(scope="commit", file=path, commit=oid)))
        assert any(line["text"] == "+"+value for line in patch["lines"]), patch
    assert before == (git("status", "--porcelain"), git("stash", "list"))
    git("stash", "clear")
    file.write_text("another\n")
    other = git("stash", "create")
    git("restore", file.name)
    # 使用相同的物件 ID 加入不同 reflog 說明，測試序號及續頁穩定性。
    for n in range(34):
        git("stash", "store", "-m", f"草稿{n}", row["id"])
        if n != 33:
            git("stash", "store", "-m", "另一份", other)
    first = read()
    assert first["next_start"] == 32
    second = read("32", first["anchor"])
    assert second["commits"][0]["stash"]["selector"] == "stash@{32}"
    batch = mcp("host_git_history_filter", request=json.dumps(dict(filter="stashes")))
    assert batch["commits"] == first["commits"][:16] and batch["next_start"] == 16
    git("stash", "drop", "-q", "stash@{2}")
    read("32", first["anchor"], stale=True)
    git("stash", "clear")
    read("32", first["anchor"], stale=True)
    print("擱置清單、工作樹與暫存區、未追蹤檔、失效續頁和 MCP 差異通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder))
