"""在可回報建立時間的 Linux 檔案系統測試條件搜尋、存檔與 MCP。"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

binary = sys.argv[1]


def run(*args, data=None):
    return subprocess.check_output([binary, *args], input=data, text=True, timeout=30)


def search(query):
    result = json.loads(run("--files", "search-filtered-json", root, query))
    assert result["skipped"] == 0 and not result["limited"], result
    return sorted(Path(item["path"]).name for item in result["matches"])


def check_mcp(deferred):
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    calls = [
        ("host_filtered_search", dict(query=condition)),
        ("host_filtered_text_search", dict(query="年度摘要", mode="literal", filter=condition)),
        ("host_filtered_search", dict(query="created:2001-01-01")),
        ("host_filtered_search", dict(query="created:2026-02-29")),
    ]
    for i, (name, args) in enumerate(calls, 2):
        params = dict(name=name, arguments=dict(path=str(root), **args))
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        messages.append(dict(id=i, method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
    output = run("--mcp", "--allow", "host_filtered_search,host_filtered_text_search",
                 *(["--defer-tools"] if deferred else []), data=wire)
    assert "不回傳這行" not in output
    replies = {r["id"]: r["result"] for r in map(json.loads, output.splitlines())}
    for i in (2, 3):
        assert not replies[i]["isError"], replies[i]
        matches = replies[i]["structuredContent"]["matches"]
        assert [item["path"] for item in matches] == [str(report)], matches
    assert replies[3]["structuredContent"]["matches"][0]["line"] == 2
    assert replies[4]["structuredContent"]["matches"] == []
    assert replies[5]["isError"]


with tempfile.TemporaryDirectory() as folder:
    os.environ["HOME"] = folder
    root = Path(folder) / "專案"
    root.mkdir()
    report = root / "年度報告.txt"
    report.write_text("不回傳這行\n年度摘要\n")
    os.utime(report, (978350400, 978350400))
    (root / ".private.txt").touch()
    (root / "失效連結").symlink_to("不存在")
    (root / "資料夾").mkdir()
    assert search("created:last7d") == sorted(["年度報告.txt", "失效連結", "資料夾"])
    assert search("kind:link created:>=last7d") == ["失效連結"]
    assert search("kind:folder created:..today") == ["資料夾"]
    assert search("created:<last7d") == []
    assert search("kind:file created:2001-01-01") == []
    assert search("created:2000-01-01..today ext:txt") == [report.name]
    condition = "scope:volume CREATED:last7d modified:<2010-01-01 accessed:<2010-01-01 ext:txt"
    assert search(condition) == [report.name]
    run("--files", "tag-add", report, "blue")
    assert search("tag:blue " + condition) == [report.name]
    # 搜尋內容後存取日可能改變，保留建立日與修改日驗證。
    condition = "created:last7d modified:<2010-01-01 ext:txt tag:blue"
    run("--files", "saved-search-add", "本週新增", "criteria", root, condition, "visible")
    assert run("--files", "saved-search-run", "本週新增").splitlines() == [str(report)]
    assert json.loads(run("--files", "search-content-json", root, "年度摘要", "--filter", condition))["matches"] == [
        dict(line=2, path=str(report))]
    for bad in ["created:", "created:today created:today", "created:2025-02-29", "created:>last7d..", "created:last0d"]:
        result = subprocess.run([binary, "--files", "search-filtered-json", root, bad], capture_output=True, timeout=10)
        assert result.returncode, bad
    for deferred in (False, True):
        check_mcp(deferred)
# Linux 的 procfs 不提供建立時間。只查名稱和中繼資料，不讀取虛擬檔案內容。
if Path("/proc/version").exists():
    assert run("--files", "--ui", "search-filtered", "/proc", "depth:1 glob:version").startswith("R\tf\t")
    assert run("--files", "--ui", "search-filtered", "/proc", "depth:1 glob:version created:today") == "S\t1\t0\n"
    assert run("--files", "--ui", "select-filter", "/proc", "glob:version created:today") == "E\tunsupported\n"
    print("建立時間缺值時略過搜尋項目並拒絕部分勾選通過")
print("建立日、舊修改日、標籤、斷鏈、資料夾、儲存搜尋、內容行號、無效條件、MCP 和延遲工具通過")
