"""僅在隔離的 Linux 容器內啟動桌面及測試檔案。"""
import json
from datetime import datetime, timedelta
import os
import subprocess
import sys
import tempfile
from pathlib import Path

cli, desktop = sys.argv[1:]
assert os.getuid() and os.environ.get("AOS_FILES_EXTENSION_SELECTION_SMOKE") == "1"
name = "desktop_file_selection"


def request(allowed, deferred, method, params):
    args = [cli, "--mcp", "--allow", allowed]
    if deferred:
        args.append("--defer-tools")
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method=method, params=params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    return json.loads(subprocess.check_output(args, input=wire, text=True, timeout=6).splitlines()[-1])


def mcp(action, deferred=False, error=False, *, cursor=None, query=None, mode=None, allowed=None):
    if mode is not None:
        tool, arguments = "desktop_file_refine_selection", dict(query=query, mode=mode)
    elif query is not None:
        tool, arguments = "desktop_file_select_filter", dict(query=query)
    elif cursor is not None:
        tool, arguments = "selected_files", dict(cursor=cursor)
    else:
        tool, arguments = name, dict(action=action)
    call = dict(name=tool, arguments=arguments)
    if deferred:
        call = dict(name="agenticos.call", arguments=call)
    reply = request(allowed or tool, deferred, "tools/call", call)
    if allowed and error:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    result = reply["result"]
    assert result["isError"] == error, result
    return result.get("structuredContent")


def refine_selection(mode, query, expected, deferred):
    if deferred is None:
        result = json.loads(subprocess.check_output([cli, "--file-selection", "filter-" + mode, query, "--json"]))
    else:
        result = mcp(None, deferred, mode=mode, query=query)
    assert result["pending"], result
    state = mcp("info")
    assert not state["pending"] and state["selected_count"] == len(expected), state
    assert {x["name"] for x in mcp(None, cursor="")["items"]} == expected


assert name in subprocess.check_output([cli, "--find-tools", "選取相同副檔名"], text=True)
assert name in subprocess.check_output([cli, "--find-tools", "選取相同大小"], text=True)
assert name in subprocess.check_output([cli, "--find-tools", "選取同日修改的檔案", "--limit", "1"], text=True)
for query in ("選取本週修改的檔案", "select files modified last week", "今月更新したファイルを選択",
              "지난달 수정한 파일 선택", "選取今天修改的檔案", "select files modified yesterday", "今日更新したファイルを選択", "어제 수정한 파일 선택", "選取隱藏項目", "select hidden items", "隠し項目を選択", "숨김 항목 선택", "選取較新的檔案", "選取較舊的檔案", "選取空檔案", "選取無副檔名檔案", "選取符號連結"):
    assert name in subprocess.check_output([cli, "--find-tools", query, "--limit", "1"], text=True)
