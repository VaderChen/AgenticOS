"""逐層比對檔案邏輯大小與配置區塊。傳入 Mac App 入口，或傳入 Linux 的 agenticos 及 agenticos-monitor。"""
import json
import os
from datetime import datetime
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]
monitor = sys.argv[2] if len(sys.argv) > 2 else None


def run(*args, ok=True, data=""):
    p = subprocess.run(args, input=data, capture_output=True, text=True, timeout=35)
    assert (p.returncode == 0) == ok, (args, p.stderr[:350])
    return p.stdout


def tool_call(root, deferred, filtered=False, subdir="archive"):
    name = "directory_footprint_filtered" if filtered else "directory_footprint"
    command = [binary, "--mcp"]
    if monitor:
        command += ["--allow", name]
    if deferred:
        command.append("--defer-tools")
    events = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
              dict(method="notifications/initialized")]
    base = dict(path=str(root), scope="", sort="difference", offset="0", limit="12")
    options = []
    cases = [{}, dict(path="."), dict(scope="../"), dict(scope="shortcut"),
             dict(limit="17"), dict(sort="other"), dict(scope=subdir)]
    if filtered:
        fields = dict(size=">=3", allocated=">=0", modified="2024-02-29")
        base.update(fields)
        for key, value in fields.items():
            options.extend(["--" + key, value])
        cases += [dict(size="", allocated="", modified=""), dict(allocated="<0"),
                  dict(modified="last0d"), dict(size="1KB..1"), dict(modified="2023-02-29")]
    sharing_calls = dict(enumerate(("private", "shared"), len(cases) + 2))
    cases.extend(dict(sort=sort) for sort in sharing_calls.values())
    for rid, extra in enumerate(cases, 2):
        params = dict(name=name, arguments=base | extra)
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        events.append(dict(id=rid, method="tools/call", params=params))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in events)
    replies = {r["id"]: r["result"] for r in map(json.loads, run(*command, data=data).splitlines())}
    assert all(replies[i]["isError"] for i in range(3, 8)), replies
    if filtered:
        assert all(replies[i]["isError"] for i in range(9, 14)), replies
    if monitor:
        for rid, sort in sharing_calls.items():
            assert not replies[rid]["isError"], replies[rid]
            assert replies[rid]["structuredContent"] == report(root, "--sort", sort, "--limit", "12", *options)
        for i, scope in [(2, ""), (8, subdir)]:
            assert not replies[i]["isError"], replies[i]
            assert replies[i]["structuredContent"] == report(root, "--scope", scope, "--sort", "difference", "--limit", "12", *options)
    else:
        assert replies[2]["isError"] and replies[8]["isError"]
        assert all(replies[rid]["isError"] for rid in sharing_calls)


def check_schema():
    allowed = ["directory_footprint", "directory_footprint_filtered", "ip_route", "ip_rule", "ip_neigh"]
    events = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
              dict(method="notifications/initialized"),
              dict(id=2, method="tools/list", params={}),
              dict(id=3, method="tools/call", params=dict(name="ip_route",
                   arguments=dict(scope="archive", family="ipv4")))]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in events)
    raw = run(binary, "--mcp", "--allow", ",".join(allowed), data=data)
    replies = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
    fields = {t["name"]: t["inputSchema"]["properties"] for t in replies[2]["tools"]}
    assert set(fields) == set(allowed), fields
    assert "enum" not in fields["directory_footprint"]["scope"]
    assert fields["directory_footprint"]["sort"]["enum"] == ["allocated", "logical", "difference", "private", "shared"]
    filtered = fields["directory_footprint_filtered"]
    assert set(filtered) == set(fields["directory_footprint"]) | {"allocated", "size", "modified"}
    assert filtered["sort"] == fields["directory_footprint"]["sort"] and "enum" not in filtered["scope"]
    assert fields["ip_route"]["scope"]["enum"] == ["default", "all"]
    for key in allowed[2:]:
        assert fields[key]["family"]["enum"] == ["ipv4", "ipv6"]
    assert replies[3]["isError"] and "not_dispatched" in replies[3]["content"][0]["text"]
    print("磁碟與網路工具的範圍、排序、IP 類型和派送前驗證通過")


def report(root, *opts):
    result = json.loads(run(binary, "--storage-report", "--footprint", root, *opts))
    if monitor:
        assert result == json.loads(run(monitor, "disk-footprint", root, *opts))
    assert "read_errors" in result and str(root) not in json.dumps(result)
    return result


def sizes(paths):
    stats = [p.stat() for p in paths]
    return dict(files=len(paths), allocated_bytes=sum(s.st_blocks * 512 for s in stats),
                logical_bytes=sum(s.st_size for s in stats))


