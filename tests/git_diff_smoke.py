#!/usr/bin/env python3
"""以正式 AgenticOS CLI 測試本機 Git 逐行差異。"""
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def check_refs(root):
    def git(*args, data=None):
        return subprocess.check_output(
            ["git", "-C", root, "-c", "user.name=QA", "-c", "user.email=qa@example.invalid", *args],
            input=data, text=True, timeout=15,
        ).strip()

    def refs(kind, *page, rejected=False):
        result = subprocess.run(
            [binary, "--git-history", root, "--filter", kind, *page],
            capture_output=True, timeout=15,
        )
        if rejected:
            assert result.returncode and not result.stdout
        else:
            assert result.returncode == 0, result.stderr
            return json.loads(result.stdout)

    def branches(*page, **options):
        return refs("branches", *page, **options)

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
    assert refs("remotes")["commits"] == []
    assert refs("tags")["commits"] == []
    assert branches()["commits"] == []
    git("commit", "-qm", "共同起點", "--allow-empty")
    head = git("rev-parse", "HEAD")
    git("update-ref", "--stdin", data="".join(
        f"create refs/heads/功能/{i:02d} {head}\n" for i in range(34)
    ) + f"create refs/remotes/origin/main {head}\n")
    git("symbolic-ref", "refs/remotes/origin/HEAD", "refs/remotes/origin/main")
    git("update-ref", "--stdin", data="".join(
        f"create refs/remotes/origin/功能/{i:02d} {head}\n" for i in range(34)
    ))
    remote = refs("remotes")
    page = ("32", remote["anchor"])
    rows = remote["commits"] + refs("remotes", *page)["commits"]
    assert [r["branch"] for r in rows] == ["origin/main"] + [f"origin/功能/{i:02d}" for i in range(34)]
    assert all(not r.get("current") and not r.get("upstream") for r in rows)
    batch = mcp("host_git_history_filter", request=json.dumps(dict(filter="remotes")))
    assert batch["commits"] == rows[:16] and batch["next_start"] == 16
    git("update-ref", "-d", "refs/remotes/origin/功能/33")
    refs("remotes", *page, rejected=True)
    print("遠端追蹤分支、符號參照排除、分頁失效與 MCP 通過。")
    git("branch", "-q", "--set-upstream-to=功能/01", "main")
    first = branches()
    assert first["next_start"] == 32 and first["filter"] == "branches"
    page = ("32", first["anchor"])
    second = branches(*page)
    assert not second["more"] and second["next_start"] is None
    rows = first["commits"] + second["commits"]
    assert [r["branch"] for r in rows] == ["main"] + [f"功能/{i:02d}" for i in range(34)]
    assert all(r["id"] == head and r["subject"] == "共同起點" for r in rows)
    assert [r["branch"] for r in rows if r["current"]] == ["main"]
    assert rows[0]["upstream"] == "功能/01" and "upstream" not in rows[1]
    assert git("symbolic-ref", "HEAD") == "refs/heads/main"
    git("checkout", "--detach", "-q", head)
    branches(*page, rejected=True)
    detached = branches()
    assert not any(r["current"] for r in detached["commits"])
    git("branch", "new")
    branches("32", detached["anchor"], rejected=True)
    branches("--file", "file", rejected=True)
    assert git("rev-parse", "HEAD") == head
    print("本機分支、追蹤目標、相同提交、分頁與分離 HEAD 通過。")

    git("tag", "-a", "v35", "-m", "發行主旨\n\n詳細說明")
    git("-c", "advice.nestedTag=false", "tag", "-a", "v36", "-m", "外層標籤", "v35")
    git("tag", "v37", "HEAD^{tree}")
    blob = git("hash-object", "-w", "--stdin", data="文件內容")
    git("tag", "-a", "v38", "-m", "文件", blob)
    git("update-ref", "--stdin", data="".join(
        f"create refs/tags/v{i} {head}\n" for i in range(1, 35)
    ))
    first = refs("tags")
    assert first["next_start"] == 32 and first["filter"] == "tags"
    page = ("32", first["anchor"])
    second = refs("tags", *page)
    rows = first["commits"] + second["commits"]
    assert not second["more"] and second["next_start"] is None
    assert [r["tag"] for r in rows] == [f"v{i}" for i in range(36, 0, -1)]
    assert all(r["id"] == head and r["subject"] == "共同起點" for r in rows)
    assert rows[0]["annotation"] == "外層標籤" and rows[1]["annotation"] == "發行主旨"
    assert rows[0]["tag_id"] == git("rev-parse", "v36")
    assert all(r["tag_id"] == head and "annotation" not in r for r in rows[2:])
    git("tag", "-f", "-a", "v35", "-m", "修訂主旨", head)
    refs("tags", *page, rejected=True)
    refs("tags", "--file", "file", rejected=True)
    assert git("rev-parse", "HEAD") == head
    print("版本排序、輕量及多層附註標籤、非提交物件排除與續頁檢查通過。")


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
    assert header[0] == "p3" and header[-1]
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
    for group in ("conflicts", "staged", "unstaged", "untracked"):
        page = json.loads(subprocess.check_output([binary, "--git-status", root, "--filter", group]))
        assert page["counts"]["conflicts"] == 1
        assert [entry["path"] for entry in page["changes"]] == ([file.name] if group == "conflicts" else [])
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


