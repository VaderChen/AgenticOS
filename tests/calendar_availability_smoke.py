"""交叉核對日曆 CLI、MCP 空檔與桌面預填後的條件寫入。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary=sys.argv[1]
day="2028-02-29"
op="calendar_availability"


def run(*args, data=None, valid=True):
    p=subprocess.run([binary,*args], input=data, env=env, capture_output=True, text=True, timeout=12)
    assert (p.returncode==0)==valid,(args,p.stderr)
    if valid:
        return json.loads(p.stdout.strip().splitlines()[-1])
    assert not p.stdout


def ui(action,valid=True,**kwargs):
    return run("--calendar-ui",data=json.dumps(dict(op=action,**kwargs)),valid=valid)


def add(time,end="",date=day,category=1):
    return ui("save",event=dict(id="",date=date,time=time,end=end,title="私有行程",category=category))


def query(**fields):
    payload={"from":day,**fields}
    cli=run("--calendar",data=json.dumps(dict(op=op,**payload)))
    args=dict(request=json.dumps(payload))
    assert run("--local-tool",op,json.dumps(args))==cli
    calls=[dict(id=1,method="initialize",params={"protocolVersion":"2025-11-25"}),
           dict(method="notifications/initialized"),
           dict(id=2,method="tools/call",params=dict(name=op,arguments=args))]
    result=run("--mcp","--allow",op,data="".join(json.dumps(dict(jsonrpc="2.0",**c))+"\n" for c in calls))["result"]
    assert result["isError"]==("error" in cli) and result["structuredContent"]==cli,result
    assert "私有行程" not in str(cli)
    return cli


with tempfile.TemporaryDirectory() as root:
    env=dict(os.environ,HOME=root,XDG_DATA_HOME=root)
    assert query()["slots"]==[dict(date=day,time="09:00",end="18:00",suggested_end="09:30",minutes=540)]
    def remote(zone, start="09:00", end="17:00", weekends=False):
        return dict(zone=zone, start=start, end=end, weekends=weekends)
    def meeting(source,*hours):
        return dict(calendar_zone=source, participants=list(hours))
    def windows(data):
        return [(slot["time"],slot["end"]) for slot in data["slots"]]
    filters=dict(to="2028-03-02",common_only=True,start="09:00",end="12:00",
        exceptions=[dict(date=day),dict(date="2028-03-01",start="10:00",end="10:45"),
                    dict(date="2028-03-01",start="10:30",end="11:00")])
    result=query(**filters)
    assert result["common_dates"]==["2028-03-01","2028-03-02"]
    assert windows(result)==[("09:00","10:00"),("11:00","12:00")]
    assert not query(common_only=True,exceptions=[dict(date=day)])["slots"]
    for bad in [[dict(date="2028-03-01")],[dict(date=day,start="10:00")],
                [dict(date=day,other=True)],[dict(date=day)]*32]:
        ui(op,False,**{"from":day,"exceptions":bad})
    ny=remote("America/New_York")
    shared=meeting("UTC",ny,remote("Europe/London"))
    feb=query(meeting=shared)
    assert feb["calendar_zone"] in ("UTC","Etc/UTC") and windows(feb)==[("14:00","17:00")]
    march=query(**{"from":"2028-03-13"},meeting=shared)
    assert windows(march)==[("13:00","17:00")]
    both=query(**{"from":"2028-03-10"},to="2028-03-13",weekdays_only=True,common_only=True,meeting=shared)
    assert windows(both)==[("14:00","17:00")]
    draft=query(meeting=shared,revision=feb["revision"],proposal=dict(locale="zh-TW",
        times=[dict(date=day,time="14:00",end="14:30")]))
    assert "["+feb["calendar_zone"]+"]" in draft["draft"]["body"]
    # 台北星期一上午對應紐約星期日晚上。
    monday={"from":"2028-03-06","start":"09:00","end":"10:00"}
    for weekends in (False,True):
        hours=meeting("台北",remote("紐約","19:00","23:00",weekends))
        assert bool(query(**monday,meeting=hours)["slots"])==weekends
    assert windows(query(meeting=meeting("UTC",remote("Asia/Kathmandu","15:00","18:00"))))==[("09:15","12:15")]
    for day_of_change,start,end in [("2028-03-12","02:00","03:00"),("2028-11-05","01:00","02:00")]:
        assert not query(**{"from":day_of_change},start=start,end=end,
            meeting=meeting("America/New_York",remote("UTC","00:00","23:59",True)))["slots"]
    for invalid in [meeting("UTC"),meeting("UTC",remote("Invalid/Zone")),
                    meeting("UTC",remote("UTC","20:00","10:00")),meeting("UTC",*[ny]*13)]:
        ui(op,valid=False,**{"from":day},meeting=invalid)
    from urllib.parse import parse_qs, urlsplit
    revision=query()["revision"]
    # 分段在所有排除時段合併後執行，逐段對齊並保留完整的所需時間。
    options=dict(fixed_slots=True,start="09:05",end="13:15",minutes=45,align_minutes=30,
                 breaks=[dict(start="11:20",end="11:40")])
    # 每個起點可獨立安排，重疊只發生在候選之間，不得跨越已排除的時段。
    rolling=dict(options,all_starts=True)
    expected=[("09:30","10:15"),("10:00","10:45"),("10:30","11:15"),("12:00","12:45"),("12:30","13:15")]
    assert windows(query(**rolling))==expected
    assert windows(query(**rolling,to="2028-03-01",common_only=True))==expected
    assert windows(query(meeting=shared,minutes=90,fixed_slots=True,all_starts=True,align_minutes=30))==[
        ("14:00","15:30"),("14:30","16:00"),("15:00","16:30"),("15:30","17:00")]
    invited=[dict(date=day,time=a,end=b) for a,b in expected[:2]]
    text=query(**rolling,revision=revision,proposal=dict(locale="zh-TW",times=invited))["draft"]["body"]
    assert "09:30–10:15" in text and "10:00–10:45" in text
    ui(op,False,**{"from":day,"all_starts":True})
    ui(op,False,**{"from":day,**options,"all_starts":"true"})
    ui(op,False,**{"from":day,**options,"revision":revision,"proposal":dict(locale="en",times=invited)})
    dense=dict(fixed_slots=True,all_starts=True,minutes=30,start="09:00",end="10:00")
    assert query(**dense)["total"]==31
    assert windows(query(**dense,revision=revision,offset=12))[0]==("09:12","09:42")
    assert windows(query(**dense,revision=revision,offset=24))[-1]==("09:30","10:00")
    divided=query(**options)
    assert windows(divided)==[("09:30","10:15"),("10:30","11:15"),("12:00","12:45")]
    assert all(s["minutes"]==45 and s["end"]==s["suggested_end"] for s in divided["slots"])
    shared_slots=query(**options,to="2028-03-01",common_only=True)
    assert shared_slots["common_dates"]==[day,"2028-03-01"] and windows(shared_slots)==windows(divided)
    assert windows(query(meeting=shared,fixed_slots=True,minutes=90))==[("14:00","15:30"),("15:30","17:00")]
    times=[dict(date="2028-03-01",time="10:30",end="11:15")]
    invite=query(**options,to="2028-03-01",common_only=True,revision=revision,proposal=dict(locale="en",times=times))
    assert "2028-03-01  10:30–11:15" in invite["draft"]["body"]
    for start,end in [("10:15","11:00"),("10:30","11:20"),("11:30","12:15")]:
        ui(op,False,**{"from":day,**options,"revision":revision,
                       "proposal":dict(locale="en",times=[dict(date=day,time=start,end=end)])})
    ui(op,False,**{"from":day,"fixed_slots":"true"})
    big=dict(to="2028-03-30",start="00:00",end="23:59",minutes=1,fixed_slots=True)
    total=31*1439
    assert query(**big)["total"]==total
    tail=query(**big,revision=revision,offset=total-1)
    assert windows(tail)==[("23:58","23:59")] and tail["slots"][0]["date"]=="2028-03-30" and tail["next_offset"] is None
    page=query(fixed_slots=True,minutes=40,to="2028-03-01",offset=12,revision=revision)
    assert page["total"]==26 and windows(page)[:2]==[("17:00","17:40"),("09:00","09:40")]
    assert [s["date"] for s in page["slots"][:2]]==[day,"2028-03-01"]
    slot=dict(date=day,time="09:00",end="09:30")
    for locale in ("zh-TW","en","ja","ko"):
        out=query(revision=revision,proposal=dict(locale=locale,times=[slot]))
        body=out["draft"]["body"]
        assert day in body and "09:00–09:30" in body and "18:00" not in body
        assert not out["draft"]["to"] and out["revision"]==revision
        assert parse_qs(urlsplit(out["uri"]).query)["body"][0].replace("\r\n","\n")==body
    for bad in [[],[slot]*2,[dict(slot,end="18:00")],[dict(slot,date="2028-03-01")]]:
        ui(op,False,**{"from":day,"revision":revision,"proposal":dict(locale="en",times=bad)})
    ui(op,False,**{"from":day,"proposal":dict(locale="en",times=[slot])})
    # 閏日為週二，跨月、跨週後仍依日曆當地星期套用不同排除時段。
    weekly=[dict(start="12:00",end="13:00",weekdays=[2,4]),
            dict(start="12:30",end="14:00",weekdays=[4,7])]
    sample=query(to="2028-03-07",breaks=weekly,weekdays=[2,3,4,7])
    assert [(r["date"],r["time"],r["end"]) for r in sample["slots"]]==[
        (day,"09:00","12:00"),(day,"13:00","18:00"),
        ("2028-03-01","09:00","18:00"),
        ("2028-03-02","09:00","12:00"),("2028-03-02","14:00","18:00"),
        ("2028-03-05","09:00","12:30"),("2028-03-05","14:00","18:00"),
        ("2028-03-07","09:00","12:00"),("2028-03-07","13:00","18:00")]
    assert windows(query(to="2028-03-04",breaks=weekly,common_only=True,weekdays_only=True,
                         exceptions=[dict(date="2028-03-02")]))==[("09:00","12:00"),("13:00","18:00")]
    for bad in [[],[0],[8],[2,2],["2"]]:
        ui(op,False,**{"from":day,"breaks":[dict(start="01:00",end="02:00",weekdays=bad)]})
    pauses=[dict(start="12:00",end="13:00"),dict(start="08:30",end="09:10"),
            dict(start="12:45",end="13:15"),dict(start="17:00",end="20:00"),
            dict(start="06:00",end="07:00")]
    free=query(breaks=pauses,to="2028-03-01",align_minutes=30,buffer_minutes=15)
    assert [(s["date"],s["time"],s["end"]) for s in free["slots"]]==[
        (d,a,b) for d in [day,"2028-03-01"] for a,b in [("09:30","12:00"),("13:30","17:00")]]
    assert query(breaks=[dict(start="09:00",end="18:00")])["total"]==0
    assert query(breaks=pauses[:1]*8)["total"]==2
    for bad in [pauses[:1]*9,[dict(start="12:00")],[dict(start="12:30",end="12:30")],
                [dict(start="23:00",end="01:00")],[dict(start="x",end="12:00")]]:
        ui(op,False,**{"from":day,"breaks":bad})
    add("08:30","09:30")
    assert query(revision=revision,proposal=dict(locale="en",times=[slot]))["error"]=="calendar_changed"
    assert windows(query(fixed_slots=True,buffer_minutes=10,align_minutes=15,end="11:00"))==[
        ("09:45","10:15"),("10:15","10:45")]
    add("10:00","11:00")
    add("10:15","10:45",category=3)
    add("10:35","12:00",category=2)
    add("12:00","12:30")
    add("14:00")
    add("17:00","21:00")
    add("",date="2028-03-01")
    path=Path(root)/"agenticos/calendar.json"
    before=(path.read_bytes(),path.stat().st_mtime_ns)
    assert [(s["time"],s["end"]) for s in query(to="2028-03-01")["slots"]]==[
        ("09:30","10:00"),("12:30","14:00"),("14:30","17:00")]
    assert query(to="2028-03-01",common_only=True)["total"]==0
    assert query(weekdays=[7],common_only=True)["common_dates"]==[]
    assert "common_dates" not in query()
    ui(op,False,**{"from":day,"common_only":"true"})
    usable=query(to="2028-03-01",minutes=90,point_minutes=60,ignore_all_day=True)
    assert [(s["time"],s["suggested_end"]) for s in usable["slots"]]==[
        ("12:30","14:00"),("15:00","16:30"),("09:00","10:30")]
    combined=query(breaks=[dict(start="12:00",end="13:00"),dict(start="15:30",end="16:00")],
                   buffer_minutes=10,minutes=40,align_minutes=15)
    assert [(s["time"],s["end"]) for s in combined["slots"]]==[
        ("13:00","13:50"),("14:45","15:30"),("16:00","16:50")],combined
    separate=dict(buffer_before_minutes=15,buffer_after_minutes=5)
    expected=[("12:35","13:45"),("14:35","16:45")]
    assert windows(query(**separate))==expected
    assert windows(query(buffer_minutes=5,buffer_before_minutes=15))==expected
    assert windows(query(buffer_minutes=15,buffer_after_minutes=5))==expected
    assert windows(query(buffer_minutes=15,buffer_after_minutes=0))==[("12:30","13:45"),("14:30","16:45")]
    assert windows(query(buffer_minutes=5,buffer_before_minutes=0))==[("12:35","14:00"),("14:35","17:00")]
    assert windows(query(**separate,to="2028-03-02",common_only=True,ignore_all_day=True,
                         align_minutes=15,minutes=45,fixed_slots=True))==[
        ("12:45","13:30"),("14:45","15:30"),("15:30","16:15")]
    assert query(buffer_before_minutes=1440,buffer_after_minutes=1440)["total"]==0
    buffered=query(buffer_minutes=10,align_minutes=30,minutes=45)
    assert [(s["time"],s["end"],s["minutes"]) for s in buffered["slots"]]==[
        ("13:00","13:50",50),("15:00","16:50",110)],buffered
    assert query(buffer_minutes=10,align_minutes=30,minutes=51)["total"]==1
    weekdays=query(to="2028-03-06",weekdays_only=True)
    assert {s["date"] for s in weekdays["slots"]}=={day,"2028-03-02","2028-03-03","2028-03-06"}
    assert query(to="2028-03-06",weekdays=[5,4,3,2,1])==weekdays
    assert [s["date"] for s in query(to="2028-03-06",weekdays=[7,6])["slots"]]==["2028-03-04","2028-03-05"]
    assert query(weekdays=[1])["slots"]==[]
    custom=dict(to="2028-03-30",weekdays=[2,4,6],breaks=[dict(start="12:00",end="13:00")])
    first=query(**custom)
    assert first["next_offset"]==12
    second=query(**custom,offset=12,revision=first["revision"])
    assert first["slots"][-1]["date"]<=second["slots"][0]["date"]
    page=query(to="2028-03-30")
    assert page["next_offset"]==12 and page["total"]==32
    next_page=query(to="2028-03-30",offset=12,revision=page["revision"])
    assert next_page["slots"][0]["date"]=="2028-03-11",next_page
    for bad in [{"offset":1},{"from":"2027-02-29"},{"to":"2028-03-31"},{"to":"2028-02-28"},
                {"align_minutes":0},{"align_minutes":7},{"buffer_minutes":-1},{"buffer_minutes":1441},
                {"buffer_before_minutes":-1},{"buffer_after_minutes":1441},{"buffer_before_minutes":1441},
                {"buffer_after_minutes":-1},{"buffer_before_minutes":"10"},{"buffer_after_minutes":1.5},
                {"weekdays":[]},{"weekdays":[1,1]},{"weekdays":[8]},{"weekdays":[0]},
                {"weekdays":[2],"weekdays_only":True},{"weekdays":["1"]},{"weekdays_only":"true"},{"start":"24:00"},{"minutes":0},{"point_minutes":0},{"minutes":541},{"category":1}]:
        ui(op,False,**{"from":day,**bad})
    assert before==(path.read_bytes(),path.stat().st_mtime_ns)
    add("09:30","10:00")
    event=dict(id="",date=day,title="預約",category=0,time="09:30",end="10:00")
    assert ui("save",event=event,revision=page["revision"])["error"]=="calendar_changed"
    assert ui(op,**{"from":day,"to":"2028-03-30","offset":12,"revision":page["revision"]})["error"]=="calendar_changed"
    assert len(ui("list")["events"])==9
    assert op in str(run("--find-tools","app:office.calendar","--json"))
    add("23:50",date="2028-02-28")
    add("00:05","00:30",date="2028-03-01")
    assert query(start="00:00",end="01:00")["slots"][0]["time"]=="00:20"
    early=query(start="00:00",end="01:00",buffer_minutes=10,align_minutes=15)
    assert query(**{"from":"2028-02-28","to":day,"exceptions":[{"date":"2028-02-28"}],
                    "start":"00:00","end":"01:00","buffer_minutes":10,"align_minutes":15})["slots"]==early["slots"]
    assert early["slots"]==[dict(date=day,time="00:30",end="01:00",minutes=30,suggested_end="01:00")]
    assert query(**{"from":"2028-02-28","to":day,"weekdays":[2],"start":"00:00","end":"01:00",
                    "buffer_minutes":10,"align_minutes":15})["slots"]==early["slots"]
    assert windows(query(start="00:00",end="01:00",buffer_before_minutes=15,buffer_after_minutes=5))==[("00:25","01:00")]
    assert windows(query(start="22:00",end="23:59",buffer_before_minutes=25,buffer_after_minutes=5))==[("22:00","23:40")]
    late=query(start="22:00",end="23:59",buffer_minutes=15)
    assert late["slots"][0]["end"]=="23:50",late
    print("跨日、對齊、緩衝、工作日、日曆空檔、重疊合併、全天與時間點、閏日、分頁、過期防寫與 MCP 通過")

    add("09:00","13:10",date="2028-03-02")
    common=query(to="2028-03-02",weekdays=[2,4],common_only=True,
                 buffer_minutes=10,align_minutes=15,minutes=20,
                 breaks=[dict(start="16:00",end="16:30")])
    assert common["common_dates"]==[day,"2028-03-02"]
    assert [(s["time"],s["end"]) for s in common["slots"]]==[
        ("13:30","13:50"),("14:45","16:00"),("16:30","16:50")],common
    assert all(s["date"]==day for s in common["slots"])
    for i in range(13):
        add(f"{9+i//2:02}:{i%2*30+10:02}",f"{9+i//2:02}:{i%2*30+15:02}",date="2028-03-03")
    params={"from":"2028-03-03","to":"2028-03-04","common_only":True,"minutes":10}
    first=query(**params)
    assert first["total"]==14 and first["next_offset"]==12
    last=query(**params,offset=12,revision=first["revision"])
    assert len(last["slots"])==2 and last["common_dates"]==first["common_dates"]
    print("共同空檔、跨日分區、全日占用與共同時段分頁通過")

with tempfile.TemporaryDirectory() as root:
    env=dict(os.environ,HOME=root,XDG_DATA_HOME=root)
    original=add("09:00","10:15")["events"][0]
    snapshot=add("11:00","12:00")
    token=snapshot["revision"]
    options=dict(start="09:30",end="12:00",minutes=75,buffer_minutes=15)
    assert not query(**options)["slots"]
    move=dict(reschedule_id=original["id"],revision=token)
    available=query(**options,**move)
    assert available["revision"]==token and windows(available)==[("09:30","10:45")]
    assert ui("list")==snapshot
    for extra in [dict(reschedule_id=original["id"]),dict(reschedule_id="missing",revision=token)]:
        run("--calendar",data=json.dumps(dict(op=op,**{"from":day},**extra)),valid=False)
    add("09:35","09:45")
    assert query(**move)["error"]=="calendar_changed"
    assert ui("save",event=dict(original,time="09:30",end="10:45"),previous=original,revision=token)["error"]=="calendar_changed"
    print("改期空檔、緩衝、無寫入與版本衝突保護通過")