# 以當地午夜兩側做邊界測試，紐約春秋兩天分別為 23 與 25 小時。
for zone, midnight, hours in [("Asia/Taipei","2024-02-29T00:00:00+08:00",24),
                              ("America/New_York","2024-03-10T00:00:00-05:00",23),
                              ("America/New_York","2024-11-03T00:00:00-04:00",25)]:
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        start = int(datetime.fromisoformat(midnight).timestamp())
        for filename, delta in [("README",0),("last.csv",hours*3600-1),("after",hours*3600),
                                ("before",-1),(".hidden",0)]:
            path = root / filename
            path.touch()
            os.utime(path, (start,start+delta))
        (root / "alias").symlink_to("README")
        (root / "folder").mkdir()
        os.utime(root / "folder", (start,start))
        cmd = [cli, "--files", "--ui", "--hide-dotfiles", "--sort", "modified:desc", "select-day", directory]
        rows = subprocess.check_output([*cmd,"README"], env=dict(os.environ,TZ=zone), text=True).splitlines()
        assert rows == ["N\t2", "last.csv".encode().hex(), "README".encode().hex()], (zone, rows)
        for invalid in ("folder","alias",".hidden"):
            assert subprocess.check_output([*cmd,invalid], text=True).startswith("E\t")

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    for filename in ("report.2.csv", "report.10.CSV", "other.txt", ".hidden.csv", "README"):
        (root / filename).touch()
    anchor = "report.2.csv"

    def select(hidden=False):
        args = [cli, "--files", "--ui", *([] if hidden else ["--hide-dotfiles"]),
                "--sort", "natural:desc", "select-extension", directory, anchor]
        return subprocess.check_output(args, text=True).splitlines()

    assert select()[0] == "N\t2"
    assert [bytes.fromhex(line).decode() for line in select()[1:]] == ["report.10.CSV", anchor]
    assert select(True)[0] == "N\t3"
    def matches(operation, *names):
        args = [cli, "--files", "--ui", "--hide-dotfiles", "--sort", "natural:desc",
                "select-" + operation, directory, *names]
        rows = subprocess.check_output(args, text=True).splitlines()
        assert rows[0] == f"N\t{len(rows)-1}"
        return {bytes.fromhex(line).decode() for line in rows[1:]}

    (root / ".env").touch()
    rows = subprocess.check_output([cli, "--files", "--ui", "select-noext", directory], text=True).splitlines()
    assert {bytes.fromhex(line).decode() for line in rows[1:]} == {"README", ".env"}
    (root / ".folder").mkdir()
    (root / ".link").symlink_to("missing")
    assert matches("hidden") == set()
    rows = subprocess.check_output([cli, "--files", "--ui", "--sort", "natural:desc",
                                    "select-hidden", directory], text=True).splitlines()
    assert rows[0] == "N\t4"
    assert {bytes.fromhex(line).decode() for line in rows[1:]} == {".env", ".hidden.csv", ".folder", ".link"}
    (root / ".folder").rmdir()
    (root / ".link").unlink()
    (root / ".env").unlink()
    (root / "end.").write_text("text")
    (root / "broken").symlink_to("missing")
    (root / "to-dir").symlink_to(".")
    os.mkfifo(root / "pipe")
    assert matches("links") == {"broken", "to-dir"}
    assert matches("filter", "kind:link") == {"broken", "to-dir"}
    assert matches("filter", "kind:link owner:me group:primary") == {"broken", "to-dir"}
    assert matches("filter", "owner:other") == set()
    assert matches("filter", f"group:{os.getegid()} owner:{os.geteuid()} ext:csv") == {anchor, "report.10.CSV"}
    # 建立日期取自連結本身，斷鏈也能勾選。
    assert matches("filter", "kind:link created:last7d") == {"broken", "to-dir"}
    assert matches("filter", "ext:csv size:0B -glob:*10*") == {anchor}
    # 既有選取可含目錄、失效連結、管線。移除只比對選取集合，不能跟隨或開啟目標。
    chosen = (anchor, "other.txt", "broken", "pipe", ".hidden.csv", "gone")
    assert matches("filter", "ext:csv", "add", *chosen) == {anchor, "report.10.CSV", "other.txt", "broken", "pipe"}
    assert matches("filter", "ext:csv", "remove", *chosen) == {"other.txt", "broken", "pipe"}
    assert matches("filter", "kind:link", "keep", *chosen) == {"broken"}
    assert matches("filter", "kind:file size:0B", "keep", *chosen) == {anchor, "other.txt"}
    assert matches("filter", "kind:file size:0B", "remove", *chosen) == {"pipe", "broken"}
    for mode in ("remove", "keep"):
        assert matches("filter", "ext:csv", mode) == set()
    assert matches("filter", "ext:csv", "add") == {anchor, "report.10.CSV"}
    assert matches("filter", "ext:missing", "add", *chosen) == {anchor, "other.txt", "broken", "pipe"}
    base = [cli, "--files", "--ui", "--sort", "natural:desc", "select-filter", directory]
    assert subprocess.check_output(base+["ext:csv"], text=True).splitlines() == select(True)
    assert subprocess.check_output(base+["ext:csv", "add", anchor], text=True).splitlines() == select(True)
    for bad in (["bogus"], ["remove","."], ["keep","../escape"], ["add",anchor,anchor], ["keep",""]):
        assert subprocess.check_output(base+["ext:csv",*bad], text=True).startswith("E\t"),bad
    for invalid in ("", "dir:src", "scope:volume", "depth:2", "sort:size:desc", "ext:csv\n", "glob:"+"x"*1020):
        assert subprocess.check_output(base+[invalid], text=True) == "E\tsearch_criteria\n"
    assert matches("noext") == {"README", "end."}
    assert matches("empty") == {anchor, "report.10.CSV", "other.txt", "README"}
    for temp in ("end.", "broken", "to-dir", "pipe"):
        (root / temp).unlink()
    assert matches("folders") == set()
    (root / "report.2.srt").symlink_to(anchor)
    (root / "report.2.dir").mkdir()
    (root / ".private").mkdir()
    (root / "REPORT.2.mp4").touch()
    (root / "README.md").touch()
    assert matches("category", anchor) == {anchor, "report.10.CSV", "other.txt", "README.md"}
    assert matches("stem", anchor) == {anchor, "REPORT.2.mp4"}
    assert matches("stem", "README") == {"README", "README.md"}
    assert matches("folders") == {"report.2.dir"}
    (root / "report.2.dir/inner.csv").touch()
    assert matches("filter", "ext:csv") == {anchor, "report.10.CSV"}
    assert matches("filter", "kind:folder glob:report*") == {"report.2.dir"}
    assert matches("files") == {anchor, "report.10.CSV", "other.txt", "README", "README.md", "REPORT.2.mp4"}
    for sample in ("photo.JPG", "scan.png", "custom.foo", "copy.FOO", "other.bar"):
        (root / sample).touch()
    assert matches("category", "photo.JPG") == {"photo.JPG", "scan.png"}
    assert matches("category", "custom.foo") == {"custom.foo", "copy.FOO"}
    assert "README" in matches("size", "other.txt")
    for filename in ("README", "other.txt", ".hidden.csv"):
        (root / filename).write_bytes(b"x" * len(anchor))
    assert matches("size", "README") == {"README", "other.txt"}
    os.link(root / "other.txt", root / "alias.txt")
    assert matches("filter", "ext:txt storage:linked size:>0B") == {"other.txt", "alias.txt"}
    (root / "alias.txt").unlink()
    assert matches("larger", anchor) == {"README", "other.txt"}
    assert matches("smaller", "README") == matches("files") - {"README", "other.txt"}
    assert not matches("smaller", anchor) and not matches("larger", "other.txt")
    stamp = 1700000000500000000
    for filename in matches("files") | {".hidden.csv"}:
        delta = {"README": -1, "other.txt": 1, ".hidden.csv": 2}.get(filename, 0)
        os.utime(root / filename, ns=(stamp, stamp + delta))
    assert matches("newer", anchor) == {"other.txt"}
    assert matches("older", anchor) == {"README"}
    assert not matches("older", "README") and not matches("newer", "other.txt")
    for action in ("select-larger", "select-smaller", "select-newer", "select-older"):
        for invalid in ("report.2.dir", "report.2.srt", ".hidden.csv", "missing"):
            assert subprocess.check_output([cli, "--files", "--ui", "--hide-dotfiles",
                                            action, directory, invalid], text=True).startswith("E\t")
    for filename in matches("files") | {".hidden.csv"}:
        os.utime(root / filename, (1700864000, 1700864000))
    fixed = (1700000000, 1700000000)
    os.utime(root / anchor, fixed)
    # 同一批檔案先以資料夾本身的順序為基準，勾選順序及輸入順序不應干擾結果。
    for order in ("name:asc", "natural:desc", "kind:desc", "size:desc", "modified:asc"):
        cmd = [cli, "--files", "--ui", "--hide-dotfiles", "--sort", order]
        def ordered(operation, *args):
            rows = subprocess.check_output(cmd + [operation, directory, *args], text=True).splitlines()
            assert rows[0] == f"N\t{len(rows)-1}", rows
            return [bytes.fromhex(row).decode() for row in rows[1:]]
        folder = ordered("select-entries")
        original = [anchor, "other.txt", "report.2.srt", "report.2.dir", "README"]
        query = "kind:file ext:csv"
        current, matched = set(original), {anchor, "report.10.CSV"}
        for mode, expected in [("add", current | matched), ("keep", current & matched), ("remove", current - matched)]:
            selected = ordered("select-filter", query, mode, *reversed(original))
            assert selected == [item for item in folder if item in expected], (order, mode, selected)
            assert set(selected) == expected
    for i in range(1023):
        path = root / f"{i}.csv"
        path.touch()
        os.utime(path, fixed)
    os.utime(root / "README", (1699913600, 1699913600))
    assert subprocess.check_output([cli, "--files", "--ui", "select-newer", directory, "README"],
                                   text=True).splitlines() == ["E\tselection_limit"]
    assert len(matches("day", anchor)) == 1024
    assert subprocess.check_output([cli, "--files", "--ui", "select-smaller", directory, "README"],
                                   text=True).splitlines() == ["E\tselection_limit"]
    os.utime(root / "report.10.CSV", fixed)
    assert matches("size", "README") == {"README", "other.txt"}
    assert subprocess.check_output([cli, "--files", "--ui", "select-size", directory, anchor],
                                   text=True).splitlines() == ["E\tselection_limit"]
    assert select() == ["E\tselection_limit"]
    assert subprocess.check_output(base+["ext:csv"], text=True) == "E\tselection_limit\n"
    # 只限制合併後的集合。交集和差集不能被目錄內其他一千多個匹配項擋住。
    assert matches("filter","ext:csv","keep",anchor,"README")=={anchor}
    assert matches("filter","ext:csv","remove",anchor,"README")=={"README"}
    full=[f"{i}.csv" for i in range(1023)]+[anchor]
    assert len(matches("filter","glob:1.csv","add",*full))==1024
    assert subprocess.check_output(base+["ext:txt","add",*full], text=True)=="E\tselection_limit\n"
    assert subprocess.check_output(base+["ext:txt","keep",*full,"README"], text=True).startswith("E\t")
    assert subprocess.check_output([cli,"--files","--ui","select-day",directory,anchor],
                                   text=True).splitlines() == ["E\tselection_limit"]
    assert subprocess.check_output([cli, "--files", "--ui", "select-category", directory, anchor],
                                   text=True).splitlines() == ["E\tselection_limit"]

