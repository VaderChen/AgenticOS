"""在 Linux 測試相對日期、儲存條件、內容搜尋與 MCP。"""
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def invoke(*args, data=None):
    return subprocess.check_output([binary, *args], input=data, text=True, timeout=30)


with tempfile.TemporaryDirectory() as temp:
    os.environ["HOME"] = temp
    root = Path(temp) / "docs"
    root.mkdir()
    noon = datetime.now().replace(hour=12, minute=0, second=0, microsecond=0)
    for days in [-1, 0, 1, 6, 7, 29, 30]:
        path = root / f"{days}.txt"
        path.write_text("first\nmarker\n")
        stamp = (noon - timedelta(days=days)).timestamp()
        os.utime(path, (stamp, stamp))

    def names(output):
        return sorted(int(Path(s).stem) for s in output.splitlines())

    for date, expected in [("today", [0]), ("yesterday", [1]), ("last7d", [0, 1, 6]),
                           ("last30d", [0, 1, 6, 7, 29]), ("yesterday..today", [0, 1])]:
        query = f"ext:txt modified:{date}"
        assert names(invoke("--files", "search-filtered", root, query)) == expected
    criteria = "ext:txt modified:last7d"
    invoke("--files", "saved-search-add", "近期", "criteria", root, criteria, "visible")
    assert names(invoke("--files", "saved-search-run", "近期")) == [0, 1, 6]
    (root / "6.txt").unlink()
    assert names(invoke("--files", "saved-search-run", "近期")) == [0, 1]
    requests = [
        dict(method="initialize", id=1, params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
    ]
    for i, (tool, args) in enumerate([
        ("host_filtered_search", dict(query=criteria)),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=criteria)),
    ], 2):
        requests.append(dict(method="tools/call", id=i, params=dict(name=tool, arguments=dict(path=str(root), **args))))
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **req))+"\n" for req in requests)
    replies = invoke("--mcp", "--allow", "host_filtered_search,host_filtered_text_search", data=raw)
    assert len(replies.splitlines()) == 3
    for reply in replies.splitlines()[1:]:
        result = json.loads(reply)["result"]
        assert not result["isError"], result
        matches = result["structuredContent"]["matches"]
        assert sorted(Path(m["path"]).name for m in matches) == ["0.txt", "1.txt"]
        if json.loads(reply)["id"] == 3:
            assert all(m["line"] == 2 for m in matches)
    for term in ["今天修改的檔案", "files modified yesterday", "今日変更したファイル", "오늘 수정한 파일"]:
        tools = json.loads(invoke("--find-tools", term, "--limit", "1", "--json"))
        assert tools["matches"][0]["tool"]["name"] == "host_filtered_search", term
    print("相對日期、儲存條件、MCP 檔名與內容搜尋、四語探索通過")
