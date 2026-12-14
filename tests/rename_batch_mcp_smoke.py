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
    print("批次更名預覽、套用、跨介面復原、衝突及過期紀錄檢查通過")
