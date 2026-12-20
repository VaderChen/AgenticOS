"""以暫存檔交叉核對檔案管理員、CLI 與 MCP 的批次更名、預覽、復原和重做。"""
import json
import os
import pwd
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, data="", ok=True):
    p = subprocess.run([sys.argv[1], *args], input=data, capture_output=True,
                       text=True, timeout=12, env=env)
    assert (p.returncode == 0) == ok, (args, p.stdout[:256], p.stderr)
    return p.stdout


def mcp(op, args, ok=True):
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized"),
             dict(id=2, method="tools/call", params=dict(name=op, arguments=args))]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
    result = json.loads(run("--mcp", "--allow", op, data=wire).splitlines()[-1])["result"]
    assert result["isError"] == (not ok), result
    if ok:
        return result["structuredContent"]


def preview(mode, text, names, **extra):
    request = json.dumps(dict(mode=mode, text=text, names=names, **extra))
    return json.loads(run("--files", "rename-preview-json", folder, data=request))


# MCP 由帳號資料取得家目錄，CLI 則讀取 HOME。兩者須共用拋棄式的復原紀錄。
if os.geteuid() == 0 or pwd.getpwuid(os.geteuid()).pw_dir != "/tmp" or Path.home() != Path("/tmp"):
    sys.exit("請使用家目錄為 /tmp 的容器測試帳號")
if Path("/tmp/.config/agenticos").exists():
    sys.exit("請使用尚無復原紀錄的新容器")