def make_hunks(root):
    path = root / "report.py"
    base = [f"value_{i} = {i}\n" for i in range(240)]
    path.write_text("".join(base))
    subprocess.run(["git", "-C", root, "add", path.name], check=True)
    base[5] = "value_5 = 50\n"
    base[225] = "value_225 = 2250\n"
    base[195] = "value_195 = 1950\n"
    base[25:105] = [f"result_{i} = {i} * 2\n" for i in range(25, 105)]
    path.write_text("".join(base))
    return path


def check_spaces(root):
    def git(*args):
        subprocess.run(["git", "-C", root, "-c", "user.name=QA", "-c",
                        "user.email=qa@example.invalid", *args], check=True)

    def read(scope, *options, reject=False):
        run = subprocess.run([binary, "--git-diff", root, scope, "values.txt", *options],
                             capture_output=True, timeout=15)
        if reject:
            assert run.returncode and not run.stdout
        else:
            assert not run.returncode, run.stderr
            return json.loads(run.stdout)

    flag = "--ignore-space-change"
    git("init", "-q")
    path = root / "values.txt"
    path.write_text("alpha beta\nsecond\n")
    git("add", ".")
    git("commit", "-qm", "原始")
    path.write_text("alpha   beta\nsecond \t\n")
    assert read("unstaged")["additions"] == 2
    assert read("unstaged", flag)["total"] == 0
    git("add", ".")
    assert read("staged", flag)["total"] == 0
    git("commit", "-qm", "只改空白")
    head = subprocess.check_output(["git","-C",root,"rev-parse","HEAD"], text=True).strip()
    assert read("commit",flag,"--commit",head)["total"] == 0
    path.write_text("alpha beta\nsecond\n" + "value\n"*100)
    index = (root / ".git/index").read_bytes()
    normal = read("unstaged")
    filtered = read("unstaged", flag)
    assert filtered["ignore_space_change"] and not normal["ignore_space_change"]
    assert filtered["additions"] == 100 and filtered["deletions"] == 0
    assert normal["additions"] == 102
    read("unstaged", flag, flag, reject=True)
    read("unstaged", flag, "--page", "64", normal["anchor"], reject=True)
    assert read("unstaged", flag, "--page","64",filtered["anchor"])["start"] == 64
    req = dict(scope="unstaged", file=path.name, ignore_space_change=True)
    messages = [dict(id=1,method="initialize",params={"protocolVersion":"2025-11-25"}),
                dict(method="notifications/initialized"),
                dict(id=2,method="tools/call",params=dict(name="host_git_diff",
                     arguments=dict(path=str(root),request=json.dumps(req))))]
    raw = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages)
    reply = subprocess.check_output([binary,"--mcp","--allow","host_git_diff"],input=raw,text=True,timeout=20)
    result = json.loads(reply.splitlines()[-1])
    assert result["result"]["structuredContent"]["anchor"] == filtered["anchor"], result
    assert index == (root / ".git/index").read_bytes()
    print("CLI 與 MCP 空白篩選、提交比較、分頁與索引唯讀檢查通過。")