with subprocess.Popen([desktop, os.environ["HOME"]], stdout=subprocess.PIPE, text=True,
                      env=dict(os.environ, AOS_SELECTION_MCP="1")) as proc:
    try:
        ready = proc.stdout.readline().split()
        assert ready and ready[0] == "ready", ready
        count = int(ready[1])
        mcp("hidden", error=True)
        assert mcp("info")["selected_count"] == 1
        first = mcp(None, cursor="")
        assert first["items"][0]["name"] == "data-00.csv"
        assert first == json.loads(subprocess.check_output([cli, "--selected-files", "--json"]))
        refine = "desktop_file_refine_selection"
        for phrase in ("加選 ext:csv","只保留勾選的檔案 kind:file","取消勾選 ext:txt",
                       "add files to selection","remove from selection ext:csv","選択に追加 ext:csv","선택에서 제외 kind:folder"):
            assert refine in subprocess.check_output([cli,"--find-tools",phrase,"--limit","1"],text=True),phrase
        selection_tools = [refine, "desktop_file_select_filter", name, "selected_files"]
        listed = request(",".join(selection_tools), False, "tools/list", {})["result"]["tools"]
        published = {item["name"]: item for item in listed}
        assert set(published) == set(selection_tools)
        for tool in selection_tools:
            flags = dict(readOnlyHint=tool == "selected_files", destructiveHint=False, openWorldHint=False)
            desc = json.loads(subprocess.check_output([cli, "--local-tool", "--describe", tool]))
            assert desc["annotations"] == published[tool]["annotations"] == flags, tool
        schema = published[refine]["inputSchema"]
        assert set(schema["required"]) == {"mode", "query"} and not schema["additionalProperties"]
        assert set(schema["properties"]["mode"]["enum"]) == {"add", "remove", "keep"}
        for deferred in (False, True):
            mcp(None, deferred, error=True, mode="add", query="ext:csv", allowed="desktop_file_select_filter")
            mcp(None, deferred, error=True, query="ext:csv", allowed=refine)
            mcp(None, deferred, error=True, mode="replace", query="ext:csv")
            assert mcp(None, cursor="") == first
        for deferred in (False,True,None):
            pair={"data-00.csv","DATA-00.txt"}
            refine_selection("add","glob:data-00.*",pair,deferred)
            refine_selection("add","ext:txt",pair,deferred)
            refine_selection("add","kind:folder",pair|{"folder.csv"},deferred)
            refine_selection("remove","kind:folder",pair,deferred)
            refine_selection("keep","ext:csv",{"data-00.csv"},deferred)
            refine_selection("remove","kind:link",{"data-00.csv"},deferred)
            refine_selection("keep","ext:missing",set(),deferred)
            refine_selection("add","glob:data-00.csv",{"data-00.csv"},deferred)
            if deferred is None:
                for invalid in (["filter-remove","depth:2"],["filter-keep",""],["filter-add","sort:name:asc"]):
                    assert subprocess.run([cli,"--file-selection",*invalid,"--json"],capture_output=True).returncode
            else:
                mcp(None,deferred,mode="keep",query="dir:private",error=True)
                mcp(None,deferred,mode="remove",query="depth:2",error=True)
            assert mcp(None,cursor="")==first
        assert mcp("same-extension", True)["pending"]
        assert mcp("info") == dict(selected_count=count, selection_mode=False, pending=False)
        mcp("same-extension", error=True)
        assert mcp("invert")["pending"]
        assert mcp("info", True)["selected_count"] == 4
        assert mcp("clear")["selected_count"] == 0
        assert mcp("all")["pending"]
        assert mcp("info")["selected_count"] == count + 4
        assert mcp("files", True)["pending"]
        assert mcp("info")["selected_count"] == count + 2
        assert mcp("folders")["pending"]
        assert mcp("info")["selected_count"] == 1
        mcp("same-stem", error=True)
        for deferred in (False, True):
            assert mcp(None, deferred, query="kind:file ext:csv created:last7d modified:<2024-01-01")["pending"]
            assert mcp("info")["selected_count"] == count
            mcp(None, deferred, error=True, query="created:today created:today")
            assert mcp("info")["selected_count"] == count
        assert json.loads(subprocess.check_output(
            [cli, "--file-selection", "filter", "owner:me group:primary created:last7d kind:folder", "--json"]))["pending"]
        assert mcp("info")["selected_count"] == 1
        empty = Path(first["directory"]) / "空檔.txt"
        empty.touch()
        subprocess.check_call([cli, "--files", "tag-add", empty, "blue"])
        assert "desktop_file_select_filter" in subprocess.check_output(
            [cli, "--find-tools", "選取未標記檔案", "--limit", "1"], text=True)
        for deferred in (False, True):
            assert mcp(None, deferred, query="tag:red tag:blue -tag:gray ext:txt")["pending"]
            assert mcp("info")["selected_count"] == 1
            assert mcp(None, cursor="")["items"][0]["name"] == empty.name
            assert mcp(None, deferred, query="tag:none glob:空*")["pending"]
            assert mcp("info")["selected_count"] == 0
        assert "desktop_file_select_filter" in subprocess.check_output(
            [cli, "--find-tools", "依條件勾選檔案", "--limit", "1"], text=True)
        for deferred in (False, True):
            assert mcp(None, deferred, query="ext:txt size:0B glob:空*")["pending"]
            assert mcp("info")["selected_count"] == 1
            assert mcp(None, cursor="")["items"][0]["name"] == empty.name
            assert mcp(None, deferred, query="owner:other ext:txt")["pending"]
            assert mcp("info")["selected_count"] == 0
            assert mcp(None, deferred, query="owner:me group:primary glob:空*")["pending"]
            assert mcp(None, cursor="")["items"][0]["name"] == empty.name
            mcp(None, deferred, error=True, query="owner:123 owner:me")
            assert mcp(None, cursor="")["items"][0]["name"] == empty.name
            mcp(None, deferred, error=True, query="depth:2")
            assert mcp(None, cursor="")["items"][0]["name"] == empty.name
        assert json.loads(subprocess.check_output(
            [cli, "--file-selection", "filter", "ext:missing", "--json"]))["pending"]
        assert mcp("info")["selected_count"] == 0
        for action, expected in (("links", "link.csv"), ("no-extension", "b"), ("empty-files", empty.name)):
            for deferred in (True, False):
                assert mcp(action, deferred)["pending"]
                assert mcp("info")["selected_count"] == 1
                assert mcp(None, cursor="")["items"][0]["name"] == expected
            assert json.loads(subprocess.check_output([cli, "--file-selection", action, "--json"]))["pending"]
            assert mcp("info")["selected_count"] == 1
        midnight = datetime.now().replace(hour=0, minute=0, second=0, microsecond=0)
        monday = midnight - timedelta(days=midnight.weekday())
        month = midnight.replace(day=1)
        last_month = (month - timedelta(days=1)).replace(day=1)
        tomorrow = midnight + timedelta(days=1)
        periods = [("today", midnight, tomorrow), ("yesterday", midnight-timedelta(days=1), midnight),
                   ("this-week", monday, tomorrow), ("last-week", monday-timedelta(days=7), monday),
                   ("this-month", month, tomorrow), ("last-month", last_month, month)]
        # 建立各期間第一秒和前一秒的檔案，含未來日期。
        stamps = {bound.timestamp()-delta for _, start, end in periods
                  for bound in (start, end) for delta in (0, 1)}
        probes = {f"日期{i}": stamp for i, stamp in enumerate(sorted(stamps))}
        for filename, stamp in probes.items():
            path = empty.parent / filename
            path.touch()
            os.utime(path, (stamp,stamp))
        for action, start, end in periods:
            names = {key for key, stamp in probes.items() if start.timestamp() <= stamp < end.timestamp()}
            if start <= midnight < end:
                names.add(empty.name)
            for deferred in (True, False, None):
                assert mcp("clear")["selected_count"] == 0
                result = (mcp(action, deferred) if deferred is not None else
                          json.loads(subprocess.check_output([cli, "--file-selection", action, "--json"])))
                assert result["pending"]
                assert mcp("info")["selected_count"] == len(names)
                assert {item["name"] for item in mcp(None, cursor="")["items"]} == names
        for filename in probes:
            (empty.parent / filename).unlink()
        empty.unlink()
        for i in range(8):
            (Path(first["directory"]) / f"字幕\n{i}.srt").touch()
        raw = b"raw-\xff.txt"
        (Path(first["directory"]) / os.fsdecode(raw)).touch()
        assert mcp(None, query="ext:txt")["pending"]
        assert {"name": None, "name_hex": raw.hex()} in mcp(None, cursor="")["items"]
        assert mcp(None,mode="add",query="ext:srt")["pending"]
        assert mcp(None,mode="remove",query="ext:srt")["pending"]
        assert mcp(None,True,mode="keep",query="ext:txt")["pending"]
        assert {"name": None, "name_hex": raw.hex()} in mcp(None,cursor="")["items"]
        assert mcp("all")["pending"]
        page = mcp(None, True, cursor="")
        assert len(page["items"]) == 32 and page["next_cursor"]
        last = mcp(None, cursor=page["next_cursor"])
        assert last["offset"] == 32 and last["next_cursor"] is None
        items = page["items"] + last["items"]
        assert len(items) == page["selected_count"] == count + 13
        assert {"name": None, "name_hex": raw.hex()} in items
        assert "字幕\n2.srt" in [item["name"] for item in items]
        assert mcp("files")["pending"]
        mcp(None, cursor=page["next_cursor"], error=True)
        assert mcp("clear")["selected_count"] == 0
        assert not mcp(None, cursor="")["items"]
        assert mcp("on")["selection_mode"] and not mcp("off")["selection_mode"]
    finally:
        proc.terminate()
