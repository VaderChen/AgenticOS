"""使用暫存帳號驗證習慣追蹤的 CLI、MCP、版本檢查與存檔。"""
from concurrent.futures import ThreadPoolExecutor
from datetime import date, timedelta
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile

binary = sys.argv[1]

def run(*args, data="", ok=True):
    p = subprocess.run([binary, *args], input=data, capture_output=True, env=env, text=True, timeout=20)
    assert (p.returncode == 0) == ok, (args, p.stderr, p.stdout)
    return p.stdout

def cli(op='query', *, ok=True, **fields):
    out=run("--habits", data=json.dumps(dict(op="habit_"+op, **fields)), ok=ok)
    return json.loads(out) if ok else None

def rpc(op, fields, *, deferred=False, allowed=None, fail=False):
    name = "habit_"+op
    params = dict(name=name,arguments=dict(request=json.dumps(fields)))
    if deferred:
        params = dict(name="agenticos.call",arguments=params)
    messages = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages)
    out = run("--mcp","--allow",allowed or name,*(["--defer-tools"] if deferred else []),data=wire)
    reply = json.loads(out.splitlines()[-1])
    if fail:
        assert "error" in reply or reply["result"]["isError"],reply
        return
    assert not reply["result"]["isError"],reply
    return reply["result"]["structuredContent"]

with tempfile.TemporaryDirectory() as tmp:
    env=dict(os.environ,HOME=tmp,XDG_DATA_HOME=tmp)
    def agenda(**fields):
        return json.loads(run("--daybook",data=json.dumps(dict(op="daybook_query",source="habits",**fields))))
    for label in ("office.habits","習慣追蹤","Habit Tracker","習慣トラッカー","습관 추적"):
        tools=json.loads(run("--find-tools","app:"+label,"--limit","12","--json"))
        assert {r["tool"]["name"] for r in tools["matches"] if r["tool"]["name"].startswith("habit_")} == {
            "habit_"+s for s in ("query","create","update","mark","delete")
        },(label,tools)
    start=cli()
    assert start==rpc("query",{})==json.loads(run("--local-tool","habit_query",'{"request":"{}"}'))
    assert start["revision"]=="empty" and start["total"]==0
    day=date.fromisoformat(start["today"])
    def when(n):return (day+timedelta(days=n)).isoformat()
    def dow(n):return (day+timedelta(days=n)).isoweekday()
    def rev():return cli()["revision"]
    def ui(flag,op):return run(flag,data=json.dumps(dict(op=op)),ok=False)
    for flag in ("--daybook-ui","--tasks-ui","--lending-ui","--calendar-ui"):
        ui(flag,"habit_query")
    for op in ("daybook_query","task_delete","lending_query"):ui("--habits-ui",op)
    rpc("query",{"op":"habit_delete"},fail=True)
    rpc("create",dict(revision="empty",item={"name":"不得寫入"}),allowed="habit_query",fail=True)
    for bad in ({"name":""},{"name":"\n"},{"name":"甲"*54},{"start":when(1)},{"weekdays":[1,1]},{"weekdays":[0]},{"weekdays":[]},{"daybook":1},{"op":"x"}):
        cli("create",item={"name":"無效",**bad},revision="empty",ok=False)
    assert cli()==start
    first=rpc("create",dict(revision="empty",item=dict(name="讀書",weekdays=[dow(0),dow(-2)],start=when(-20))),deferred=True)
    key=first["item"]["id"]
    assert not first["item"]["daybook"] and agenda()["total"]==0
    for n in (-21,-1,1):
        cli("mark",date=when(n),done=True,id=key,revision=rev(),ok=False)
    for n in (-7,-9,-2):
        m=rpc("mark",dict(id=key,date=when(n),done=True,revision=rev()))
    assert m["item"]["streak"]==3==m["item"]["best"]
    assert cli("mark",id=key,date=when(-2),done=True,revision=rev())["revision"]==m["revision"]
    undone=cli("mark",id=key,date=when(-7),done=False,revision=rev())
    assert undone["item"]["streak"]==1 and undone["item"]["completed"]==2
    assert cli("mark",id=key,date=when(-7),done=True,revision=rev())["item"]["streak"]==3
    new=cli("update",id=key,item=dict(daybook=True),revision=rev())
    previous=agenda()
    assert previous["total"]==2 and [e["date"] for e in previous["items"]]==[when(0),when(5)]
    checked=cli("mark",id=key,date=when(0),done=True,revision=rev())
    assert checked["item"]["streak"]==4 and agenda()["total"]==1
    assert agenda(revision=previous["revision"])["error"]=="daybook_changed"
    assert cli("delete",id=key,revision=new["revision"])=={"error":"habits_changed"}
    hold=rpc("update",dict(id=key,item=dict(paused=True),revision=rev()))
    assert hold["item"]["effective"]==when(1) and cli()["total"]==0 and agenda()["total"]==0
    assert cli(view="paused")["items"][0]["completed"]==4
    again=cli("update",id=key,item=dict(paused=False,weekdays=[dow(-1)]),revision=rev())
    assert again["item"]["effective"]==when(1)
    assert cli(week=when(-2))["items"][0]["days"][dow(-2)-1]=="done"
    assert cli(week=when(6))["items"][0]["days"][dow(6)-1]=="future"
    assert cli()["counts"]["done"]==1 and cli(view="today")["total"]==1
    assert cli("update",id=key,item=dict(weekdays=[1,2,3,4,5,6,7]),revision=rev())["item"]["best"]==4
    assert agenda(days=31)["total"]==30
    for n in range(7):
        cli("create",revision=rev(),item=dict(name=f"Habit {n}"))
    page=cli(text="HABIT")
    cursor=dict(text="HABIT",offset=page["next_offset"],revision=page["revision"],today=page["today"])
    assert cli(**cursor)["items"][0]["name"]=="Habit 6"
    assert cli(**{**cursor,"today":when(-1)})=={"error":"habits_changed"}
    cli(offset=6,ok=False)
    version=rev()
    def race(n):
        p=subprocess.run([binary,"--habits"],input=json.dumps(dict(op="habit_create",item=dict(name=f"同時{n}"),revision=version)),env=env,capture_output=True,text=True)
        return p.returncode==0 and "item" in json.loads(p.stdout)
    with ThreadPoolExecutor(max_workers=4) as pool:
        assert sum(pool.map(race,range(4)))==1
    assert cli(**cursor)=={"error":"habits_changed"} and cli(text="同時")["total"]==1
    assert rpc("delete",dict(revision=rev(),id=key))["deleted"]==key
    assert cli(text="讀書")["total"]==0 and agenda()["total"]==0
    path=Path(tmp)/"agenticos/habits.json"
    data=json.loads(path.read_bytes())
    data["items"][0]["marks"]=[when(0),when(0)]
    damage=json.dumps(data)
    path.write_text(damage)
    cli("create",revision=data["revision"],item={"name":"不可寫入"},ok=False)
    assert path.read_text()==damage and agenda()["unavailable"]==["habits"]
    print("習慣五種工具、四語搜尋、CLI、一般與延後 MCP、讀寫隔離、補登、休息日、暫停與復原、總覽、分頁、併發及損毀保護通過")