with tempfile.TemporaryDirectory() as home:
    env = dict(os.environ, XDG_DATA_HOME=home)
    folder = Path(home) / "資料"
    folder.mkdir()
    for name in ["a.txt", "xa.txt", "b.txt", "c.txt", "a\nb", "--help"]:
        (folder / name).write_text(name)
    (folder / "d.v1").mkdir()
    before = set(folder.iterdir())
    names = ["a.txt", "xa.txt"]
    op = "host_rename_preview"
    args = dict(path=str(folder), request=json.dumps(dict(mode="prefix", text="x", names=names)))
    plan = preview("prefix", "x", names)
    assert plan["changes"] == 2 and plan["blocked"] == 0 and plan["token"], plan
    assert json.loads(run("--local-tool", op, json.dumps(args))) == plan
    assert mcp(op, args) == plan
    rules = ["prefix", "x", *names]
    ui = run("--files", "--ui", "rename-preview", folder, *rules).splitlines()
    assert ui == ["M\t" + plan["token"] + "\t2\t2\t0", "r\ta.txt\txa.txt", "r\txa.txt\txxa.txt"], ui
    assert preview("prefix", "x", names[:1])["rows"][0]["state"] == "conflict"
    blocked = preview("replace", "a", ["a.txt", "c.txt", "missing"], replacement="b")
    assert [r["state"] for r in blocked["rows"]] == ["conflict", "same", "missing"]
    assert blocked["blocked"] == 2 and blocked["unchanged"] == 1 and blocked["token"] is None
    assert preview("replace", "z", names, replacement="")["token"] is None
    assert preview("suffix", "x" * 255, names)["rows"][0]["state"] == "invalid"
    assert preview("suffix", "！", ["a\nb", "--help"])["rows"][0]["new"] == "a\nb！"
    for pos, expected in [("before", ["009-圖.txt", "010-圖"]), ("after", ["圖-009.txt", "圖-010"])]:
        rows = preview("number", "圖", ["a.txt", "d.v1"], start="009", position=pos)["rows"]
        assert [r["new"] for r in rows] == expected
    custom = dict(mode="number", start="099", position="before", separator="_", names=["a.txt", "d.v1"])
    original = mcp(op, dict(path=str(folder), request=json.dumps(custom)))
    assert [r["new"] for r in original["rows"]] == ["099_a.txt", "100_d.v1"]
    ui = run("--files", "--ui", "rename-preview", folder, "number-with", "", "099", "before", "_", "a.txt", "d.v1")
    assert ui.splitlines()[0].split("\t")[1] == original["token"]
    assert preview("number", "", ["a.txt"], start="02", position="after", separator="")["rows"][0]["new"] == "a02.txt"
    assert preview("number", "", ["a.txt"], start="02", position="after")["rows"][0]["new"] == "a-02.txt"
    for bad_sep in ["/", "a\0", "界"*86, None]:
        run("--files", "rename-preview-json", folder, data=json.dumps(dict(custom,separator=bad_sep)), ok=False)
    for bad in [dict(names=n) for n in [[], [".."], ["a/b"], ["a\0"], ["a", "a"], list(map(str, range(65)))]] + [
            dict(mode="number"), dict(mode="replace"), dict(unknown=True), dict(text="/")]:
        request = dict(mode="prefix", text="x", names=names)
        request.update(bad)
        run("--files", "rename-preview-json", folder, data=json.dumps(request), ok=False)
    assert set(folder.iterdir()) == before
    (folder / "xxa.txt").touch()
    run("--files", "rename-apply", folder, plan["token"], *rules, ok=False)
    assert (folder / "a.txt").read_text() == "a.txt"
    (folder / "xxa.txt").unlink()
    (folder / "a.txt").rename(folder / "original")
    (folder / "a.txt").write_text("a.txt")
    run("--files", "rename-apply", folder, plan["token"], *rules, ok=False)
    run("--files", "rename-apply", folder, preview("prefix", "x", names)["token"], *rules)
    assert (folder / "xxa.txt").read_text() == "xa.txt" and (folder / "xa.txt").read_text() == "a.txt"
    # 桌面套用的紀錄也能由 Agent 查詢並復原。
    path = dict(path=str(folder))
    status = "host_rename_undo_status"
    undo = "host_rename_undo"
    redo_status = "host_rename_redo_status"
    redo = "host_rename_redo"
    apply = "host_rename_apply"
    empty = dict(id=None, ready=0, occupied=0, changed=0)
    tools = {op: True, status: True, redo_status: True, apply: False, undo: False, redo: False}
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized"), dict(id=2, method="tools/list")]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
    listed = run("--mcp", "--allow", ",".join(tools), data=wire)
    schemas = {t["name"]: t for t in json.loads(listed.splitlines()[-1])["result"]["tools"]}
    assert set(schemas) == set(tools)
    for name, read_only in tools.items():
        assert schemas[name]["annotations"] == dict(readOnlyHint=read_only, destructiveHint=not read_only,
                                                    openWorldHint=False)
    assert set(schemas[redo]["inputSchema"]["required"]) == {"path", "redo_id"}
    assert mcp(redo_status, path) == empty
    history = Path("/tmp/.config/agenticos/file-renames.json")
    # 新更名保留原本的紀錄格式，既有安裝的復原識別碼仍可使用。
    legacy = json.loads(history.read_bytes())["batches"][-1]
    assert set(legacy) == {"directory", "folder", "entries", "id"}
    assert all(set(row) == {"before", "after", "stamp"} for row in legacy["entries"])
    prior = mcp(status, path)
    assert prior["ready"] == 2, prior
    prior_args = dict(path, undo_id=prior["id"])
    assert mcp(undo, prior_args) == dict(restored=2, remaining=0, error=None)
    assert (folder / "a.txt").read_text() == "a.txt"
    retry = mcp(redo_status, path)
    assert retry["ready"] == 2 and retry["id"] != prior["id"]
    assert json.loads(run("--files", "rename-redo-status", folder, "--json")) == retry
    assert run("--files", "--ui", "rename-redo-status", folder).strip() == f"G\t{retry['id']}\t2\t0\t0"
    assert json.loads(run("--local-tool", redo_status, json.dumps(path))) == retry
    redo_args = dict(path, redo_id=retry["id"])
    mcp(undo, dict(path, undo_id=retry["id"]), ok=False)
    mcp(redo, dict(path, redo_id=prior["id"]), ok=False)
    mcp(redo, dict(redo_args, path="."), ok=False)
    mcp(redo, dict(path, redo_id="bad"), ok=False)
    assert mcp(status, path) == empty
    (folder / "xxa.txt").write_text("外部檔案")
    assert mcp(redo_status, path)["occupied"] == 2
    mcp(redo, redo_args, ok=False)
    assert (folder / "xxa.txt").read_text() == "外部檔案" and (folder / "a.txt").read_text() == "a.txt"
    (folder / "xxa.txt").unlink()
    assert mcp(redo, redo_args) == dict(redone=2, remaining=0, error=None)
    assert (folder / "xxa.txt").read_text() == "xa.txt" and (folder / "xa.txt").read_text() == "a.txt"
    assert mcp(redo_status, path) == empty
    mcp(undo, prior_args, ok=False)
    mcp(redo, redo_args, ok=False)
    new_id = mcp(status, path)["id"]
    assert new_id not in (retry["id"], prior["id"])
    assert json.loads(run("--files", "rename-undo-json", folder, new_id))["restored"] == 2
    mcp(redo, redo_args, ok=False)
    retry = mcp(redo_status, path)
    numbered = dict(path, request=json.dumps(custom))
    token = mcp(op, numbered)["token"]
    mcp(apply, dict(path, request=json.dumps(dict(custom,separator="")), token=token), ok=False)
    result = mcp(apply, dict(numbered, token=token))
    assert mcp(redo_status, path) == empty
    mcp(redo, dict(path, redo_id=retry["id"]), ok=False)
    assert result["renamed"] == 2 and (folder / "099_a.txt").read_text() == "a.txt"
    assert (folder / "100_d.v1").is_dir()
    assert mcp(undo, dict(path,undo_id=result["undo_id"]))["restored"] == 2
    assert (folder / "d.v1").is_dir() and (folder / "a.txt").read_text() == "a.txt"
    token = mcp(op, args)["token"]
    mcp(apply, dict(args, token=token, request=json.dumps(dict(mode="prefix", text="z", names=names))), ok=False)
    applied = mcp(apply, dict(args, token=token))
    assert applied["recorded"] == applied["renamed"] == 2 and not applied["failures"], applied
    assert applied["undo_id"] == mcp(status, path)["id"] != prior["id"]
    current = dict(path, undo_id=applied["undo_id"])
    mcp(undo, prior_args, ok=False)
    mcp(apply, dict(args, token=token), ok=False)
    (folder / "a.txt").write_text("占用")
    assert mcp(status, path)["occupied"] > 0
    mcp(undo, current, ok=False)
    assert (folder / "a.txt").read_text() == "占用" and (folder / "xxa.txt").exists()
    (folder / "a.txt").unlink()
    assert mcp(undo, current)["restored"] == 2
    mcp(undo, current, ok=False)
    assert mcp(status, path)["id"] is None
    args["request"] = json.dumps(dict(mode="replace", text="a", replacement="q", names=["a.txt", "b.txt"]))
    token = mcp(op, args)["token"]
    result = json.loads(run("--local-tool", apply, json.dumps(dict(args, token=token))))
    assert result["renamed"] == result["unchanged"] == 1
    (folder / "q.txt").write_text("變更")
    assert mcp(status, path)["changed"] == 1
    mcp(undo, dict(path, undo_id=result["undo_id"]), ok=False)
    assert (folder / "q.txt").read_text() == "變更" and not (folder / "a.txt").exists()
    for name in ("筆記", ".env", "照片.raw.jpg", "照片.raw.png"):
        (folder / name).write_text(name)
    (folder / "link.dat").symlink_to("筆記")
    files = ["筆記", ".env", "照片.raw.jpg", "d.v1", "link.dat"]
    change = dict(path, request=json.dumps(dict(mode="extension", text=".txt", names=files)))
    plan = mcp(op, change)
    assert plan == preview("extension", ".txt", files)
    assert [r["new"] for r in plan["rows"]] == ["筆記.txt", ".env.txt", "照片.raw.txt", "d.v1", "link.dat"]
    assert preview("extension", "", files)["rows"][2]["new"] == "照片.raw"
    assert preview("extension", "", [".env"])["unchanged"] == 1
    assert preview("extension", "txt", ["照片.raw.jpg", "照片.raw.png"])["blocked"] == 2
    assert preview("extension", "png", ["照片.raw.jpg"])["token"] is None
    for bad in [".", "..", "tar.gz", "x/y", " ", "x\n"]:
        run("--files", "rename-preview-json", folder, data=json.dumps(dict(mode="extension",text=bad,names=files)), ok=False)
    result = mcp(apply, dict(change, token=plan["token"]))
    assert result["renamed"] == 3 and result["unchanged"] == 2
    assert (folder / "照片.raw.txt").read_text() == "照片.raw.jpg"
    assert mcp(undo, dict(path,undo_id=result["undo_id"]))["restored"] == 3
    assert (folder / "link.dat").read_text() == "筆記" and (folder / ".env").read_text() == ".env"
    print("新增、替換、移除副檔名及保留目錄、連結和檔案內容通過")
    print("批次更名預覽、套用、跨介面復原、衝突及過期紀錄檢查通過")
    names = ["草稿-草稿-報告.raw.jpg", "報告-草稿.txt", "草稿-.txt"]
    for name in names:
        (folder / name).write_text(name)
    assert preview("strip_prefix", "草稿-", names)["blocked"] == 1
    assert preview("strip_suffix", ".txt", names)["unchanged"] == 3
    assert preview("strip_suffix", "-草稿", names)["rows"][1]["new"] == "報告.txt"
    assert preview("strip_suffix", ".v1", ["d.v1"])["rows"][0]["new"] == "d"
    (folder / "報告.txt").touch()
    assert preview("strip_suffix", "-草稿", [names[1]])["blocked"] == 1
    strip = dict(path, request=json.dumps(dict(mode="strip_prefix", text="草稿-", names=names[:2])))
    plan = mcp(op, strip)
    assert [r["new"] for r in plan["rows"]] == ["草稿-報告.raw.jpg", names[1]]
    result = mcp(apply, dict(strip, token=plan["token"]))
    assert result["renamed"] == 1 and result["unchanged"] == 1
    assert (folder / "草稿-報告.raw.jpg").read_text() == names[0]
    assert mcp(undo, dict(path, undo_id=result["undo_id"]))["restored"] == 1
    assert (folder / names[0]).read_text() == names[0]
    print("移除前後綴、空名稱、衝突、MCP 套用與復原通過")

    # 一般檔案取個別時間，目錄、連結與已含相同日期的檔案保留原名。
    env["TZ"] = "UTC"
    import datetime as dt
    instant = int(dt.datetime(2024, 2, 29, 22, 7, 8, tzinfo=dt.timezone.utc).timestamp())
    for i, name in enumerate(["日記.v1.txt", ".date-test", "2024-03-02-已整理"]):
        (folder / name).write_text(name)
        os.utime(folder / name, (instant,instant+i*86400))
    (folder / "副本").symlink_to("日記.v1.txt")
    request = dict(mode="date",source="modified",format="iso",position="before",
                   names=["日記.v1.txt",".date-test","d.v1","副本","2024-03-02-已整理"])
    def date_plan(**updates):
        req = json.dumps(dict(request,**updates))
        return json.loads(run("--files","rename-preview-json",folder,data=req))
    dated = date_plan()
    assert dated["changes"] == 2 and dated["unchanged"] == 3 and dated["token"], dated
    assert [r["new"] for r in dated["rows"]] == ["2024-02-29-日記.v1.txt","2024-03-01-.date-test",*request["names"][2:]]
    assert date_plan(format="compact",position="after",separator="")["rows"][0]["new"]=="日記.v120240229.txt"
    assert date_plan(format="datetime",position="after",separator="_")["rows"][0]["new"]=="日記.v1_2024-02-29_220708.txt"
    args = dict(path=str(folder),request=json.dumps(request))
    assert mcp(op,args)==dated
    ui = run("--files","--ui","rename-preview",folder,"date","modified","iso","before","-",*request["names"])
    assert ui.splitlines()[0].split("\t")[1]==dated["token"]
    for bad in [dict(source="accessed"),dict(format="custom"),dict(position="prefix"),dict(separator="/"),dict(text="x")]:
        run("--files","rename-preview-json",folder,data=json.dumps(dict(request,**bad)),ok=False)
    assert date_plan(separator="a"*245)["token"] is None
    blocked_file=folder / "2024-02-29-日記.v1.txt"
    blocked_file.touch()
    assert date_plan()["rows"][0]["state"]=="conflict" and date_plan()["token"] is None
    blocked_file.unlink()
    os.utime(folder / "日記.v1.txt",(instant,instant-86400))
    run("--files","rename-apply-json",folder,dated["token"],data=args["request"],ok=False)
    assert not blocked_file.exists() and (folder / ".date-test").exists()
    os.utime(folder / "日記.v1.txt",(instant,instant))
    applied=mcp(apply,dict(args,token=date_plan()["token"]))
    assert applied["renamed"]==2 and applied["unchanged"]==3
    assert blocked_file.read_text()=="日記.v1.txt"
    assert date_plan(names=[blocked_file.name])["unchanged"]==1
    assert mcp(undo,dict(path,undo_id=applied["undo_id"]))["restored"]==2
    assert (folder / "日記.v1.txt").read_text()=="日記.v1.txt"
    created = date_plan(source="created",names=["日記.v1.txt"])
    if created["blocked"]:
        assert created["rows"][0]["state"]=="date_unavailable" and created["token"] is None
    else:
        assert created["rows"][0]["new"].endswith("-日記.v1.txt")
    print("日期三格式、閏日、隱藏檔、連結、冪等、衝突、過期預覽、桌面與 MCP、復原通過",created["rows"][0]["state"])

    # 日期應按原來的結果重做，不受重做時的時區影響。新預覽則須依本地日曆。
    env["TZ"] = "CST-8"
    retry = mcp(redo_status, path)
    assert json.loads(run("--files", "rename-redo-json", folder, retry["id"]))["redone"] == 2
    assert blocked_file.read_text() == "日記.v1.txt"
    assert mcp(undo, dict(path, undo_id=mcp(status, path)["id"]))["restored"] == 2
    local = date_plan()
    assert local["rows"][0]["new"] == "2024-03-01-日記.v1.txt" and mcp(op, args) == local
    result = mcp(apply, dict(args, token=local["token"]))
    assert (folder / "2024-03-01-日記.v1.txt").read_text() == "日記.v1.txt"
    assert mcp(undo, dict(path, undo_id=result["undo_id"]))["restored"] == local["changes"]

    # 一般更名、不同資料夾的獨立歷史、同名替換與檔案變更。
    keep = mcp(redo_status, path)
    other = Path(home) / "其他"
    other.mkdir()
    other_args = dict(path=str(other))
    item = other / "原檔"
    item.write_text("第一版")
    def single():
        run("--files", "rename", item, "新名稱")
        uid = mcp(status, other_args)["id"]
        assert mcp(undo, dict(other_args, undo_id=uid))["restored"] == 1
        return mcp(redo_status, other_args)["id"]
    rid = single()
    mcp(redo, dict(path, redo_id=rid), ok=False)
    assert run("--files", "--ui", "rename-redo", other, rid).strip() == "U\t1\t0\t-"
    assert (other / "新名稱").read_text() == "第一版" and not item.exists()
    assert mcp(undo, dict(other_args, undo_id=mcp(status, other_args)["id"]))["restored"] == 1
    rid = mcp(redo_status, other_args)["id"]
    item.write_text("第二版，已修改")
    assert mcp(redo_status, other_args)["changed"] == 1
    mcp(redo, dict(other_args, redo_id=rid), ok=False)
    rid = single()
    item.rename(other / "保留")
    item.write_text("第二版，已修改")
    assert mcp(redo_status, other_args)["changed"] == 1
    mcp(redo, dict(other_args, redo_id=rid), ok=False)
    assert item.exists() and not (other / "新名稱").exists()
    assert mcp(redo_status, path) == keep
    print("跨日預覽、跨時區重做、單項與更名鏈、識別碼輪替、資料夾隔離、衝突及外部變更通過")

    # 同一 inode 有多個名稱。更名其中一個會更新所有硬連結的 ctime。
    pair = ["硬連結一", "硬連結二"]
    first, second = (folder / name for name in pair)
    first.write_text("共用內容")
    os.link(first, second)
    plan = preview("prefix", "新-", pair)
    run("--files", "rename-apply", folder, plan["token"], "prefix", "新-", *pair)
    for _ in range(2):
        assert mcp(undo, dict(path, undo_id=mcp(status, path)["id"]))["restored"] == 2
        assert first.samefile(second) and second.read_text() == "共用內容"
        rid = mcp(redo_status, path)["id"]
        assert json.loads(run("--local-tool", redo, json.dumps(dict(path, redo_id=rid))))["redone"] == 2
        assert (folder / "新-硬連結一").samefile(folder / "新-硬連結二")

    # 模擬一筆已記錄成功、一筆由其他程式移到目標、另一筆尚待重做的重試紀錄。
    three = ["甲", "乙", "丙"]
    for name in three:
        (folder / name).write_text(name)
    plan = preview("prefix", "副本-", three)
    run("--files", "rename-apply", folder, plan["token"], "prefix", "副本-", *three)
    assert mcp(undo, dict(path, undo_id=mcp(status, path)["id"]))["restored"] == 3
    rid = mcp(redo_status, path)["id"]
    saved = json.loads(history.read_bytes())
    rows = next(b["entries"] for b in saved["batches"] if b["id"] == rid)
    moved = next(e for e in rows if bytes.fromhex(e["before"]).decode() == "甲")
    done = (folder / "甲").rename(folder / "副本-甲")
    moved["applied"] = True
    moved["stamp"]["changed"] = divmod(done.stat().st_ctime_ns, 10**9)
    history.write_text(json.dumps(saved))
    (folder / "乙").rename(folder / "副本-乙")
    assert mcp(redo_status, path) == dict(id=rid, ready=1, occupied=0, changed=0)
    assert mcp(redo, dict(path, redo_id=rid)) == dict(redone=1, remaining=0, error=None)
    assert mcp(undo, dict(path, undo_id=mcp(status, path)["id"]))["restored"] == 2
    assert (folder / "副本-乙").read_text() == "乙" and not (folder / "乙").exists()
    assert all((folder / name).read_text() == name for name in ("甲", "丙"))
    print("MCP 讀寫標示、硬連結重複復原和重做、部分完成紀錄重試及外部操作隔離通過")
