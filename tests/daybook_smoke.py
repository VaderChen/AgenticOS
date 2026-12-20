"""用四個應用程式的正式寫入命令建立資料，核對總覽與 MCP 讀取界線。"""
import json
import os
from datetime import date, timedelta
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, data="", ok=True):
    p = subprocess.run([sys.argv[1], *args], input=data, env=env, text=True, capture_output=True, timeout=30)
    assert (p.returncode == 0) == ok, (args, p.stderr, p.stdout)
    return p.stdout


def request(op="daybook_query", ok=True, **fields):
    name = op.split("_")[0]
    out = run("--" + ("tasks" if name == "task" else name), data=json.dumps(dict(op=op, **fields)), ok=ok)
    return json.loads(out) if ok else None


def rpc(fields, *, deferred=False, allow="daybook_query", name="daybook_query", fail=False):
    params = dict(name=name, arguments=dict(request=json.dumps(fields)))
    if deferred:
        params = dict(name="agenticos.call", arguments=params)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in messages)
    reply = json.loads(run("--mcp", "--allow", allow, *(["--defer-tools"] if deferred else []),
                           data=wire).splitlines()[-1])
    if fail:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    assert not reply["result"]["isError"], reply
    return reply["result"]["structuredContent"]


with tempfile.TemporaryDirectory() as tmp:
    env = dict(os.environ, HOME=tmp, XDG_DATA_HOME=tmp)
    folder = Path(tmp, "agenticos")
    for label in ("office.daybook", "今日總覽", "Day Overview", "今日の予定", "오늘의 일정"):
        tools = json.loads(run("--find-tools", "app:"+label, "--limit", "12", "--json"))
        assert "daybook_query" in {v["tool"]["name"] for v in tools["matches"]}, label
    empty = request()
    assert empty["total"] == 0 and not empty["unavailable"] and empty["daily"] == [0]*7
    assert empty == rpc({}) == json.loads(run("--local-tool", "daybook_query", '{"request":"{}"}'))
    rpc(dict(op="task_create"), fail=True)
    rpc({}, name="task_create", fail=True)
    rpc({}, allow="task_query", fail=True)
    for op in ("task_create", "task_query", "calendar_query", "lending_return", "inventory_withdraw"):
        run("--daybook-ui", data=json.dumps(dict(op=op)), ok=False)
    for tool in ("--tasks-ui", "--lending-ui", "--inventory-ui", "--calendar-ui"):
        run(tool, data='{"op":"daybook_query"}', ok=False)
    for invalid in (dict(days=0), dict(days=32), dict(days=False), dict(date="2024-02-30"),
                    dict(source="mail"), dict(view="done"), dict(text="甲"*54), dict(path="private"),
                    dict(offset=1), dict(offset=999, revision=empty["revision"])):
        request(ok=False, **invalid)
    assert not list(folder.glob("*.json"))

    def day(n):
        return (date.fromisoformat(empty["today"]) + timedelta(days=n)).isoformat()

    request(date=day(-1), ok=False)
    request(date=day(2), view="today", ok=False)
    for title, n, start, end in (("已結束", -1, "", ""), ("交接", 0, "10:00", "10:30"),
                                 ("展示", 0, "09:15", "10:15"), ("全天", 0, "", ""),
                                 ("明日討論", 1, "10:00", "11:00"), ("範圍外", 7, "", "")):
        request("calendar_create", revision=request("calendar_query")["revision"],
                event=dict(title=title, date=day(n), time=start, end=end, category=1))
    tasks = [dict(title="交報告", due=day(0), important=True, list="企劃", note="不回傳這段"),
             dict(title="已完成", done=True, due=day(-1)), dict(title="沒有期限"),
             dict(title="舊待辦", due=day(-3)), dict(title="未來", due=day(6))]
    request("task_create", revision="empty", tasks=tasks)
    request("inventory_create", revision="empty", items=[
        dict(name="存貨", quantity=4, unit="包", lot="AZ12", expires=day(0), location="廚房"),
        dict(name="用完", quantity=0, unit="包", expires=day(-2)),
        dict(name="過期", quantity=2, unit="瓶", expires=day(-1))])
    for n, direction, amount in [(-1, "lent", 1), (3, "borrowed", 0), (4, "lent", 3)]:
        item = dict(name="腳架"+str(n), person="借用人", quantity=3, direction=direction,
                    start=day(-5), due=day(n), note="不回傳這段", unit="支")
        row = request("lending_create", revision=request("lending_query")["revision"], item=item)
        if amount:
            request("lending_return", id=row["item"]["id"], revision=row["revision"], amount=amount)

    def snapshot():
        return {f.name:(f.stat().st_mtime_ns, f.read_bytes()) for f in folder.iterdir() if f.is_file()}
    old = snapshot()
    p = request()
    assert p == rpc({}, deferred=True)
    assert p["counts"] == dict(today=5, overdue=3, upcoming=3, all=11), p
    assert p["daily"] == [5, 1, 0, 1, 0, 0, 1]
    assert [i["title"] for i in p["items"]] == ["全天", "展示", "交接", "交報告", "存貨", "舊待辦", "腳架-1", "過期"]
    assert p["items"][6]["remaining"] == 2
    assert request(text="展示")["items"][0]["overlap"]
    assert request(text="az12", source="inventory")["total"] == 1
    assert request(source="tasks", text="企劃")["items"][0]["important"]
    assert request(source="calendar", days=1)["total"] == 3
    assert request(source="lending", view="upcoming")["items"][0]["direction"] == "borrowed"
    assert request(date=day(1))["total"] == 1 and request(days=8)["total"] == 12
    assert request(view="overdue")["total"] == 3 and request(text="不回傳")["total"] == 0
    cursor = dict(offset=p["next_offset"], revision=p["revision"])
    after = rpc(cursor)
    assert after["next_offset"] is None and after["prev_offset"] == 0
    assert [i["title"] for i in after["items"]] == ["明日討論", "腳架3", "未來"]
    assert "不回傳" not in json.dumps([p, after], ensure_ascii=False)
    assert request(view="today", **cursor)["error"] == "daybook_changed"
    assert old == snapshot()
    request("task_create", revision=request("task_query")["revision"],
            tasks=[dict(title=f"同日 {i}", due=day(0)) for i in range(24)])
    assert request(**cursor)["error"] == "daybook_changed"
    first = request(view="today")
    ids = set()
    while True:
        ids.update(i["id"] for i in first["items"])
        if first["next_offset"] is None:
            break
        first = request(view="today", offset=first["next_offset"], revision=first["revision"])
    assert len(ids) == first["total"] == 29
    inv = request(source="inventory")
    (folder/"calendar.json").write_text("[")
    bad = json.loads((folder/"lending.json").read_bytes())
    bad["items"][0]["returns"] = [dict(date=day(0), amount=9)]
    (folder/"lending.json").write_text(json.dumps(bad))
    broken = snapshot()
    partial = rpc({})
    assert set(partial["unavailable"]) == {"calendar", "lending"}
    assert partial["total"] == 29 and inv == request(source="inventory")
    assert broken == snapshot()
    print("四語搜尋、唯讀授權、四來源彙整、重疊、期限、分頁、版本過期、損毀隔離與 MCP 延後載入通過")