def mac_attribute_batches(outer):
    import stat
    folder = outer / "彙整"
    folder.mkdir()
    paths = [folder / f"月報-{i:04d}-測試.csv" for i in range(520)]
    paths.extend([folder / ("k" * 255), folder / "隱藏\t文件", folder / "附件"])
    for i, path in enumerate(paths):
        path.write_bytes(bytes([i % 256]) * (i * 11))
    os.chflags(paths[-2], stat.UF_HIDDEN)
    (paths[-1] / "..namedfork" / "rsrc").write_bytes(b"r" * 32768)
    os.link(paths[3], folder / "硬連結")
    (folder / "外部連結").symlink_to(outer)
    expected = sizes(paths)
    for options in [(), ("--sort", "private"), ("--sort", "shared", "--allocated", ">=0")]:
        batch = report(folder, *options)
        nested = report(outer, *options)
        assert batch["summary"] == nested["summary"]
        assert all(batch["summary"][key] == value for key, value in expected.items())
        assert batch["skipped_hard_links"] == batch["skipped_links_or_special"] == 1
        assert batch["entries_scanned"] == len(paths) + 2
    print("Mac 多批目錄、長名稱、隱藏旗標和資源分支與逐檔查詢一致")


def shared_blocks(root):
    import ctypes
    import errno
    import fcntl
    original = root / "原始檔"
    sub = root / "複本"
    sub.mkdir()
    copy = sub / "改寫"
    sparse = root / "未配置"
    with sparse.open("wb") as f:
        f.truncate(1 << 29)
    with original.open("wb") as f:
        f.write(os.urandom(2 << 20))
        f.flush()
        os.fsync(f.fileno())
    try:
        if sys.platform == "darwin":
            libc = ctypes.CDLL(None, use_errno=True)
            if libc.clonefile(os.fsencode(original), os.fsencode(copy), 0):
                raise OSError(ctypes.get_errno(), "clonefile")
        else:
            with original.open("rb") as src, copy.open("wb") as dst:
                fcntl.ioctl(dst.fileno(), 0x40049409, src.fileno())  # Linux FICLONE
    except OSError as exc:
        if exc.errno not in (errno.EOPNOTSUPP, errno.ENOTTY, errno.EXDEV, errno.ENOSYS):
            raise
        print("此磁碟不支援區塊複製，略過實體複本測試")
        return
    assert copy.stat().st_ino != original.stat().st_ino
    os.link(copy, root / "額外硬連結")
    (root / "捷徑").symlink_to(original)
    before = report(root, "--sort", "shared")
    assert before["summary"]["files"] == 3 and before["skipped_hard_links"] == 1
    assert before["skipped_links_or_special"] == 1
    parts = before["summary"]["sharing"]
    assert parts["unclassified_files"] == 0 and parts["shared_bytes"] == 2 * original.stat().st_blocks * 512, before
    first = original.read_bytes()[:1]
    with copy.open("r+b") as f:
        f.write(bytes([first[0] ^ 1]))
        f.flush()
        os.fsync(f.fileno())
    assert original.read_bytes()[:1] == first
    scoped = report(root, "--scope", "複本", "--sort", "private")
    child = scoped["items"][0]
    assert 0 < child["sharing"]["private_bytes"] < child["allocated_bytes"]
    assert 0 < child["sharing"]["shared_bytes"] < child["allocated_bytes"]
    for sort in ("private", "shared"):
        full = report(root, "--sort", sort)
        for row in [full["summary"], *full["items"]]:
            info = row["sharing"]
            assert sum(info[k + "_bytes"] for k in ["private", "shared", "unclassified"]) == row["allocated_bytes"]
        assert full["summary"]["sharing"]["unclassified_bytes"] == 0
        entries = full["items"]
        assert entries == sorted(entries, key=lambda row: (-row["sharing"][sort + "_bytes"], row["name"].encode()))
        assert next(row for row in entries if row["name"] == "複本")["sharing"] == child["sharing"]
        assert next(row for row in entries if row["name"] == "額外硬連結")["files"] == 0
        assert report(root, "--sort", sort, "--offset", "1", "--limit", "1")["items"] == entries[1:2]
        filtered = report(root, "--sort", sort, "--size", "2MiB")
        assert filtered["summary"]["files"] == 2 and filtered["excluded"] == sizes([sparse])
    print("實體複製、局部改寫、硬連結歸屬、篩選、分頁及獨占和共享區塊守恆通過")
    if monitor:
        for deferred in (False, True):
            tool_call(root, deferred, subdir=sub.name)
        print("實體複本的兩種排序在一般與按需 MCP、CLI、監視器一致")
    if sys.platform == "linux" and os.geteuid() != 0:
        copy.chmod(0)
        unknown = report(root, "--scope", "複本", "--sort", "shared")["summary"]
        assert unknown["sharing"] == dict(private_bytes=0, shared_bytes=0, unclassified_files=1,
                                          unclassified_bytes=unknown["allocated_bytes"])
        print("無權讀取區塊配置時仍保留原始大小，正確標示未判定")