with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as another:
    with subprocess.Popen([desktop, another], stdout=subprocess.PIPE, text=True,
                          env=dict(os.environ, AOS_SELECTION_MCP="1")) as proc:
        try:
            assert proc.stdout.readline().startswith("ready ")
            assert mcp("same-stem", True)["pending"]
            assert mcp("info")["selected_count"] == 2
            assert {i["name"] for i in mcp(None, cursor="")["items"]} == {"data-00.csv", "DATA-00.txt"}
        finally:
            proc.terminate()
with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as another:
    with subprocess.Popen([desktop, another], stdout=subprocess.PIPE, text=True,
                          env=dict(os.environ, AOS_SELECTION_MCP="1")) as proc:
        try:
            ready = proc.stdout.readline().split()
            assert ready[0] == "ready"
            assert mcp("same-category", True)["pending"]
            assert mcp("info")["selected_count"] == int(ready[1]) + 1
            mcp("same-category", error=True)
        finally:
            proc.terminate()
with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as another:
    with subprocess.Popen([desktop, another], stdout=subprocess.PIPE, text=True,
                          env=dict(os.environ, AOS_SELECTION_MCP="1")) as proc:
        try:
            ready = proc.stdout.readline().split()
            assert ready[0] == "ready"
            assert mcp("same-size", True)["pending"]
            assert mcp("info")["selected_count"] == int(ready[1])
            mcp("same-size", error=True)
        finally:
            proc.terminate()
