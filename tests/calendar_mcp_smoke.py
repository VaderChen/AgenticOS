"""以隔離日曆驗證桌面、CLI 與 MCP 共用行程及條件寫入。"""
import json
import os
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def run(*args, data="", ok=True):
    result = subprocess.run([binary, *args], env=env, input=data, capture_output=True,
                            text=True, timeout=20)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    return result.stdout


def ui(op, **fields):
    return json.loads(run("--calendar-ui", data=json.dumps(dict(op=op, **fields))))


def local(name="calendar_query", ok=True, **fields):
    result = run("--local-tool", name, json.dumps(dict(request=json.dumps(fields))), ok=ok)
    return json.loads(result) if ok else None


def mcp(name, allow=None, expect_error=False, **fields):
    calls = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=dict(request=json.dumps(fields)))),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in calls)
    reply = json.loads(run("--mcp", "--allow", allow or name, data=data).splitlines()[-1])
    if allow:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    assert reply["result"]["isError"] is expect_error, reply
    return reply["result"]["structuredContent"]


with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    initial = local()
    assert initial["total"] == 0
    event = dict(title="Review 會議", date="2028-02-29", time="", category=2)
    create = dict(event=event, revision=initial["revision"])
    mcp("calendar_create", allow="calendar_query", **create)
    local(op="calendar_create", ok=False, **create)
    first = mcp("calendar_create", **create)
    assert local("calendar_create", **create)["error"] == "calendar_changed"
    original = first["event"]
    assert ui("list")["events"] == [original]
    for i in range(13):
        ui("save", event=dict(event, id="", time="12:00", date="2028-03-01" if i else event["date"]))
    page = mcp("calendar_query", **{"from": "2028-02-29", "to": "2028-03-01",
                                   "category": 2, "text": "review"})
    assert page["total"] == 14 and page["next_offset"] == 12 and page["events"][0] == original
    token = dict(offset=12, revision=page["revision"])
    last = local(**token)
    assert last["next_offset"] is None and len(last["events"]) == 2
    assert len({e["id"] for e in page["events"]+last["events"]}) == 14
    local(offset=12, ok=False)
    local("calendar_update", id=original["id"], revision=page["revision"],
          event=dict(event, date="2027-02-29"), ok=False)
    update = mcp("calendar_update", id=original["id"], revision=page["revision"],
                 event=dict(event, title="改期", date="2028-03-02"))
    assert local(**token)["error"] == "calendar_changed"
    assert ui("save", event=original, previous=original)["error"] == "calendar_changed"
    assert ui("delete", id=original["id"], previous=original)["error"] == "calendar_changed"
    assert local(text="改期")["events"] == [update["event"]]
    assert mcp("calendar_delete", id=original["id"], revision=update["revision"])["deleted"]
    assert len(ui("list")["events"]) == 13
    assert mcp("calendar_query", same_start=True)["total"] == 12
    ui("save", event=dict(event, id="", title="全天", date="2028-03-01"))
    ui("save", event=dict(event, id="", title="全天二", date="2028-03-01"))
    result = ui("save", event=dict(event, id="", title="跨分類", category=1, date="2028-03-01", time="12:00"))
    matched = mcp("calendar_query", same_start=True)
    assert matched["total"] == 13 and matched["next_offset"] == 12
    tail = local(same_start=True, revision=matched["revision"], offset=12)
    assert set(result["same_start_ids"]) == {e["id"] for e in matched["events"] + tail["events"]}
    assert local(same_start=True, category=1, text="跨分類")["total"] == 1
    assert local(same_start=False)["total"] == 16
    local(same_start="true", ok=False)
    print("日曆共用、授權、閏日、分頁及衝突檢查通過")

    slot = dict(event, date="2028-03-04", time="09:00", title="設計")
    token = local()["revision"]
    for invalid in ["08:59", "09:00", "24:00", "10:61", "9:30"]:
        local("calendar_create", revision=token, event=dict(slot, end=invalid), ok=False)
    local("calendar_create", revision=token, event=dict(event, end="15:00"), ok=False)
    created = mcp("calendar_create", revision=token, event=dict(slot, end="11:00"))
    ident = created["event"]["id"]
    old = mcp("calendar_update", revision=created["revision"], id=ident, event=dict(slot, title="修訂"))
    assert old["event"]["end"] == "11:00"
    ui("save", event=dict(slot, id=ident))
    assert local(text="設計")["events"][0]["end"] == "11:00"
    ui("save", event=dict(slot, id="", time="11:00", end="12:00", title="接續"))
    ui("save", event=dict(slot, id="", time="10:30", category=1, title="提醒"))
    result = mcp("calendar_query", overlaps=True, **{"from":slot["date"]})
    assert [e["title"] for e in result["events"]] == ["設計", "提醒"]
    assert local(overlaps=True, text="提醒", category=1)["total"] == 1
    assert local(same_start=True, text="提醒")["total"] == 0
    assert set(ui("list")["overlap_ids"]) == {e["id"] for e in result["events"] + matched["events"] + tail["events"]}
    cleared = mcp("calendar_update", revision=result["revision"], id=ident, event=dict(slot, end=""))
    assert "end" not in cleared["event"]
    assert local(overlaps=True, **{"from":slot["date"]})["total"] == 0
    print("同日區間、舊版編輯、跨分類單點、相鄰端點、清除結束時間通過")

