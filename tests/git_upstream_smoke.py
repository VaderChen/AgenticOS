"""以分歧的遠端追蹤分支核對雙向比較與分頁。"""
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

    def read(direction, *page, stale=False):
        cmd = [binary, "--git-history", root, "--filter", direction, *page]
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
    assert read("ahead")["anchor"] is None
    git("commit", "-qm", "共同起點", "--allow-empty")
    assert read("behind")["anchor"] is None
    git("remote", "add", "origin", "https://example.invalid/project")
    git("update-ref", "refs/remotes/origin/main", "HEAD")
    git("branch", "--set-upstream-to=origin/main")
    synced = read("ahead")
    assert synced["anchor"] and not synced["commits"]
    git("checkout", "-qb", "other")
    for i in range(35):
        git("commit", "-qm", f"上游 {i}", "--allow-empty")
    git("update-ref", "refs/remotes/origin/main", "HEAD")
    git("checkout", "-q", "main")
    git("commit", "-qm", "本機", "--allow-empty")
    (root / "未追蹤.txt").write_text("保持原樣")
    before = git("status", "--porcelain")
    for direction, revisions in [("ahead", "@{u}..HEAD"), ("behind", "HEAD..@{u}")]:
        expected = git("rev-list", revisions).splitlines()
        first = read(direction)
        rows = first["commits"][:]
        if first["more"]:
            rows.extend(read(direction, str(first["next_start"]), first["anchor"])["commits"])
        assert [row["id"] for row in rows] == expected
        result = mcp("host_git_history_filter", request=json.dumps(dict(filter=direction)))
        assert result["commits"] == rows[:16] and result["anchor"] == first["anchor"]
        ui = subprocess.check_output([binary, "--git-history-ui", root, "--filter", direction])
        assert ui.splitlines()[0].endswith(first["anchor"].encode()) and expected[0].encode() in ui
    assert before == git("status", "--porcelain")
    read("ahead", "32", first["anchor"], stale=True)
    git("update-ref", "refs/remotes/origin/main", "other~1")
    read("behind", "32", first["anchor"], stale=True)
    git("checkout", "-q", "--detach")
    assert read("behind")["anchor"] is None


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        check(Path(directory))
    print("雙向提交清單、分頁、桌面協定與 MCP 通過")
