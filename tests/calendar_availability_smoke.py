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
    assert not result["isError"] and result["structuredContent"]==cli,result
    assert "私有行程" not in str(cli)
    return cli


with tempfile.TemporaryDirectory() as root:
    env=dict(os.environ,HOME=root,XDG_DATA_HOME=root)
    assert query()["slots"]==[dict(date=day,time="09:00",end="18:00",suggested_end="09:30",minutes=540)]
    add("08:30","09:30")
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
    usable=query(to="2028-03-01",minutes=90,point_minutes=60,ignore_all_day=True)
    assert [(s["time"],s["suggested_end"]) for s in usable["slots"]]==[
        ("12:30","14:00"),("15:00","16:30"),("09:00","10:30")]
    page=query(to="2028-03-30")
    assert page["next_offset"]==12 and page["total"]==32
    next_page=query(to="2028-03-30",offset=12,revision=page["revision"])
    assert next_page["slots"][0]["date"]=="2028-03-11",next_page
    for bad in [{"offset":1},{"from":"2027-02-29"},{"to":"2028-03-31"},{"to":"2028-02-28"},
                {"start":"24:00"},{"minutes":0},{"point_minutes":0},{"minutes":541},{"category":1}]:
        ui(op,False,**{"from":day,**bad})
    assert before==(path.read_bytes(),path.stat().st_mtime_ns)
    add("09:30","10:00")
    event=dict(id="",date=day,title="預約",category=0,time="09:30",end="10:00")
    assert ui("save",event=event,revision=page["revision"])["error"]=="calendar_changed"
    assert ui(op,**{"from":day,"to":"2028-03-30","offset":12,"revision":page["revision"]})["error"]=="calendar_changed"
    assert len(ui("list")["events"])==9
    assert op in str(run("--find-tools","app:office.calendar","--json"))
    print("日曆空檔、重疊合併、全天與時間點、閏日、分頁、過期防寫與 MCP 通過")