for deferred in (True, False, None):
    with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as another:
        with subprocess.Popen([desktop, another], stdout=subprocess.PIPE, text=True,
                              env=dict(os.environ, AOS_SELECTION_MCP="1")) as proc:
            try:
                ready = proc.stdout.readline().split()
                assert ready[0] == "ready"
                if deferred is None:
                    assert json.loads(subprocess.check_output([cli,"--file-selection","same-day","--json"]))["pending"]
                else:
                    assert mcp("same-day", deferred)["pending"]
                assert mcp("info")["selected_count"] == int(ready[1])
                assert all(item["name"].lower().endswith(".csv") for item in mcp(None, cursor="")["items"])
                mcp("same-day", error=True)
            finally:
                proc.terminate()
for action, expected in [("smaller", 2), ("larger", 0), ("newer", 2), ("older", 0)]:
    for deferred in (True, False, None):
        with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as home:
            with subprocess.Popen([desktop, home], stdout=subprocess.PIPE, text=True,
                                  env=dict(os.environ,AOS_SELECTION_MCP="1")) as proc:
                try:
                    assert proc.stdout.readline().split()[0] == "ready"
                    if deferred is None:
                        assert json.loads(subprocess.check_output([cli,"--file-selection",action,"--json"]))["pending"]
                    else:
                        assert mcp(action, deferred)["pending"]
                    assert mcp("info")["selected_count"] == expected
                    if expected:
                        assert {r["name"] for r in mcp(None,cursor="")["items"]} == {"b","DATA-00.txt"}
                    mcp(action,error=True)
                finally:
                    proc.terminate()