with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    day = "2028-02-29"
    def add(title, date=day, time="", end=""):
        return ui("save", event=dict(id="", title=title, date=date, time=time, end=end, category=2))["events"][-1]["id"]

    later = add("Demo", "2028-03-01", "14:00")
    morning = add("研討 & #1", day, "09:00", "10:45")
    holiday = add("全天活動")
    add("未勾選")
    rev = local()["revision"]
    selected = dict(ids=[later, morning, holiday], locale="zh-TW")
    args = dict(revision=rev, summary=selected)
    result = mcp("calendar_query", **args)
    assert result == json.loads(run("--calendar", data=json.dumps(dict(op="calendar_query", **args))))
    assert result["revision"] == rev == ui("list")["revision"]
    assert result["draft"] == json.loads(run("--local-tool", "mail_draft_parse", json.dumps(dict(uri=result["uri"]))))
    assert result["draft"]["body"].splitlines() == [
        "時間以我的當地時間為準。", "", day, "全天 · 全天活動", "09:00–10:45 · 研討 & #1", "", "2028-03-01", "14:00 · Demo"]
    local(summary=selected, ok=False)
    local(**args, offset=1, ok=False)
    local(**args, category=1, ok=False)
    for ids in ([], [later, later], ["missing"], [str(i) for i in range(13)]):
        local(revision=rev, summary=dict(selected, ids=ids), ok=False)
    long_ids = [add(str(i).zfill(2)+"長"*118) for i in range(12)]
    assert local(**args)["error"] == "calendar_changed"
    long_result = local(revision=local()["revision"], summary=dict(selected, ids=long_ids))
    assert long_result["uri"] is None and long_result["draft"]["body"].count("長") == 118*12
    print("跨頁行程摘要、草稿往返、過期及越界防護、長標題通過")

with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    for time, end in [("09:15", "10:45"), ("", ""), ("14:00", "")]:
        event = dict(title="跨月例會", date="2028-02-29", time=time, end=end, category=2, id="")
        source = ui("save", event=event)
        original = source["events"][-1]
        copy = dict(id=original["id"], date="2028-03-07")
        args = dict(revision=source["revision"], copy_from=copy)
        for invalid in [dict(args, event=event), dict(args, id=original["id"]),
                        dict(args, copy_from=dict(copy, date="2028-02-30")),
                        dict(args, copy_from=dict(copy, id="missing"))]:
            local("calendar_create", ok=False, **invalid)
        for op in ["calendar_update", "calendar_delete"]:
            local(op, ok=False, id=original["id"], **args)
        assert ui("list") == source
        result = mcp("calendar_create", **args)
        new_id = result["event"]["id"]
        assert new_id and new_id != original["id"]
        assert result["event"] == dict(original, id=new_id, date=copy["date"])
        assert ui("list")["events"] == source["events"] + [result["event"]]
        stale = json.loads(run("--calendar", data=json.dumps(dict(op="calendar_create", **args))))
        assert stale["error"] == "calendar_changed"
        assert ui("list")["revision"] == result["revision"]
    print("跨月複製、全天與定時行程、無效來源及版本衝突通過")

