"""在獨立帳號資料目錄驗證 iCalendar 預覽、時間換算及條件寫入。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def run(*args, data, ok=True):
    proc = subprocess.run([binary, *args], env=env, input=data, text=True, capture_output=True, timeout=20)
    assert (proc.returncode == 0) == ok, (args, proc.stderr[:200], proc.stdout[:200])
    return proc.stdout


def mcp(tool, request, allow=None, fails=False):
    calls = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=tool, arguments=dict(request=json.dumps(request, ensure_ascii=False)))),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **item), ensure_ascii=False) + "\n" for item in calls)
    reply = json.loads(run("--mcp", "--allow", allow or tool, data=data).splitlines()[-1])
    if fails:
        assert "error" in reply or reply["result"]["isError"]
        return
    assert not reply["result"]["isError"], str(reply)[:300]
    return reply["result"]["structuredContent"]


def cli(mode, options, ok=True):
    out = run("--calendar-import", mode, path, data=json.dumps(options), ok=ok)
    if ok:
        return json.loads(out)


def file_text(*rows):
    return "\r\n".join(["BEGIN:VCALENDAR", "VERSION:2.0",
                        *["BEGIN:VEVENT\r\n" + r.replace("\n", "\r\n") + "\r\nEND:VEVENT" for r in rows],
                        "END:VCALENDAR", ""])


preview, apply = "calendar_import_preview", "calendar_import"
with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    path = Path(root) / "來源.ICS"
    source = file_text(
        "UID:a@example.org\nSUMMARY:會議\\,題目\\;修訂\\\\\n 版\nDTSTART:20280229T170000Z\nDTEND:20280229T180000Z\nBEGIN:VALARM\nSUMMARY:提醒\nEND:VALARM",
        'SUMMARY:重疊\nDTSTART;TZID="Asia/Tokyo":20280301T023000\nDTEND;TZID=Asia/Tokyo:20280301T030000',
        "SUMMARY:全天\nDTSTART;VALUE=DATE:20280229\nDTEND;VALUE=DATE:20280301",
        "SUMMARY:全天\nDTSTART;VALUE=DATE:20280229",
        "SUMMARY:跨日\nDTSTART:20280229T230000\nDTEND:20280301T010000",
        "SUMMARY:週會\nDTSTART:20280229T180000\nRRULE:FREQ=WEEKLY",
        "SUMMARY:已取消\nSTATUS:CANCELLED\nDTSTART:20280229T180000",
        "SUMMARY:夏令\nDTSTART;TZID=America/New_York:20280312T023000",
        "SUMMARY:秋季\nDTSTART;TZID=America/New_York:20281105T013000",
        "SUMMARY:秒\nDTSTART:20280229T110001",
        "SUMMARY:假日期\nDTSTART:20270229T120000",
        "UID:a@example.org\nSUMMARY:不同名稱\nDTSTART:20280229T080000",
        "SUMMARY:浮動\nDTSTART:20280229T094500",
        "SUMMARY:時區\nDTSTART;TZID=Unknown/Here:20280229T100000",
        "SUMMARY:多日\nDTSTART;VALUE=DATE:20280229\nDTEND;VALUE=DATE:20280302",
        "SUMMARY:太長\nDTSTART:20280229T160000\nDURATION:P1W",
        "SUMMARY:不明欄位\nDTSTART:20280229T160000\nDTSTART:20280229T170000",
    )
    path.write_bytes(source.encode())
    assert cli("read", {}) == {"icalendar": source}
    opts = dict(calendar_zone="Asia/Taipei", category=2)
    inline = dict(opts, icalendar=source)
    before = mcp("calendar_query", {})
    p = cli("preview", opts)
    assert p == mcp(preview, inline)
    assert p["revision"] == before["revision"] and p["ready"] == 4
    rows = p["rows"]
    assert rows[0]["title"] == "會議,題目;修訂\\版" and rows[0]["date"] == "2028-03-01"
    assert (rows[0]["time"], rows[0]["end"], rows[1]["time"]) == ("01:00", "02:00", "01:30")
    assert rows[0]["overlap"] and rows[1]["overlap"]
    assert rows[2]["date"] == "2028-02-29" and not rows[2]["time"] and rows[12]["time"] == "09:45"
    assert [r.get("reason",r["status"]) for r in rows[3:]] == [
        "duplicate", "multi_day", "recurrence", "cancelled", "dst", "dst", "seconds",
        "invalid", "duplicate", "ready", "invalid_zone", "multi_day", "duration", "invalid"]
    assert cli("preview", {})["rows"][0]["reason"] == "zone_required"
    assert cli("preview", {"calendar_zone":"bad"})["error"] == "invalid_zone"
    choice = dict(revision=p["revision"], preview=p["preview"], indices=[1, 3])
    mcp(apply, dict(inline, **choice), allow=preview, fails=True)
    mcp(preview, dict(inline, op=apply, **choice), fails=True)
    mcp(preview, dict(inline, **choice), fails=True)
    mcp(apply, inline, fails=True)
    for invalid in [[], [1, 1], [1, 4], [1, 6], [1, 99], [0]]:
        cli("apply", dict(opts, **dict(choice, indices=invalid)), ok=False)
    assert cli("apply", dict(opts, **choice) | {"category":1})["error"] == "source_changed"
    path.write_bytes(source.replace("全天","假日").encode())
    assert cli("apply", dict(opts, **choice))["error"] == "source_changed"
    path.write_bytes(source.encode())
    assert mcp("calendar_query", {}) == before
    result = mcp(apply, dict(inline, **choice))
    assert result["created"] == 2 and all(r["category"] == 2 for r in result["events"])
    assert cli("apply", dict(opts, **choice))["error"] == "calendar_changed"
    again = cli("preview", opts)
    assert again["ready"] == 2 and again["rows"][1]["overlap"]
    assert again["rows"][0]["status"] == again["rows"][2]["status"] == "duplicate"
    ids = [e["id"] for e in result["events"]]
    export = run("--calendar-ics", data=json.dumps(dict(revision=result["revision"],icalendar=dict(ids=ids,**{"calendar_zone":"Asia/Taipei"}))))
    assert mcp(preview, dict(inline, icalendar=export))["ready"] == 0
    assert cli("apply", dict(opts, revision=again["revision"], preview=again["preview"], indices=[13]))["created"] == 1
    assert mcp("calendar_query", {})["total"] == 3
    for invalid in [source[:-20], source+source, file_text(*["SUMMARY:x\nDTSTART:20280229T000000"]*129), "x"*65537]:
        path.write_bytes(invalid.encode())
        cli("preview", opts, ok=False)
    path.unlink()
    path.symlink_to("missing")
    cli("read", {}, ok=False)
    path.unlink()
    os.mkfifo(path)
    cli("read", {}, ok=False)
    bulk = file_text(*[f"SUMMARY:序號{i}\nDTSTART;VALUE=DATE:20280229" for i in range(128)])
    assert len(bulk)>4096 and mcp(preview, {"icalendar":bulk})["ready"] == 128
    assert mcp("calendar_query", {})["total"] == 3
    print("匯入預覽、時區與閏日、重複及重疊、兩階段寫入、版本衝突、MCP 權限、128 筆及匯出回讀通過")
