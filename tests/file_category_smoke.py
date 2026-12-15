"""在 Linux 比對檔案類別、儲存搜尋及 MCP 的名稱與內容查詢。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def invoke(*args, data=None):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=20)


def names(result):
    return sorted(Path(item["path"]).name for item in result["matches"])


with tempfile.TemporaryDirectory() as temp:
    os.environ["HOME"] = temp
    root = Path(temp) / "docs"
    root.mkdir()
    samples = dict(images="相片.JPG", documents="摘要.md", audio="聲音.flac",
                   video="影片.webm", archives="備份.tar.gz", packages="軟體.deb",
                   models="模型.gguf", code="範例.rs", other="無副檔名")
    samples["disk-images"] = "安裝.iso"
    (root / "資料夾.jpg").mkdir()
    (root / "連結.jpg").symlink_to(samples["images"])
    for filename in samples.values():
        (root / filename).write_text("first\nmarker\n")
    for category, filename in samples.items():
        result = json.loads(invoke("--files", "search-filtered-json", root, "type:" + category))
        assert names(result) == [filename], result
    for invalid in ("type:", "type:metadata", "type:hard-links", "type:images kind:link",
                    "kind:folder type:other", "type:unknown"):
        res = subprocess.run([sys.argv[1], "--files", "search-filtered-json", root, invalid],
                             capture_output=True, timeout=10)
        assert res.returncode, invalid
    criteria = "type:documents TYPE:CODE type:images -ext:jpg size:1B.."
    expected = sorted([samples["documents"], samples["code"]])
    invoke("--files", "saved-search-add", "分類", "criteria", root, criteria, "visible")
    assert sorted(Path(p).name for p in invoke("--files", "saved-search-run", "分類").splitlines()) == expected
    result = json.loads(invoke("--files", "search-content-json", root, "marker", "--filter", criteria))
    assert names(result) == expected, result
    requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for i, (tool, args) in enumerate([
        ("host_filtered_search", dict(query=criteria)),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=criteria)),
    ], 2):
        requests.append(dict(id=i, method="tools/call", params=dict(name=tool, arguments=dict(path=str(root), **args))))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    output = invoke("--mcp", "--allow", "host_filtered_search,host_filtered_text_search", data=wire)
    replies = {r["id"]: r["result"] for r in map(json.loads, output.splitlines())}
    for i in (2, 3):
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == expected, replies[i]
    assert all(m["line"] == 2 for m in replies[3]["structuredContent"]["matches"])
    print("十種檔案類別、衝突條件、儲存重開、內容及 MCP 搜尋通過")
