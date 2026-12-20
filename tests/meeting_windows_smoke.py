"""跨時區班表的 CLI、MCP、預檢、轉交投票及獨立逐分鐘驗證。"""
import json
import random
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

binary = sys.argv[1]
tool = "meeting_windows"


def dump(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    p = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=30)
    assert bool(p.returncode) == fail, (args, p.stderr[:300])
    return p.stdout


def calculate(q):
    return json.loads(run("--meeting-windows", "-", data=dump(q)))


job = dict(at="2026-03-09T00:00:00Z", days=7, minutes=45, limit=2, people=[
    dict(name="小安", zone="台北", hours="09:00-12:00,13:00-19:00"),
    dict(name="Sam", zone="Europe/London", hours="08:30-17:30"),
    dict(name="葵", zone="東京", hours="10:00-20:00"),
])
answer = calculate(job)
assert answer["total"] == 5 and answer["next_offset"] == 2
assert answer["items"][0]["latest_start"] == "2026-03-09T10:15:00Z"
assert [x["start"] for x in answer["items"][0]["local"]] == [
    "2026-03-09T16:30+08:00", "2026-03-09T08:30+00:00", "2026-03-09T17:30+09:00"]
pages = [answer, calculate(dict(job, offset=2)), calculate(dict(job, offset=4))]
assert pages[-1]["next_offset"] is None
assert sum((p["items"] for p in pages), []) == calculate(dict(job, limit=12))["items"]
assert calculate(dict(job, minutes=151))["slots"] == []
full = dict(at="2026-02-01T00:00:00Z", days=14, minutes=60, limit=12, people=[
    dict(name="甲"*26+str(i), zone="Asia/Kathmandu", weekdays="1234567",
         hours="21:00-23:00,08:00-09:00,13:00-15:00,16:00-17:00") for i in range(12)])
peak = calculate(full)
assert peak["total"] == 56 and peak["next_offset"] == 12 and len(peak["items"]) == 12
assert all(len(slot["local"]) == 12 for slot in peak["items"])
run("--meeting-windows", "-", data=dump(dict(full, people=full["people"]+[dict(name="乙", zone="UTC")])), fail=True)
for change in [dict(days=0), dict(minutes=1441), dict(limit=13), dict(offset=9), dict(people=[]),
               dict(people=job["people"]*2), dict(people=[dict(name="甲", zone="No/Where")]),
               dict(people=[dict(name="甲", zone="UTC", hours="09:00-29:00")]), dict(extra=True)]:
    run("--meeting-windows", "-", data=dump(dict(job, **change)), fail=True)
run("--meeting-windows", "-", data=dump(job).replace('"days":7','"days":7,"days":8'), fail=True)
for query in ["跨時區排程", "Time Zone Planner", "時差スケジュール", "시간대별 일정", "app:office.meeting-windows"]:
    entry = json.loads(run("--find-tools", query, "--json", "--limit", "1"))
    assert entry["matches"][0]["tool"]["name"] == tool, query
params = dict(name=tool, arguments=dict(request=dump(job)))
assert json.loads(run("--local-tool", tool, dump(params["arguments"]))) == answer
for mode in [["--allow",tool], ["--allow",tool,"--defer-tools"], ["--desktop-agent"]]:
    call = dict(name="agenticos.call", arguments=params) if "--defer-tools" in mode else params
    wire = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(method="tools/call", id=2, params=call)]
    raw = "".join(dump(dict(jsonrpc="2.0", **m))+"\n" for m in wire)
    assert json.loads(run("--mcp", *mode, data=raw).splitlines()[-1])["result"]["structuredContent"] == answer
poll = dict(name="meeting_poll", arguments={"request":{
    "json":{"slots":None, "people":[dict(name="甲", votes="YN", required=True),dict(name="乙", votes="YY")]},
    "bindings":{"/slots":{"from":0, "pointer":"/slots"}}}})
flow = dump(dict(calls=[params,poll]))
plan = json.loads(run("--local-tool", "--plan-flow", data=flow))
assert plan["completed"] == 0 and plan["plan"][1]["depends_on"] == [0]
report = json.loads(run("--local-tool", "--calculate-flow", data=flow))
assert report["result"]["recommended"] == [0] and report["result"]["items"][0]["slot"] == answer["slots"][0]
print("分頁、無交集、四語探索、MCP 與排程轉交投票通過")

# 逐分鐘用系統時區資料檢查，避免重用 Rust 的交集演算法。
def reference(start, specs, length):
    elapsed = 0
    found = []
    for minute in range(2*1440+1):
        now = start + timedelta(minutes=minute)
        available = minute < 2*1440
        for zone, weekdays, windows in specs:
            t = now.astimezone(zone)
            m = t.hour * 60 + t.minute
            today = str(t.isoweekday()) in weekdays
            yesterday = str((t.isoweekday()-2)%7+1) in weekdays
            if not any((today and a <= m < b) if a < b else
                       (today and m >= a or yesterday and m < b) for a,b in windows):
                available = False
                break
        if available:
            elapsed += 1
        else:
            if elapsed >= length:
                found.append(((now-timedelta(minutes=elapsed)).isoformat().replace("+00:00","Z"), elapsed))
            elapsed = 0
    return found


def hhmm(minute):
    return "%02d:%02d" % divmod(minute, 60)


rng = random.Random(20260309)
for i in range(60):
    first = ["2026-03-07","2026-10-31","2026-04-04","2026-03-28","2026-05-21"][i%5]
    start = datetime.fromisoformat(first).replace(tzinfo=timezone.utc) + timedelta(minutes=rng.randrange(720))
    people, specs = [], []
    length = rng.choice([1, 30, 45, 120])
    for n in range(rng.randint(1,3)):
        zone = rng.choice(["America/New_York", "Australia/Lord_Howe", "Asia/Kathmandu", "Europe/London"])
        weekdays = rng.choice(["1234567","12345","567","67"])
        windows = [rng.sample(range(0,1440,15),2) for _ in range(rng.randint(1,3))]
        specs.append((ZoneInfo(zone),weekdays,windows))
        people.append(dict(zone=zone, weekdays=weekdays, name=str(n),
                           hours=",".join(hhmm(a)+"-"+hhmm(b) for a,b in windows)))
    result = calculate(dict(at=start.isoformat(),minutes=length,days=2,people=people,limit=12))
    expected = reference(start,specs,length)
    assert result["total"] == len(expected)
    assert [(s["start"],s["available_minutes"]) for s in result["items"]] == expected[:12], (people, result)
print("60 組班表與系統時區獨立逐分鐘判斷一致")
