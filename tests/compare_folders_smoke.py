"""核對 Mac 與 Linux 唯讀資料夾比對。Linux 另驗證桌面協定及兩種 MCP 模式。"""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

binary = sys.argv[1]
tool = "host_directory_compare_page"


def invoke(*args, ok=True, exe=binary, data=None):
    p = subprocess.run([exe, *args], input=data, capture_output=True, timeout=30)
    assert (p.returncode == 0) == ok, (args, p.stderr[:200])
    return p.stdout


def compare(a, b, *args, ok=True):
    raw = invoke("--storage-report", "--compare-folders", a, b, *args, ok=ok)
    if ok:
        return json.loads(raw)


def mcp(a, b, deferred, expected):
    flags = ["--defer-tools"] if deferred else []
    requests = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
    ]
    for i, (kind, start) in enumerate([("left_only", "0"), ("left_only", "16"),
                                      ("summary", "0"), ("all", "-1"), ("invalid", "0"),
                                      ("summary", "1"), ("content", "0")], 2):
        params = dict(name=tool, arguments=dict(left=str(a), right=str(b), kind=kind, start=start))
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        requests.append(dict(id=i, method="tools/call", params=params))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **req)) + "\n" for req in requests)
    output = invoke("--mcp", "--allow", tool, *flags, data=data.encode())
    responses = {r["id"]: r["result"] for r in map(json.loads, output.splitlines())}
    for i, page in zip([2, 3, 4, 8], expected):
        assert not responses[i]["isError"], responses[i]
        assert responses[i]["structuredContent"] == page, responses[i]
    for i in (5, 6, 7):
        assert responses[i]["isError"], responses[i]
    assert "private-name" not in json.dumps(responses[4])


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp).resolve()
    a, b = root / "左 目錄", root / "右 目錄"
    for folder in (a, b):
        (folder / "子層").mkdir(parents=True)
        (folder / "子層" / "同一份").write_bytes(b"\xff" * 65536)
        (folder / "不追蹤").symlink_to("..")
    same = compare(a, b)
    assert same["equal"] is True and same["scanned"] == 3 and not same["rows"]
    (root / "alias").symlink_to(a)
    compare(str(root / "alias") + "/", b, ok=False)
    for i in range(23):
        (a / f"private-name-{i:02d}").touch()
    for n, folder in enumerate((a, b)):
        (folder / "子層" / "同大小").write_bytes(b"private-data" * 12000 + bytes([n]))
        (folder / "連結").symlink_to("目的地" + str(n))
    (a / "類型").mkdir()
    (b / "類型").touch()
    (b / ".隱藏").touch()
    (b / "資料夾").mkdir()
    (b / "資料夾" / "只算一次").touch()
    report = compare(a, b)
    assert report["counts"] == dict(left_only=23, right_only=2, content=1,
                                     type=1, link_target=1, unchecked=0), report
    assert report["equal"] is False and report["differences"] == report["matched"] == 28
    assert "private-data" not in json.dumps(report) and str(root) not in json.dumps(report, ensure_ascii=False)
    pages = [compare(a, b, "--kind", "left_only", "--offset", str(start), "--limit", "16")
             for start in (0, 16)]
    assert [r["next_offset"] for r in pages] == [16, None]
    assert [e["path"] for r in pages for e in r["rows"]] == [f"private-name-{n:02d}" for n in range(23)]
    summary = compare(a, b, "--summary")
    assert "private-name" not in json.dumps(summary) and not summary["rows"]
    assert all(r["counts"] == summary["counts"] == report["counts"] for r in pages)
    only = compare(a, b, "--kind", "content")
    assert only["rows"] == [dict(kind="content", path="子層/同大小")]
    for args in [("--kind", "x"), ("--summary", "--limit", "1"), ("--limit", "0"),
                 ("--offset", "32769"), ("--limit", "4", "--limit", "5")]:
        compare(a, b, *args, ok=False)
    print("唯讀比較、單邊目錄、隱藏檔、類型、連結、篩選、分頁和摘要通過")
    if sys.platform == "linux":
        original = invoke("--files", "compare-tree-json", a, b)
        if len(sys.argv) > 2:
            assert original == invoke("--files", "compare-tree-json", a, b, exe=sys.argv[2])
        assert json.loads(original)["rows"] == report["rows"]
        for deferred in (False, True):
            mcp(a, b, deferred, [*pages, summary, only])
        raw = os.fsencode(a) + b"/bad-\xff"
        with open(raw, "wb"):
            pass
        assert any(e.get("path_hex") == b"bad-\xff".hex() for e in compare(a, b)["rows"])
        print("檔案管理員、一般與按需 MCP、非 UTF-8 路徑通過")
    with tempfile.TemporaryDirectory(dir=tmp) as s:
        x, y = Path(s) / "X", Path(s) / "Y"
        with socket.socket(socket.AF_UNIX) as one, socket.socket(socket.AF_UNIX) as two:
            for folder, sock in [(x, one), (y, two)]:
                folder.mkdir()
                sock.bind(str(folder / "sock"))
            partial = compare(x, y)
            assert partial["equal"] is None and partial["unchecked"] == 1
            print("未檢查項目不會判定相同")

    # 使用 JSON 需要跳脫的檔名，在不到 2,000 個空檔時就能測到傳輸邊界。
    c, d = root / "批次", root / "對照"
    c.mkdir()
    d.mkdir()
    names = [f"{i:04d}" + "\x01" * 190 for i in range(1800)]
    for name in names:
        (c / name).touch()
    page = compare(c, d, "--limit", "32768")
    assert page["rows_truncated"] and not page["limited"] and page["matched"] == len(names)
    assert 0 < page["next_offset"] == len(page["rows"]) < len(names)
    tail = compare(c, d, "--offset", str(page["next_offset"]), "--limit", "32768")
    assert tail["next_offset"] is None
    assert [e["path"] for e in page["rows"] + tail["rows"]] == names
    print("超出單批傳輸上限仍可按序取完，無遺漏或重複")
