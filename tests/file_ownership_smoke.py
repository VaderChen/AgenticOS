"""在隔離 Linux 容器中建構跨帳號範例，核對有效身分、連結與勾選。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def run(*args, desktop=True, wire="", fail=False):
    options = dict(user=1000, group=1000, extra_groups=[]) if desktop else {}
    proc = subprocess.run([binary, *args], input=wire, capture_output=True, text=True,
                          timeout=25, **options)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    return proc.stdout


def mcp(folder, deferred, desktop):
    names = "host_filtered_search"
    content = "host_filtered_text_search"
    options = ["--defer-tools"] if deferred else []
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized")]
    for i, (tool, args) in enumerate([
        (names, dict(query="owner:me group:primary ext:csv")),
        (names, dict(query="owner:other group:primary kind:link")),
        (content, dict(query="marker", mode="literal", filter="group:other owner:me ext:csv")),
        (names, dict(query="owner:me owner:0")),
    ], 2):
        request = dict(name=tool, arguments=dict(path=str(folder), **args))
        if deferred:
            request = dict(name="agenticos.call", arguments=request)
        calls.append(dict(id=i, method="tools/call", params=request))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in calls)
    out = run("--mcp", "--allow", names+","+content, *options, desktop=desktop, wire=wire)
    replies = {r["id"]: r["result"] for r in map(json.loads, out.splitlines())}
    for idx, expected in enumerate([{"自己的.csv"}, {"外部連結", "失效連結"}, {"專案.csv"}], 2):
        assert not replies[idx]["isError"], replies[idx]
        result = replies[idx]["structuredContent"]
        assert {Path(m["path"]).name for m in result["matches"]} == expected, result
        assert len(result["matches"]) == len(expected)
        for record in result["matches"]:
            stat = Path(record["path"]).lstat()
            assert (record["uid"], record["gid"]) == (stat.st_uid, stat.st_gid)
            if idx == 4:
                assert record["line"] == 2
    assert replies[5]["isError"]


def verify(folder):
    def write(name, uid, gid):
        path = folder / name
        path.write_text("抬頭\nmarker\n")
        path.chmod(0o644)
        os.chown(path, uid, gid)

    folder.chmod(0o755)
    write("自己的.csv", 1000, 1000)
    write("專案.csv", 1000, 2000)
    write("其他.csv", 2000, 1000)
    write(".隱藏.csv", 1000, 1000)
    write("系統.log", 0, 0)
    (folder / "共用").mkdir(mode=0o755)
    write("共用/子項.txt", 1000, 1000)
    for link, target in [("外部連結", "自己的.csv"), ("失效連結", "不存在")]:
        (folder / link).symlink_to(target)
        os.lchown(folder / link, 2000, 1000)

    def read(query):
        report = json.loads(run("--files", "search-filtered-json", folder, query))
        for item in report["matches"]:
            stat = Path(item["path"]).lstat()
            assert (item["uid"], item["gid"]) == (stat.st_uid, stat.st_gid)
        return [Path(row["path"]).name for row in report["matches"]]

    assert read("OWNER:me GROUP:primary ext:csv") == ["自己的.csv"]
    assert read("owner:1000 group:other") == ["專案.csv"]
    assert read("group:2000 kind:file") == ["專案.csv"]
    assert set(read("owner:other kind:link")) == {"外部連結", "失效連結"}
    assert not read("owner:me kind:link")
    assert read("owner:0 kind:folder") == ["共用"]
    assert read("owner:me dir:共用") == ["子項.txt"]
    assert read("group:0 owner:other ext:log sort:size:desc") == ["系統.log"]
    assert read("owner:2000 group:primary kind:file") == ["其他.csv"]
    assert read("owner:4294967294") == []
    no_filter = json.loads(run("--files", "search-filtered-json", folder, "ext:csv"))
    assert len(no_filter["matches"]) == 3 and all("uid" not in m and "gid" not in m for m in no_filter["matches"])
    for bad in ("owner:", "owner:+1", "owner:-1", "group:me", "owner:primary", "owner:0x10",
                "owner:4294967295", "group:4294967296", "owner:me OWNER:1000", "group:0 group:0"):
        run("--files", "search-filtered-json", folder, bad, fail=True)
        run("--files", "search-content-json", folder, "marker", "--filter", bad, fail=True)
        assert run("--files", "--ui", "select-filter", folder, bad) == "E\tsearch_criteria\n"
    # 相對身分以本次查詢的有效帳號為準。MCP 即使由系統服務啟動，仍應使用桌面帳號。
    assert run("--files", "search-filtered", folder, "owner:me kind:file", desktop=False).splitlines() == [str(folder / "系統.log")]
    for deferred in [False, True]:
        for desktop in [False, True]:
            mcp(folder, deferred, desktop)
    run("--files", "saved-search-add", "專案", "criteria", folder, "owner:me group:other", "visible")
    assert run("--files", "saved-search-run", "專案").splitlines() == [str(folder / "專案.csv")]
    print("檔案 UID、GID、有效帳號、跨目錄、連結本身、數值邊界、儲存搜尋、一般與按需 MCP 通過")


if __name__ == "__main__":
    if os.getuid() or os.getenv("AOS_OWNER_FIXTURE") != "1":
        sys.exit("本測試需在隔離的 Linux 容器設定 AOS_OWNER_FIXTURE=1，以不同 UID 和 GID 建立範例")
    with tempfile.TemporaryDirectory() as tmp:
        verify(Path(tmp))
