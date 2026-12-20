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
    categories = json.loads(invoke("--storage-report", "--directory", root, "category"))
    assert categories["skipped"] == 1 and categories["groups"] == len(samples)
    assert {row["name"] for row in categories["items"]} == set(samples)
    snapshot = json.loads(invoke("--storage-report", "--inventory", root))
    assert "storage_report" in invoke("--find-tools", "按檔案類別統計容量", "--limit", "1")
    for category, filename in samples.items():
        result = json.loads(invoke("--files", "search-filtered-json", root, "type:" + category))
        assert names(result) == [filename], result
        rank = json.loads(invoke("--storage-report", "--directory", root, "file", "--category", category))
        assert [item["name"] for item in rank["items"]] == names(result)
        assert rank["summary"]["bytes"] == str((root / filename).stat().st_size)
        assert rank.pop("skipped") == 1 and rank["excluded"]["count"] == len(samples) - 1
        args = dict(request=json.dumps(dict(snapshot, group="file", category=category)))
        assert json.loads(invoke("--local-tool", "storage_report", data=json.dumps(args))) == rank
    print("十種檔案類別的容量、搜尋清單與本機工具排行相符")
    for invalid in ("allocated:", "allocated:1MiB..0", "allocated:0 allocated:2",
                    "kind:link allocated:1", "allocated:1 kind:folder", "allocated:>18446744073709551615",
                    "suffix:", "suffix:unknown", "suffix:none suffix:present", "suffix:none ext:sh",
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
    # 直接以檔案系統的配置區塊數核對，不假設所在磁碟的配置單位。
    disk = source.stat().st_blocks * 512
    assert disk > 0
    allocated = f"ext:dat storage:linked ALLOCATED:{disk}B"
    assert names(json.loads(invoke("--files", "search-filtered-json", root, allocated))) == linked
    assert names(json.loads(invoke("--files", "search-filtered-json", root, f"storage:linked allocated:<{disk}B"))) == compact
    assert names(json.loads(invoke("--files", "search-filtered-json", root, "size:1MiB allocated:..1023KiB"))) == compact
    assert names(json.loads(invoke("--files", "search-content-json", root, "marker", "--filter", allocated))) == linked
    invoke("--files","saved-search-add","已配置","criteria",root,allocated,"visible")
    assert sorted(Path(p).name for p in invoke("--files","saved-search-run","已配置").splitlines()) == linked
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
    # 故意讓較長的檔案只寫一個區塊，驗證兩種大小的順序相反。
    ranking = root / "配置排序"
    ranking.mkdir()
    long = ranking / "long.rank"
    short = ranking / "short.rank"
    long.write_text("marker\n")
    with long.open("ab") as stream:
        stream.truncate(900000)
    short.write_text("marker\n" + "x"*65536)
    assert long.stat().st_blocks < short.stat().st_blocks
    by_disk = "dir:配置排序 kind:file sort:allocated:desc"
    def check_ranked(items, paths):
        assert [item["path"] for item in items] == list(map(str, paths)), items
        assert [item["allocated_bytes"] for item in items] == [p.stat().st_blocks*512 for p in paths]
        assert all("size_bytes" not in item for item in items)
    check_ranked(json.loads(invoke("--files","search-filtered-json",root,by_disk))["matches"],[short,long])
    asc = invoke("--files","--sort","allocated:asc","search-filtered-json",root,by_disk)
    check_ranked(json.loads(asc)["matches"],[long,short])
    logical = json.loads(invoke("--files","search-filtered-json",root,by_disk.replace("allocated","size")))
    assert [r["size_bytes"] for r in logical["matches"]] == [long.stat().st_size,short.stat().st_size]
    invoke("--files","saved-search-add","依磁碟排序","criteria",root,by_disk,"visible")
    assert invoke("--files","saved-search-run","依磁碟排序").splitlines()==[str(short),str(long)]
    # 稀疏區包含 NUL，內容搜尋應維持略過二進位檔的行為。
    medium = ranking / "medium.rank"
    medium.write_text("marker\n" + "x"*32768)
    assert long.stat().st_blocks < medium.stat().st_blocks < short.stat().st_blocks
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
        ("host_filtered_search", dict(query="allocated:..1023KiB size:1MiB")),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=allocated)),
        ("host_filtered_search", dict(query=by_disk)),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=by_disk)),
    ], 2):
        requests.append(dict(id=i, method="tools/call", params=dict(name=tool, arguments=dict(path=str(root), **args))))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    output = invoke("--mcp", "--allow", "host_filtered_search,host_filtered_text_search", data=wire)
    replies = {r["id"]: r["result"] for r in map(json.loads, output.splitlines())}
    for i in (12, 13):
        assert not replies[i]["isError"], replies[i]
        check_ranked(replies[i]["structuredContent"]["matches"],[short,medium,long] if i==12 else [short,medium])
    for i in (2, 3):
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == sorted([samples["documents"], samples["code"]]), replies[i]
    for i in (4, 5):
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == expected, replies[i]
    for i, hits in [(10,compact), (11,linked), (6,compact), (7,linked), (8,["README","備忘."]), (9,["未分類.xyz"])]:
        assert not replies[i]["isError"] and names(replies[i]["structuredContent"]) == hits, replies[i]
    (root / "稀疏別名.dat").unlink()
    assert not invoke("--files","saved-search-run","儲存空間").strip()
    assert all(m["line"] == 2 for i in (3, 5) for m in replies[i]["structuredContent"]["matches"])
    # 標籤可跨越不符合條件的父目錄，排除任一色時也排除同時有其他色的項目。
    tagged = root / "專案"
    tagged.mkdir()
    child = tagged / "子目錄"
    child.mkdir()
    colors = "red orange yellow green blue purple gray".split()
    for color in colors:
        file = tagged / (color + ".txt")
        file.write_text("first\nmarker")
        invoke("--files", "tag-add", file, color)
    invoke("--files", "tag-add", tagged / "gray.txt", "red")
    invoke("--files", "tag-add", child, "purple")
    (child / "nested.txt").write_text("marker")
    invoke("--files", "tag-add", child / "nested.txt", "blue")
    (tagged / "plain.txt").write_text("marker")
    (tagged / "alias.txt").symlink_to("red.txt")
    (tagged / "alias-dir").symlink_to(child, target_is_directory=True)

    def tagged_names(query):
        return names(json.loads(invoke("--files", "search-filtered-json", tagged, query)))

    filtered = "tag:red TAG:blue -tag:gray ext:txt"
    wanted = ["blue.txt", "nested.txt", "red.txt"]
    assert tagged_names(filtered) == wanted
    assert tagged_names("scope:volume " + filtered) == wanted
    assert tagged_names("tag:none") == ["plain.txt"]
    assert tagged_names("tag:none tag:purple kind:file") == ["plain.txt", "purple.txt"]
    assert tagged_names("kind:folder -tag:none") == ["子目錄"]
    assert tagged_names("-tag:none depth:1 kind:file") == sorted(c + ".txt" for c in colors)
    assert tagged_names("-tag:red -tag:none tag:gray") == []
    for color in colors:
        expected_color = [color + ".txt"] + (["gray.txt"] if color == "red" else [])
        assert tagged_names("kind:file depth:1 tag:" + color) == sorted(expected_color)
    for invalid in ("tag:", "-tag:bogus", "tag:red -tag:red", "kind:link tag:none"):
        assert invoke("--files", "--ui", "select-filter", tagged, invalid) == "E\tsearch_criteria\n"
    assert names(json.loads(invoke("--files", "search-content-json", tagged, "marker", "--filter", filtered))) == wanted
    invoke("--files", "saved-search-add", "多色", "criteria", tagged, filtered, "visible")
    assert sorted(Path(line).name for line in invoke("--files", "saved-search-run", "多色").splitlines()) == wanted
    for tool, args, phrase in [
        ("host_filtered_search", dict(query=filtered), "尋找未標記檔案"),
        ("host_filtered_text_search", dict(query="marker", mode="literal", filter=filtered), "依標籤搜尋內文"),
    ]:
        assert tool in invoke("--find-tools", phrase, "--limit", "1")
        args["path"] = str(tagged)
        call = dict(id=2, method="tools/call", params=dict(name=tool, arguments=args))
        wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in [*requests[:2], call])
        result = json.loads(invoke("--mcp", "--allow", tool, data=wire).splitlines()[-1])["result"]
        assert not result["isError"] and names(result["structuredContent"]) == wanted, result
    invoke("--files", "tag-remove", tagged / "red.txt", "red")
    assert tagged_names("tag:none") == ["plain.txt", "red.txt"]
    assert sorted(Path(line).name for line in invoke("--files", "saved-search-run", "多色").splitlines()) == wanted[:2]
    print("檔案類別、權限、配置空間、多色標籤、衝突條件、儲存重開、內容及 MCP 搜尋通過")