with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    title = "專案,會議;\\ " + "日程🌏"*30
    holiday = add("全天")
    timed = add(title, day, "09:30", "11:00")
    point = add("出發", day, "12:00")
    add("未勾選")
    rev = local()["revision"]
    args = dict(revision=rev, icalendar=dict(ids=[point, timed, holiday]))
    selected = mcp("calendar_query", **args)
    data = selected["icalendar"]
    assert selected["count"] == 3 and data.endswith("END:VCALENDAR\r\n")
    assert "未勾選" not in data and data.count("BEGIN:VEVENT")==3
    assert all(len(s.encode())<=75 for s in data.split("\r\n"))
    plain = data.replace("\r\n ", "")
    assert "SUMMARY:專案\\,會議\\;\\\\ " + "日程🌏"*30 in plain
    assert "DTSTART;VALUE=DATE:20280229\r\n" in plain
    assert "DTSTART:20280229T093000\r\nDTEND:20280229T110000" in plain
    assert "DTSTART:20280229T120000" in plain and plain.count("DTEND:")==1
    assert plain.index(holiday)<plain.index(timed)<plain.index(point)
    taipei = dict(args, icalendar=dict(args["icalendar"], calendar_zone="台北"))
    fixed = mcp("calendar_query", **taipei)["icalendar"]
    assert "DTSTART;VALUE=DATE:20280229\r\n" in fixed
    assert "DTSTART:20280229T013000Z\r\nDTEND:20280229T030000Z" in fixed
    assert "DTSTART:20280229T040000Z" in fixed and fixed.count("DTEND:")==1
    assert local(revision=rev, icalendar=dict(ids=[timed],calendar_zone="Invalid/Zone"))["error"]=="invalid_zone"
    local(revision=rev, icalendar=dict(ids=[timed],fold="later"), ok=False)
    for fields in [dict(icalendar=args["icalendar"]), dict(args, category=0), dict(args,offset=1),
                   dict(args,icalendar=dict(ids=[point,point])),dict(args,icalendar=dict(ids=[])),
                   dict(args,summary=dict(ids=[holiday],locale="en"))]:
        local(ok=False,**fields)
    path=os.path.join(root,"行程.ics")
    raw=json.dumps(args).encode()
    output=subprocess.check_output([binary,"--calendar-ics"],env=env,input=raw)
    assert b"\r\n" in output and b"\n" not in output.replace(b"\r\n",b"")
    assert json.loads(run("--calendar-ics",path,data=raw.decode()))["saved"]
    with open(path,"rb") as f:
        original=f.read()
    assert original.startswith(b"BEGIN:VCALENDAR\r\n") and timed.encode() in original
    assert json.loads(run("--calendar-ics",path,data=raw.decode()))["error"]=="exists"
    with open(path,"rb") as f:
        assert f.read()==original
    add("更新")
    assert json.loads(run("--calendar-ics",path+".ics",data=raw.decode()))["error"]=="calendar_changed"
    assert not os.path.exists(path+".ics")
    assert not run("--calendar-ics",data=raw.decode(),ok=False)
    print("日曆匯出、折行、特殊符號、過期版本、同名檔保護與 MCP 通過")

with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    leap = add("跨日","2028-03-01","00:30","01:00")
    spring = add("換日光時間","2026-03-08","01:30","03:30")
    gap = add("不存在的結束時間","2026-03-08","01:30","02:15")
    autumn = add("重複時段","2026-11-01","01:30","02:00")
    rev = local()["revision"]
    def export(ids, zone="America/New_York", **opts):
        return dict(revision=rev, icalendar=dict(ids=ids, calendar_zone=zone, **opts))
    raw = json.dumps(export([leap],"Asia/Kathmandu"))
    assert "DTSTART:20280229T184500Z" in run("--calendar-ics",data=raw)
    assert "DTSTART:20260308T063000Z\r\nDTEND:20260308T073000Z" in local(**export([spring]))["icalendar"]
    path = os.path.join(root,"timed.ics")
    raw = json.dumps(export([spring,gap]))
    result = json.loads(run("--calendar-ics",path,data=raw))
    assert result["error"]=="nonexistent_time" and result["field"]=="DTEND" and result["id"]==gap
    assert not os.path.exists(path) and not run("--calendar-ics",data=raw,ok=False)
    assert mcp("calendar_query",expect_error=True,**export([autumn]))["error"]=="ambiguous_time"
    for fold,expected in [("earlier","053000"),("later","063000")]:
        data = local(**export([autumn],fold=fold))["icalendar"]
        assert f"DTSTART:20261101T{expected}Z\r\nDTEND:20261101T070000Z" in data
    assert local()["revision"]==rev
    print("跨日、閏日、夏令時間、歧義選擇與整批匯出保護通過")