def linked_branches(root):
    # 讓同一個 inode 分別出現在同一子樹、不同子樹和第一層。建立順序不影響歸屬。
    all_paths = []
    owners = {}
    copies = 0
    for i in range(48):
        names = [f"z/{i}", f"m/{i}", f"m/sub/{i}", f"file-{i}"]
        if i % 3:
            names += [f"a/{i}", f"alias-{i}"]
        if i % 2:
            names.reverse()
        copies += len(names)-1
        paths = [root / path for path in names]
        for f in paths:
            f.parent.mkdir(parents=True, exist_ok=True)
        paths[0].write_bytes(b"x"*i)
        for f in paths[1:]:
            os.link(paths[0], f)
        owners.setdefault(min(p.split("/")[0] for p in names), []).append(paths[0])
        all_paths.append(paths[0])
    entire = report(root, "--limit", "100")
    assert entire["count"] == len(list(root.iterdir()))
    assert entire["skipped_hard_links"] == copies and entire["summary"] == sizes(all_paths)
    for row in entire["items"]:
        want = sizes(owners.get(row["name"], []))
        assert all(row[k] == v for k, v in want.items()), row
    selected = report(root, "--size", "9..23", "--limit", "100")
    assert selected["summary"] == sizes(all_paths[9:24])
    assert selected["excluded"] == sizes(all_paths[:9] + all_paths[24:])
    assert selected["skipped_hard_links"] == copies
    assert {row["name"] for row in selected["items"]} == {"a", "file-9", "file-12", "file-15", "file-18", "file-21"}
    assert report(root, "--scope", "m")["summary"] == sizes(all_paths)
    print("跨子樹、多個別名、同一子樹、反向建立與獨立子範圍的硬連結歸屬通過")


if sys.platform == "darwin":
    with tempfile.TemporaryDirectory() as tmp:
        mac_attribute_batches(Path(tmp))

with tempfile.TemporaryDirectory() as tmp:
    shared_blocks(Path(tmp))

