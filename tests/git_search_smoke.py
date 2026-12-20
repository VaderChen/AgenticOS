"""使用實際 Git 工作樹比對提交搜尋、續頁與 Agent 結果。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def check(binary, root):
    def git(*args):
        return subprocess.check_output(["git", "-C", root, *args], text=True, timeout=10).strip()

    def cli(*args, invalid=False, ui=False):
        mode = "--git-history-ui" if ui else "--git-history"
        proc = subprocess.run([binary, mode, root, *args], capture_output=True, text=True, timeout=12)
        if invalid:
            assert proc.returncode and not proc.stdout, args
            return
        assert not proc.returncode, proc.stderr
        return proc.stdout.splitlines() if ui else json.loads(proc.stdout)

    def mcp(query, invalid=False):
        name = "host_git_history_filter"
        args = dict(path=str(root), request=json.dumps(query, ensure_ascii=False))
        packets = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                   dict(method="notifications/initialized"),
                   dict(id=2, method="tools/call", params=dict(name=name, arguments=args))]
        wire = "".join(json.dumps(dict(jsonrpc="2.0", **p))+"\n" for p in packets)
        result = subprocess.check_output([binary, "--mcp", "--allow", name], text=True,
                                         input=wire, timeout=20)
        report = json.loads(result.splitlines()[-1])["result"]
        assert report["isError"] == invalid, report
        if not invalid:
            return report["structuredContent"]

    git("init", "-q", "-b", "main")
    git("config", "user.name", "工程小組")
    git("config", "user.email", "dev@example.invalid")
    git("config", "grep.patternType", "extended")
    assert cli("--message", "尚未提交")["anchor"] is None
    git("commit", "--allow-empty", "-qm", "起點", "-m", "測試 [UI].* --all")
    base = git("rev-parse", "HEAD")
    expected = [base]
    for i in range(69):
        author = "Alex" if i % 2 else "工程小組"
        git("commit", "--allow-empty", "-qm", f"版本 {i} [UI].*",
            "--author", f"{author} <{i}@example.invalid>")
        if i % 2 == 0:
            expected.insert(0, git("rev-parse", "HEAD"))
    git("commit", "--allow-empty", "-qm", "略過這一筆 I000")
    (root / "未追蹤").write_text("原樣保留")
    before = git("status", "--porcelain")
    head = git("rev-parse", "HEAD")
    flags = ["--message", "[ui].*", "--author", "工程", "--filter", "no-merges"]
    first = cli(*flags)
    assert first["anchor"] == head and first["next_start"] == 32
    ui = cli(*flags, ui=True)
    assert ui[0] == "g2\t0\t"+head and [r.split("\t")[0] for r in ui[2:]] == expected
    q = dict(filter="no-merges", author="工程", message="[ui].*")
    page = mcp(q)
    assert page["commits"] == first["commits"][:16] and page["anchor"] == head
    assert cli("--author", "DEV@EXAMPLE.", "--filter", "roots")["commits"][0]["id"] == base
    assert cli("--message", "--all")["commits"][0]["id"] == base
    assert not cli("--message", "不存在")["commits"]
    assert not cli("--filter", "merges", "--author", "Alex")["commits"]
    assert cli("--author", "alex")["commits"][0]["author"] == "Alex"
    assert git("status", "--porcelain") == before
    git("commit", "--allow-empty", "-qm", "新資料 [UI].*")
    second = cli(*flags, "32", head)
    assert second["next_start"] is None
    assert [r["id"] for r in first["commits"]+second["commits"]] == expected
    rows = page["commits"][:]
    while page["more"]:
        page = mcp(dict(q, start=page["next_start"], anchor=head))
        rows.extend(page["commits"])
        assert len(rows) <= len(expected)
    assert rows == first["commits"]+second["commits"]
    for term in ("", "  ", "a\nb", "a\tb", "字"*683):
        cli("--message", term, invalid=True)
        mcp(dict(filter="all", author=term), invalid=True)
    for category in ("branches", "tags", "stashes", "remotes"):
        cli("--filter", category, "--author", "A", invalid=True)
    cli("--file", "a", "--message", "b", invalid=True)
    cli("--message", "a", "--message", "b", invalid=True)
    mcp(dict(q, typo=True), invalid=True)
    assert git("status", "--porcelain") == before


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        check(Path(sys.argv[1]).resolve(), Path(directory))
    print("Git 提交訊息、內文、作者與信箱、固定字串、交集、桌面協定、CLI 與 MCP 跨頁快照及錯誤輸入通過。")
