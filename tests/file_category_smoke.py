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
    for invalid in ("suffix:", "suffix:unknown", "suffix:none suffix:present", "suffix:none ext:sh",
                    "kind:link suffix:none", "kind:folder suffix:present", "storage:", "storage:invalid", "storage:linked kind:folder",
                    "kind:link storage:compact", "type:", "type:metadata", "type:hard-links", "type:images kind:link",
                    "kind:folder type:other", "type:unknown", "perm:", "perm:unknown",
                    "perm:readonly kind:link", "kind:folder perm:executable"):
        res = subprocess.run([sys.argv[1], "--files", "search-filtered-json", root, invalid],
                             capture_output=True, timeout=10)
        assert res.returncode, invalid
    criteria = "type:documents TYPE:CODE type:images -ext:jpg size:1B.."
    expected = sorted([samples["documents"], samples["code"]])
    invoke("--files", "saved-search-add", "分類", "criteria", root, criteria, "visible")
    assert sorted(Path(p).name for p in invoke("--files", "saved-search-run", "分類").splitlines()) == expected
    result = json.loads(invoke("--files", "search-content-json", root, "marker", "--filter", criteria))
    assert names(result) == expected, result
    modes = {"ro.sh": 0o444, "run.sh": 0o755, "both.sh": 0o555, "rw.sh": 0o644,
             "group.sh": 0o454, "other.sh": 0o446}
    for name, mode in modes.items():
        (root / name).write_text("first\nmarker\n")
        (root / name).chmod(mode)
    (root / "link.sh").symlink_to("both.sh")
    (root / "folder.sh").mkdir()
    for perm, hits in [("readonly", ["both.sh", "group.sh", "ro.sh"]),
                       ("executable", ["both.sh", "group.sh", "run.sh"])]:
        result = json.loads(invoke("--files", "search-filtered-json", root, "perm:" + perm))
        assert names(result) == hits, result
    criteria = "perm:readonly PERM:executable ext:sh"
    expected = ["both.sh", "group.sh"]
    invoke("--files", "saved-search-add", "權限", "criteria", root, criteria, "visible")
    assert sorted(Path(p).name for p in invoke("--files", "saved-search-run", "權限").splitlines()) == expected
    source = root / "來源.dat"
    source.write_text("first\nmarker\n")
    os.link(source, root / "別名.dat")
    (root / "副本.dat").write_bytes(source.read_bytes())
    (root / "捷徑.dat").symlink_to(source)
    sparse = root / "稀疏.dat"
    with sparse.open("wb") as stream:
        stream.truncate(1048576)
    assert sparse.stat().st_blocks * 512 < sparse.stat().st_size
    os.link(sparse, root / "稀疏別名.dat")
    linked = sorted(["來源.dat", "別名.dat"])
    compact = sorted(["稀疏.dat", "稀疏別名.dat"])
    assert names(json.loads(invoke("--files","search-filtered-json",root,"storage:linked"))) == sorted(linked+compact)
    assert names(json.loads(invoke("--files","search-filtered-json",root,"storage:compact ext:dat"))) == compact
    combined = "storage:linked STORAGE:compact size:1MiB"
    invoke("--files","saved-search-add","儲存空間","criteria",root,combined,"visible")
    assert sorted(Path(p).name for p in invoke("--files","saved-search-run","儲存空間").splitlines()) == compact
    group = root / "檔名"
    group.mkdir()
    for filename in ("README", "備忘.", ".env", ".env.local", "a.tar.gz", "未分類.xyz"):
        (group / filename).write_text("marker")
    (group / "README").chmod(0o755)
    (group / "連結").symlink_to("README")
    (group / "目錄").mkdir()
    for condition, hits in [("suffix:none", ["README", "備忘."]),
                            ("SUFFIX:present -ext:gz", ["未分類.xyz"]),
                            ("suffix:present ext:gz", ["a.tar.gz"]),
                            ("suffix:none perm:executable", ["README"])]:
        result = json.loads(invoke("--files", "search-filtered-json", group, condition))
        assert names(result) == sorted(hits), result
    for condition, dot in [("suffix:none", ".env"), ("suffix:present", ".env.local")]:
        files = [Path(f).name for f in invoke("--files", "search-filtered", group, condition).splitlines()]
        assert sorted(f for f in files if f.startswith(".")) == [dot], files
    invoke("--files","saved-search-add","副檔名","criteria",group,"suffix:none","visible")
    assert sorted(Path(f).name for f in invoke("--files","saved-search-run","副檔名").splitlines()) == ["README","備忘."]
    requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    category_query = "type:documents TYPE:CODE type:images -ext:jpg size:1B.. -ext:sh"
    for i, (tool, args) in enumerate([
        ("host_filtered_search", dict(query=category_query)),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=category_query)),
        ("host_filtered_search", dict(query=criteria)),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=criteria)),
        ("host_filtered_search", dict(query=combined)),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter="storage:linked")),
        ("host_filtered_search", dict(query="dir:檔名 suffix:none")),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter="dir:檔名 suffix:present -ext:gz")),
    ], 2):
        requests.append(dict(id=i, method="tools/call", params=dict(name=tool, arguments=dict(path=str(root), **args))))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    output = invoke("--mcp", "--allow", "host_filtered_search,host_filtered_text_search", data=wire)
    replies = {r["id"]: r["result"] for r in map(json.loads, output.splitlines())}
    for i in (2, 3):
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == sorted([samples["documents"], samples["code"]]), replies[i]
    for i in (4, 5):
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == expected, replies[i]
    for i, hits in [(6,compact), (7,linked), (8,["README","備忘."]), (9,["未分類.xyz"])]:
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == hits, replies[i]
    (root / "稀疏別名.dat").unlink()
    assert not invoke("--files","saved-search-run","儲存空間").strip()
    assert all(m["line"] == 2 for i in (3, 5) for m in replies[i]["structuredContent"]["matches"])
    print("硬連結、配置空間、十種檔案類別、權限、衝突條件、儲存重開、內容及 MCP 搜尋通過")
