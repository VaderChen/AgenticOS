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
    quarter = noon.replace(month=1 + ((noon.month - 1) // 3) * 3, day=1)
    year = noon.replace(month=1, day=1)
    last_quarter_end = quarter - timedelta(days=1)
    last_quarter = last_quarter_end.replace(month=last_quarter_end.month - 2, day=1)
    last_year = year.replace(year=year.year - 1)
    samples = {-1, 0, 1, 6, 7, 29, 30, (noon-last_quarter).days, (noon-last_year).days}
    for days in samples:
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
    monday = noon - timedelta(days=noon.weekday())
    first = noon.replace(day=1)
    prev_end = first - timedelta(days=1)
    for token, start, end in [
        ("thisquarter", quarter, noon), ("lastquarter", last_quarter, last_quarter_end),
        ("thisyear", year, noon), ("lastyear", last_year, year-timedelta(days=1)),
        ("thisweek", monday, noon), ("lastweek", monday-timedelta(days=7), monday-timedelta(days=1)),
        ("thismonth", first, noon), ("lastmonth", prev_end.replace(day=1), prev_end),
    ]:
        expected = sorted(n for n in samples if start <= noon-timedelta(days=n) <= end)
        query = f"ext:txt modified:{token}"
        assert names(invoke("--files", "search-filtered", root, query)) == expected
        invoke("--files", "saved-search-add", token, "criteria", root, query, "visible")
        assert names(invoke("--files", "saved-search-run", token)) == expected
    criteria = "ext:txt modified:last7d"
    invoke("--files", "saved-search-add", "近期", "criteria", root, criteria, "visible")
    assert names(invoke("--files", "saved-search-run", "近期")) == [0, 1, 6]
    (root / "6.txt").unlink()
    assert names(invoke("--files", "saved-search-run", "近期")) == [0, 1]
    samples.remove(6)
    # 以固定日期的凌晨驗證 MCP 和 CLI 是否使用相同時區，避免受測試執行時刻影響。
    edge = root / "9000.edge"
    edge.write_text("boundary")
    stamp = datetime(2024, 4, 1, 0, 15).timestamp()
    os.utime(edge, (stamp, stamp))
    boundary = "ext:edge modified:2024-04-01"
    assert names(invoke("--files", "search-filtered", root, boundary)) == [9000]
    requests = [
        dict(method="initialize", id=1, params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
    ]
    for i, (tool, args) in enumerate([
        ("host_filtered_search", dict(query=criteria)),
        ("host_filtered_search", dict(query="ext:txt modified:thismonth")),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter="modified:lastweek")),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=criteria)),
        ("host_filtered_search", dict(query="ext:txt modified:lastyear")),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter="modified:lastquarter")),
        ("host_filtered_search", dict(query=boundary)),
    ], 2):
        requests.append(dict(method="tools/call", id=i, params=dict(name=tool, arguments=dict(path=str(root), **args))))
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **req))+"\n" for req in requests)
    replies = invoke("--mcp", "--allow", "host_filtered_search,host_filtered_text_search", data=raw)
    assert len(replies.splitlines()) == 8
    for reply in replies.splitlines()[1:]:
        result = json.loads(reply)["result"]
        assert not result["isError"], result
        matches = result["structuredContent"]["matches"]
        key = json.loads(reply)["id"]
        expected = [0, 1]
        if key == 3:
            expected = [n for n in [0, 1, 7, 29, 30] if noon-timedelta(days=n) >= first]
        if key == 4:
            expected = [n for n in [0, 1, 7, 29, 30] if monday-timedelta(days=7) <= noon-timedelta(days=n) < monday]
        if key == 6:
            expected = sorted(n for n in samples if last_year <= noon-timedelta(days=n) < year)
        if key == 7:
            expected = sorted(n for n in samples if last_quarter <= noon-timedelta(days=n) < quarter)
        if key == 8:
            expected = [9000]
        assert sorted(int(Path(m["path"]).stem) for m in matches) == expected, (key, expected, matches)
        if key in (4, 5, 7):
            assert all(m["line"] == 2 for m in matches)
    for term in ["上季修改的檔案", "files modified this year", "昨年変更したファイル", "이번 분기 수정한 파일", "上月修改的檔案", "files modified this week", "先週変更したファイル", "이번 달 수정한 파일", "今天修改的檔案", "files modified yesterday", "今日変更したファイル", "오늘 수정한 파일"]:
        tools = json.loads(invoke("--find-tools", term, "--limit", "1", "--json"))
        assert tools["matches"][0]["tool"]["name"] == "host_filtered_search", term
    print("相對日期、儲存條件、MCP 檔名與內容搜尋、四語探索通過")
