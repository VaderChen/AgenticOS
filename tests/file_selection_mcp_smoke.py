"""僅在隔離的 Linux 容器內啟動桌面及測試檔案。"""
import json
from datetime import datetime
import os
import subprocess
import sys
import tempfile
from pathlib import Path

cli, desktop = sys.argv[1:]
assert os.getuid() and os.environ.get("AOS_FILES_EXTENSION_SELECTION_SMOKE") == "1"
name = "desktop_file_selection"


def mcp(action, deferred=False, error=False, *, cursor=None):
    tool = name if cursor is None else "selected_files"
    call = dict(name=tool, arguments=dict(action=action) if cursor is None else dict(cursor=cursor))
    args = [cli, "--mcp", "--allow", tool]
    if deferred:
        args.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    result = json.loads(subprocess.check_output(args, input=wire, text=True, timeout=6).splitlines()[-1])["result"]
    assert result["isError"] == error, result
    return result.get("structuredContent")


assert name in subprocess.check_output([cli, "--find-tools", "選取相同副檔名"], text=True)
assert name in subprocess.check_output([cli, "--find-tools", "選取相同大小"], text=True)
assert name in subprocess.check_output([cli, "--find-tools", "選取同日修改的檔案", "--limit", "1"], text=True)
for query in ("選取較新的檔案", "選取較舊的檔案"):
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
    assert matches("files") == {anchor, "report.10.CSV", "other.txt", "README", "README.md", "REPORT.2.mp4"}
    for sample in ("photo.JPG", "scan.png", "custom.foo", "copy.FOO", "other.bar"):
        (root / sample).touch()
    assert matches("category", "photo.JPG") == {"photo.JPG", "scan.png"}
    assert matches("category", "custom.foo") == {"custom.foo", "copy.FOO"}
    assert "README" in matches("size", "other.txt")
    for filename in ("README", "other.txt", ".hidden.csv"):
        (root / filename).write_bytes(b"x" * len(anchor))
    assert matches("size", "README") == {"README", "other.txt"}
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
        assert mcp("info")["selected_count"] == 1
        first = mcp(None, cursor="")
        assert first["items"][0]["name"] == "data-00.csv"
        assert first == json.loads(subprocess.check_output([cli, "--selected-files", "--json"]))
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
        for i in range(8):
            (Path(first["directory"]) / f"字幕\n{i}.srt").touch()
        raw = b"raw-\xff.txt"
        (Path(first["directory"]) / os.fsdecode(raw)).touch()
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
print("修改時間先後、較大與較小檔案、本地修改日期、相同大小、同類檔案、主檔名、檔案與資料夾、檔案排序、隱藏檔、上限、選取狀態及 MCP 兩種模式通過")