def check_hunks(root):
    subprocess.run(["git", "-C", root, "init", "-q"], check=True)
    path = make_hunks(root)

    def page(*opts):
        return json.loads(subprocess.check_output([binary, "--git-diff", root, "unstaged", path.name, *opts]))
    first = page()
    assert (first["hunk_count"], first["additions"], first["deletions"]) == (4, 83, 83)
    assert first["hunks_before"] == 0 and first["previous_hunk_start"] is None
    assert first["context_lines"] == 3
    compact = page("--context", "0")
    expanded = page("--context", "10")
    assert compact["context_lines"] == 0 and expanded["context_lines"] == 10
    assert compact["total"] < first["total"] < expanded["total"]
    assert not any(row["kind"] == "context" for row in compact["lines"])
    assert (compact["additions"], compact["deletions"]) == (83, 83)
    assert compact["lines"][6]["new_line"] == 6
    assert expanded["hunk_count"] == 3 and compact["hunk_count"] == 4
    for opts in (("--context", "-1"), ("--context", "101"), ("--context", "0", "--context", "3"),
                 ("--context", "0", "--page", "64", first["anchor"])):
        result = subprocess.run([binary, "--git-diff", root, "unstaged", path.name, *opts],
                                capture_output=True, timeout=15)
        assert result.returncode and not result.stdout, opts
    third = first["next_hunk_start"]
    assert third > 128
    last = page("--page", str(third), first["anchor"])
    assert last["hunks_before"] == 2 and last["next_hunk_start"] is None
    assert last["lines"][0]["kind"] == "hunk" and last["additions"] == first["additions"]
    second = page("--page", str(last["previous_hunk_start"]), first["anchor"])
    assert second["lines"][0]["kind"] == "hunk" and second["hunks_before"] == 1
    assert second["next_hunk_start"] == third


def check_desktop(root, desktop, fonts):
    project, other = root / "repository", root / "other"
    project.mkdir()
    other.mkdir()

    def git(*args):
        subprocess.run(
            ["git", "-C", project, "-c", "user.name=QA", "-c", "user.email=qa@example.invalid", *args],
            check=True,
        )

    git("init", "-q", "-b", "main")
    (project / "舊.txt").write_text("base\n")
    (project / "更名來源.txt").write_text("rename\n")
    git("add", ".")
    git("commit", "-qm", "First commit")
    git("mv", "更名來源.txt", "更名完成.txt")
    git("commit", "-qm", "Rename file")
    git("update-ref", "refs/remotes/origin/main", "HEAD")
    git("symbolic-ref", "refs/remotes/origin/HEAD", "refs/remotes/origin/main")
    git("tag", "v2", "HEAD~1")
    git("tag", "-a", "v10", "-m", "發布版本")
    (project / "舊.txt").write_text("staged\n")
    git("add", "舊.txt")
    (project / "更名完成.txt").write_text("worktree\n")
    (project / "草稿.txt").write_text("draft\n")
    git("stash", "push", "-qu", "-m", "工作草稿")
    git("mv", "舊.txt", "新.txt")
    with (project / "新.txt").open("a") as stream:
        stream.writelines(f"line {i}\n" for i in range(125))
    for i in range(260):
        (project / f"untracked-{i:03d}").touch()
    subprocess.run(["git", "-C", other, "init", "-q", "-b", "另外的分支"], check=True)
    mixed = make_hunks(other)
    mixed.write_text(mixed.read_text().replace("value_5 = 50\n", "value_5   = 5\n"))
    history = root / "history"
    subprocess.run(["git", "init", "-q", "-b", "main", history], check=True)
    stream = bytearray()
    for i in range(258):
        message = f"提交 {i}".encode()
        stream.extend(f"commit refs/heads/main\ncommitter QA <qa@example.invalid> {1700000000+i} +0000\ndata {len(message)}\n".encode())
        stream.extend(message + b"\n")
        if i == 1:
            for index in range(514):
                stream.extend(f"M 100644 inline file-{index:03}.txt\ndata 4\ntest\n".encode())
        else:
            stream.extend(f"M 100644 inline tracked.txt\ndata 4\n{i:03}\n\n".encode())
        stream.extend(b"\n")
    subprocess.run(["git", "-C", history, "fast-import", "--quiet"], input=stream, check=True)
    subprocess.run(["git", "-C", history, "read-tree", "HEAD"], check=True)
    subprocess.run(["git", "-C", history, "checkout-index", "-a"], check=True)
    (history / "tracked.txt").write_text("working tree")
    subprocess.run(
        [desktop, fonts, project, other, root],
        env={**os.environ, "AOS_GIT_TEST_HUNKS": "1", "AOS_GIT_TEST_HISTORY": str(history)},
        check=True,
        timeout=60,
    )


if __name__ == "__main__":
    if len(sys.argv) not in (2, 4):
        sys.exit("用法：git_diff_smoke.py CLI [git_view_smoke 字型目錄]")
    binary = Path(sys.argv[1]).resolve()
    for test in (check_refs, check, check_merge, check_spaces, check_hunks):
        with TemporaryDirectory() as directory:
            test(Path(directory))
    print("四區塊跨頁導覽與整份增刪統計通過。")
    if len(sys.argv) == 4:
        with TemporaryDirectory() as directory:
            check_desktop(Path(directory), Path(sys.argv[2]).resolve(), Path(sys.argv[3]).resolve())
