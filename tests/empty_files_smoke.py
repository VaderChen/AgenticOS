"""隔離 Linux 一般帳號測試，確認空檔案與未配置區塊的稀疏檔分開判斷。"""
import json
import os
from pathlib import Path
from subprocess import check_output
from tempfile import TemporaryDirectory

assert os.getuid() != 0
with TemporaryDirectory() as folder:
    root = Path(folder)
    (root / "sub").mkdir()
    (root / "sub/.keep").touch()
    (root / "empty").touch()
    (root / "alias").hardlink_to(root / "empty")
    (root / "link").symlink_to("empty")
    (root / "empty-dir").mkdir()
    os.mkfifo(root / "fifo")
    with (root / "sparse").open("wb") as stream:
        stream.truncate(1024 * 1024)
    assert not (root / "sparse").stat().st_blocks
    cmd = ["agenticos-monitor", "disk-usage", folder]
    assert "empty_files" not in json.loads(check_output(cmd + ["--json"]))
    flags = ["--empty-files", "--empty-dirs", "--files", "--json"]
    report = json.loads(check_output(cmd + flags))
    assert report["empty_directories"]["count"] == 1 and report["duplicate_links"] == 1
    empty = report["empty_files"]
    names = [r["name"] for r in empty["largest"]]
    assert empty["count"] == 2 and names in (["alias","sub/.keep"],["empty","sub/.keep"]), report
    assert all(r["kind"] == "file" for r in empty["largest"])
    assert "空檔案 2 個，列出 1 個" in check_output(cmd + ["1","--empty-files"], text=True)
    for phrase in ["尋找空檔案", "find empty files", "空のファイルを検索", "빈 파일 찾기"]:
        found = check_output(["agenticos","--find-tools",phrase,"--limit","1","--json"])
        assert json.loads(found)["matches"][0]["tool"]["name"] == "directory_empty_files", phrase
    tool = "directory_empty_files"
    for deferred in [False,True]:
        call = dict(name=tool, arguments=dict(path=folder,limit="1"))
        if deferred:
            call = dict(name="agenticos.call",arguments=call)
        msgs = [dict(id=1,method="initialize",params={"protocolVersion":"2025-11-25"}),
                dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=call)]
        data = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in msgs)
        result = check_output(["agenticos","--mcp","--allow",tool]+(["--defer-tools"] if deferred else []),
                              input=data,text=True,timeout=10)
        reply = json.loads(result.splitlines()[-1])["result"]
        assert not reply["isError"], reply
        rows = reply["structuredContent"]["empty_files"]
        assert rows["count"] == 2 and rows["largest"] == empty["largest"][:1]
    print("空檔案、硬連結、稀疏檔、隱藏檔、符號連結、FIFO、四語搜尋及兩種 MCP 通過")

    # 排行限制不影響整棵樹的統計，符號連結、FIFO 和目錄本身不計入一般檔案。
    data_file = root / "sub/payload"
    data_file.write_bytes(b"data" * 1300)
    (root / "copy").hardlink_to(data_file)
    (root / "pointer").symlink_to(data_file)
    expected = (1024 * 1024 + 5200, data_file.stat().st_blocks * 512, 2)
    keys = ("regular_logical_bytes", "regular_allocated_bytes", "duplicate_links")
    limited = json.loads(check_output(cmd + ["1", "--json"]))
    assert tuple(limited[k] for k in keys) == expected, limited
    assert limited["allocated_bytes"] >= limited["regular_allocated_bytes"]
    assert len(limited["largest"]) == 1
    assert "一般檔案邏輯大小" in check_output(cmd, text=True)
    identity = f"{root.stat().st_dev}:{root.stat().st_ino}"
    for mode in ["--ui-zero", "--ui-storage"]:
        lines = check_output(cmd + [mode, identity], text=True).splitlines()
        values = next(line for line in lines if line.startswith("U\t")).split("\t")[1:]
        assert len(values) == (5 if mode == "--ui-zero" else 8)
        if mode == "--ui-storage":
            assert tuple(map(int, values[5:])) == expected

    tool = "directory_disk_usage"
    for deferred in [False, True]:
        call = dict(name=tool, arguments=dict(path=folder, limit="1"))
        if deferred:
            call = dict(name="agenticos.call", arguments=call)
        msgs[-1]["params"] = call
        data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in msgs)
        result = check_output(["agenticos", "--mcp", "--allow", tool] + (["--defer-tools"] if deferred else []),
                              input=data, text=True, timeout=10)
        reply = json.loads(result.splitlines()[-1])["result"]
        assert not reply["isError"], reply
        summary = reply["structuredContent"]
        if "stdout" in summary:
            summary = json.loads(summary["stdout"])
        assert tuple(summary[k] for k in keys) == expected, summary
    print("一般檔案邏輯大小、配置區塊、硬連結去重、桌面新舊協定與 MCP 一致")