print("修改時間先後、較大與較小檔案、本地修改日期、相同大小、同類檔案、主檔名、檔案與資料夾、空檔、無副檔名、符號連結、檔案排序、隱藏檔、上限、選取狀態及 MCP 兩種模式通過")

with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as home:
    with subprocess.Popen([desktop, home], stdout=subprocess.PIPE, text=True,
                          env=dict(os.environ, AOS_SELECTION_MCP="1", AOS_SELECTION_HIDDEN="1")) as proc:
        try:
            assert proc.stdout.readline().startswith("ready ")
            for deferred in (True, False, None):
                if deferred is None:
                    assert json.loads(subprocess.check_output([cli, "--file-selection", "hidden", "--json"]))["pending"]
                else:
                    assert mcp("hidden", deferred)["pending"]
                assert mcp("info")["selected_count"] == 1
                assert mcp(None, cursor="")["items"][0]["name"] == ".secret.csv"
                refine_selection("add","ext:txt",{".secret.csv","DATA-00.txt"},deferred)
                refine_selection("keep","glob:.*",{".secret.csv"},deferred)
                mcp("clear")
        finally:
            proc.terminate()
print("隱藏項目選取、目前分頁可見性限制與鍵盤快捷鍵通過")
print("條件加選、移除、只保留通過 CLI 與兩種 MCP，包含上限、原始檔名、排序及條件錯誤保護")