with tempfile.TemporaryDirectory() as tmp:
    linked_branches(Path(tmp))


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    archive = root / "archive"
    archive.mkdir()
    child = archive / "歷年資料"
    child.mkdir()
    (root / "empty dir").mkdir()
    files = [root / "empty", root / ".hidden", root / "sparse", child / "a", child / "b"]
    for i, f in enumerate(files):
        f.write_bytes(bytes([65 + i]) * i)
    with files[2].open("r+b") as stream:
        stream.truncate(128 * 1024 * 1024)
    os.link(child / "a", root / "extra link")
    (root / "shortcut").symlink_to(archive)
    (child / "loop").symlink_to(root)
    (root / "alias").symlink_to(root / "sparse")
    os.mkfifo(root / "fifo")
    before = report(root)
    assert "filters" not in before and "excluded" not in before
    assert before["summary"] == sizes(files), before
    assert before["count"] == 6 and before["skipped_hard_links"] == 1
    assert before["skipped_links_or_special"] == 4 and before["read_errors"] == 0
    assert sum(r["allocated_bytes"] for r in before["items"]) == before["summary"]["allocated_bytes"]
    assert next(r for r in before["items"] if r["name"] == "extra link")["files"] == 0
    scoped = report(root, "--scope", "archive/歷年資料")
    assert scoped["summary"] == sizes(files[-2:]) and scoped["count"] == 2
    assert not report(root, "--scope", "empty dir")["items"]
    for mode in ("allocated", "logical", "difference"):
        def score(r):
            if mode == "difference":
                return abs(r["logical_bytes"] - r["allocated_bytes"])
            return r[mode + "_bytes"]
        rows = sorted(before["items"], key=lambda r: (-score(r), r["name"].encode()))
        actual = []
        offset = 0
        while offset is not None:
            part = report(root, "--limit", "2", "--sort", mode, "--offset", str(offset))
            actual.extend(part["items"])
            offset = part["next_offset"]
        assert actual == rows
    assert not report(root, "--offset", "9999")["items"]
    for opts in (("--scope", "../"), ("--scope", str(child)), ("--scope", "shortcut/歷年資料"),
                 ("--scope", "empty"), ("--sort", "bogus"), ("--limit", "0"), ("--limit", "101"),
                 ("--offset", "-1"), ("--sort", "logical", "--sort", "allocated")):
        run(binary, "--storage-report", "--footprint", root, *opts, ok=False)
    run(binary, "--storage-report", "--footprint", root / "shortcut", ok=False)
    tool_call(root, False)
    tool_call(root, True)
    # 本地日界，含閏日的第一秒和最後一秒。目錄本身的修改日不應影響其子項。
    for path, value in zip(files, ["2024-02-28 23:59:59", "2024-03-01 00:00:00",
                                   "2024-02-29 12:00:00", "2024-02-29 00:00:00", "2024-02-29 23:59:59"]):
        timestamp = datetime.fromisoformat(value).timestamp()
        os.utime(path, (timestamp, timestamp))
    selected = report(root, "--modified", "2024-02-29", "--size", "3..4", "--allocated", ">=0")
    assert selected["summary"] == sizes(files[3:]) and selected["excluded"] == sizes(files[:3]), selected
    assert selected["count"] == 1 and selected["items"][0]["name"] == "archive"
    assert selected["skipped_hard_links"] == 1
    assert selected["filters"] == dict(size="3..4", allocated=">=0", modified="2024-02-29",
                                       modified_from="2024-02-29", modified_through="2024-02-29")
    assert report(root, "--modified", "<2024-02-29")["summary"] == sizes(files[:1])
    assert report(root, "--modified", ">2024-02-29")["summary"] == sizes(files[1:2])
    assert report(root, "--modified", "2024-02-29..")["summary"] == sizes(files[1:])
    assert report(root, "--modified", "<last30d")["summary"] == sizes(files)
    assert report(root, "--size", "=0")["summary"] == sizes(files[:1])
    allocated = files[2].stat().st_blocks * 512
    assert report(root, "--size", "128MiB", "--allocated", str(allocated))["summary"] == sizes(files[2:3])
    outside = report(root, "--size", "128MiB", "--allocated", ">" + str(allocated))
    assert outside["items"] == [] and outside["excluded"] == sizes(files) and outside["skipped_hard_links"] == 1
    for opts in (("--size", ""), ("--allocated", "0.1B"), ("--modified", "2026-02-29"),
                 ("--size", "2..1"), ("--modified", "today", "--modified", "last7d"),
                 ("--modified", "2026-12-01..2026-01-01"), ("--allocated", "0" * 129)):
        run(binary, "--storage-report", "--footprint", root, *opts, ok=False)
    tool_call(root, False, True)
    tool_call(root, True, True)
    print("閏日當地邊界、修改日期、檔案大小、磁碟占用、排除統計及 MCP 篩選通過")
    if monitor:
        check_schema()
        assert "directory_footprint" in run(binary, "--find-tools", "磁碟空間分析", "--limit", "3")
        assert "directory_footprint" in run(binary, "--find-tools", "磁碟共享區塊", "--limit", "3")
        assert "directory_footprint" in run(binary, "--find-tools", "app:utilities.storage-report", "--limit", "16")
        assert "directory_footprint_filtered" in run(binary, "--find-tools", "很久沒修改的大檔案", "--limit", "3")
        assert "directory_footprint_filtered" in run(binary, "--find-tools", "app:utilities.storage-report param:modified", "--limit", "3")
        bad = b"invalid-\xff"
        (root / os.fsdecode(bad)).touch()
        assert any(row.get("name_hex") == bad.hex() for row in report(root)["items"])
    print("雙容量、稀疏檔、空項、隱藏項、硬連結、符號連結、管線、範圍、排序、分頁和 MCP 權限通過")
    expected = [(f.name, f.stat().st_size) for f in files[-2:]]
    for i in range(4300):
        path = child / f"batch-{i:05}.csv"
        size = (i * 43) % 157
        with path.open("xb") as stream:
            stream.truncate(size)
        expected.append((path.name, size))
    run(binary, "--storage-report", "--inventory", root, ok=False)
    expected.sort(key=lambda item: (-item[1], item[0].encode()))
    for start in (0, 253, 1025, 4299, 4302, 2**64 - 1):
        large = report(root, "--scope", "archive/歷年資料", "--sort", "logical",
                       "--offset", str(start), "--limit", "16")
        assert large["count"] == 4302 and large["summary"]["files"] == 4302
        assert large["summary"]["logical_bytes"] == sum(size for _, size in expected)
        assert [(r["name"], r["logical_bytes"]) for r in large["items"]] == expected[start:start + 16]
        assert large["next_offset"] == (start + 16 if start + 16 < 4302 else None)
    print("大型目錄 4302 筆，跨批排序、同分、末頁、超界、筆數及空間統計通過")
    selection = [entry for entry in expected if 8 <= entry[1] <= 28]
    for start in (0, 256, len(selection)-2, len(selection)):
        filtered = report(root, "--scope", "archive/歷年資料", "--sort", "logical",
                          "--size", "8..28", "--offset", str(start), "--limit", "16")
        assert filtered["count"] == filtered["summary"]["files"] == len(selection)
        assert filtered["excluded"]["files"] == len(expected)-len(selection)
        assert [(r["name"], r["logical_bytes"]) for r in filtered["items"]] == selection[start:start+16]
    print("篩選後跨批選取、同分、分頁及完整排除筆數通過")
