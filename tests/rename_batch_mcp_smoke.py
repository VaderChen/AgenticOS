"""以暫存檔交叉核對檔案管理員、CLI 與 MCP 的批次更名、預覽及復原。"""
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
    apply = "host_rename_apply"
    prior = mcp(status, path)
    assert prior["ready"] == 2, prior
    prior_args = dict(path, undo_id=prior["id"])
    assert mcp(undo, prior_args) == dict(restored=2, remaining=0, error=None)
    assert (folder / "a.txt").read_text() == "a.txt"
    numbered = dict(path, request=json.dumps(custom))
    token = mcp(op, numbered)["token"]
    mcp(apply, dict(path, request=json.dumps(dict(custom,separator="")), token=token), ok=False)
    result = mcp(apply, dict(numbered, token=token))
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
