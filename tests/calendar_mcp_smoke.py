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


def mcp(name, allow=None, **fields):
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
    assert not reply["result"]["isError"], reply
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