# 同一批行程只更新一次版本，任何一筆無效都不能留下部分資料。
with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    event = dict(title="月底會議", date="2028-01-31", time="09:00", end="10:00", category=2)
    rev = ui("list")["revision"]
    args = dict(event=event, revision=rev, repeat=dict(frequency="monthly", count=4))
    for invalid in [dict(count=1),dict(count=53),dict(count=2.5),dict(frequency="invalid"),dict(extra=True)]:
        local("calendar_create", ok=False, **dict(args, repeat=dict(args["repeat"], **invalid)))
    local("calendar_create", ok=False, **dict(args, event=dict(event,date="9999-12-31")))
    assert ui("list")["events"]==[]
    result = mcp("calendar_create", **args)
    assert [e["date"] for e in result["created"]] == ["2028-01-31","2028-02-29","2028-03-31","2028-04-30"]
    assert len({e["id"] for e in result["created"]}) == 4
    assert ui("list")["events"] == [dict(event, **e) for e in result["created"]]
    assert result["event"] == ui("list")["events"][0]
    assert mcp("calendar_create", expect_error=True, **args)["error"] == "calendar_changed"
    rev = result["revision"]
    source = result["event"]["id"]
    for op in ["calendar_update","calendar_delete"]:
        local(op, ok=False, revision=rev, id=source, repeat=args["repeat"], **({"event":event} if op=="calendar_update" else {}))
    assert ui("list")["revision"]==rev
    copied = local("calendar_create", revision=rev, copy_from=dict(id=source,date="2028-12-29"),
                   repeat=dict(frequency="biweekly", count=2))
    assert copied["created"][1]["date"]=="2029-01-12"
    daily = ui("save", revision=copied["revision"], event=dict(event,id="",date="2028-02-28",time="",end=""),
               repeat=dict(frequency="daily", count=3))
    assert [e["date"] for e in daily["events"][-3:]]==["2028-02-28","2028-02-29","2028-03-01"]
    weekly = json.loads(run("--calendar",data=json.dumps(dict(args,op="calendar_create",revision=daily["revision"],
                                                            repeat=dict(frequency="weekly", count=52)))))
    assert len(weekly["created"])==52 and weekly["created"][1]["date"]=="2028-02-07"
    path = os.path.join(root,"agenticos","calendar.json")
    with open(path,"w") as f:
        json.dump([dict(event,id=str(i)) for i in range(2047)],f)
    before=ui("list")
    local("calendar_create",ok=False,**dict(args,revision=before["revision"]))
    assert ui("list")["events"]==before["events"]
print("重複行程的日期、版本、容量及整批寫入檢查通過")

with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    for term in ["找時間改期","find a new time","変更先の空き時間を探す","일정 변경 시간 찾기"]:
        matches = json.loads(run("--find-tools", term, "--limit", "1", "--json"))["matches"]
        assert matches[0]["tool"]["name"] == "calendar_availability", term
    meeting = dict(title="月會", date="2028-02-29", time="09:00", end="10:15", category=2)
    created = mcp("calendar_create", event=meeting, revision=local()["revision"])
    ident = created["event"]["id"]
    options = {"from":meeting["date"], "start":"09:30", "end":"11:00", "minutes":75}
    assert mcp("calendar_availability", **options)["slots"] == []
    result = mcp("calendar_availability", reschedule_id=ident, revision=created["revision"], **options)
    slot = result["slots"][0]
    moved = dict(meeting, time=slot["time"], end=slot["suggested_end"])
    update = dict(id=ident, event=moved, revision=result["revision"])
    mcp("calendar_update", allow="calendar_availability", **update)
    assert local()["events"] == [created["event"]]
    changed = mcp("calendar_update", **update)
    assert ui("list")["events"] == [dict(meeting, id=ident, time="09:30", end="10:45")]
    assert changed["revision"] != created["revision"]
    print("四語系改期查詢、MCP 唯讀權限、原行程識別碼與桌面同步通過")
