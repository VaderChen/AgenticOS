"""使用暫存帳號驗證紀念日與倒數的 CLI、MCP、版本檢查與存檔。"""
from concurrent.futures import ThreadPoolExecutor
from datetime import date, timedelta
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile
from uuid import uuid4

binary = sys.argv[1]

def run(*args, data="", ok=True):
    p = subprocess.run([binary, *args], input=data, capture_output=True, env=env, text=True, timeout=20)
    assert (p.returncode == 0) == ok, (args, p.stderr, p.stdout)
    return p.stdout

def cli(op='query', *, ok=True, **fields):
    out=run("--occasions", data=json.dumps(dict(op="occasion_"+op, **fields)), ok=ok)
    return json.loads(out) if ok else None

def rpc(op, fields, *, deferred=False, allowed=None, fail=False):
    name = "occasion_"+op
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
        return json.loads(run("--daybook",data=json.dumps(dict(op="daybook_query",source="occasions",**fields))))
    for label in ("office.occasions","紀念日與倒數","Occasions & Countdowns","記念日とカウントダウン","기념일과 디데이"):
        tools=json.loads(run("--find-tools","app:"+label,"--limit","12","--json"))
        names={m["tool"]["name"] for m in tools["matches"]}
        assert {"occasion_"+s for s in ("query","create","update","delete")} <= names,(label,names)
    first=cli()
    assert first==rpc("query",{})==json.loads(run("--local-tool","occasion_query",'{"request":"{}"}'))
    assert first["total"]==0 and first["revision"]=="empty"
    book=Path(tmp)/"agenticos"/"occasions.json"
    assert not book.exists() and not book.with_suffix(".lock").exists()
    day=date.fromisoformat(first["today"])
    def when(n):return (day+timedelta(days=n)).isoformat()
    def rev():return cli()["revision"]
    for flag in ("--daybook-ui","--tasks-ui","--habits-ui","--calendar-ui"):
        run(flag,data='{"op":"occasion_query"}',ok=False)
    for op in ("habit_query","task_create","daybook_query","lending_delete"):
        run("--occasions-ui",data=json.dumps(dict(op=op)),ok=False)
    rpc("query",{"op":"occasion_create"},fail=True)
    rpc("create",dict(revision="empty",item=dict(name="越權",date=when(0))),allowed="occasion_query",fail=True)
    for override in (dict(name=""),dict(date="2025-02-29"),dict(name="t\nx"),dict(date="0000-01-01"),
                     dict(kind="daily"),dict(leap="mar2"),dict(note="字"*161),dict(name="字"*54),dict(daybook=1),dict(id="a")):
        cli("create",revision="empty",item={"name":"測試","date":when(0),**override},ok=False)
    assert cli()==first
    created=rpc("create",dict(revision=rev(),item=dict(name="書店開幕",date=when(0),note="私人備註",kind="anniversary")),deferred=True)
    key=created["item"]["id"]
    assert not created["item"]["daybook"] and agenda()["total"]==0
    assert created["item"]["days"]==created["item"]["elapsed_days"]==created["item"]["years"]==0
    change=rpc("update",dict(id=key,revision=rev(),item=dict(daybook=True)))
    assert change["item"]["note"]=="私人備註"
    overview=agenda()
    assert overview["items"]==[dict(id=key,date=when(0),title="書店開幕",source="occasions")]
    assert cli("delete",revision=created["revision"],id=key)=={"error":"occasions_changed"}
    cli("update",id=key,revision=rev(),item=dict(note="新的私人備註"))
    assert agenda(revision=overview["revision"])==overview
    assert cli(text="新的私人")["total"]==1
    for i in (-7,-1,1,1,3,6,7,30,31):
        r=cli("create",revision=rev(),item=dict(name=f"Test {i}",date=when(i),daybook=True))
        assert r["item"]["days"]==i and r["item"]["years"] is None
    dates=rpc("query",{"calendar":True},deferred=True)
    assert dates["counts"]==dict(all=10,today=1,past=2,soon=6)
    assert [e["days"] for e in dates["items"]]==[0,1,1,3,6,7,30]
    assert dates["calendar"][1]==dict(date=when(1),count=2) and dates["calendar"][-1]==dict(date=when(30),count=1)
    assert dates["weekday"]==day.isoweekday()
    assert cli(on=when(1),text="tEsT")["total"]==2
    assert cli(view="past")["items"][0]["elapsed_days"]==1
    assert cli(kind="anniversary",view="today")["total"]==1
    assert agenda()["total"]==5 and agenda(days=31)["total"]==7
    assert agenda(revision=overview["revision"])=={"error":"daybook_changed"}
    page=dict(offset=dates["next_offset"],revision=dates["revision"],today=when(0))
    assert [e["days"] for e in cli(**page)["items"]]==[31,-1,-7]
    assert cli(**{**page,"today":when(-1)})=={"error":"occasions_changed"}
    cli(offset=7,ok=False)
    cli(on=when(1),view="past",ok=False)
    assert cli(anchor_id=cli(**page)["items"][-1]["id"])["offset"]==7
    assert rpc("delete",dict(revision=rev(),id=key))["deleted"]==key
    assert cli(**page)=={"error":"occasions_changed"}
    assert agenda()["total"]==4
    previous=rev()
    def add(i):
        req=json.dumps(dict(op="occasion_create",revision=previous,item=dict(name=str(i),date=when(3))))
        p=subprocess.run([binary,"--occasions"],env=env,text=True,input=req,capture_output=True,timeout=15)
        return p.returncode==0 and "item" in json.loads(p.stdout)
    with ThreadPoolExecutor(max_workers=4) as pool:
        assert sum(pool.map(add,range(6)))==1
    assert cli()["total"]==10
    assert not book.stat().st_mode & 0o077
    saved=book.read_bytes()
    data=json.loads(saved)
    data["items"][0]["id"]=data["items"][1]["id"]
    bad=json.dumps(data).encode()
    book.write_bytes(bad)
    cli(ok=False)
    cli("delete",id=data["items"][0]["id"],revision=data["revision"],ok=False)
    assert book.read_bytes()==bad and agenda()["unavailable"]==["occasions"]
    book.write_bytes(saved)
    other=book.with_suffix(".original")
    book.rename(other)
    book.symlink_to(other)
    cli(ok=False)
    assert other.read_bytes()==saved
    book.unlink()
    # 同一份帳本在相隔 24 小時的兩個本機時區顯示同一個原始日期。
    zone=env.get("TZ")
    try:
        env["TZ"]="UTC+10"
        west=cli()
        fixed=west["today"]
        cli("create",item={"name":"日期不隨時區漂移","date":fixed},revision=west["revision"])
        env["TZ"]="UTC-14"
        east=cli()
        assert east["items"][0]["date"]==fixed and east["items"][0]["days"]==-1
    finally:
        if zone is None:env.pop("TZ",None)
        else:env["TZ"]=zone
    # 滿載時使用需要 JSON 跳脫的文字，分頁也必須能通過桌面服務的回覆上限。
    many=dict(revision=str(uuid4()),items=[
        dict(id=str(uuid4()),name='"'*160,note='\\'*480,date=when(0),kind="once",leap="feb28",daybook=i%2==0)
        for i in range(2048)])
    book.write_text(json.dumps(many,separators=(",",":")))
    full=cli(calendar=True)
    assert full["total"]==2048 and full["calendar"][0]["count"]==2048
    assert len(json.dumps(full).encode())<32*1024 and len(full["items"])==7
    assert agenda()["total"]==1024
    cli("create",item={"name":"超出容量","date":when(0)},revision=full["revision"],ok=False)
    assert rev()==full["revision"]
    print("跨日換區與 2048 筆滿載查詢、分享、容量限制通過")
    print("紀念日四語搜尋、CLI、一般與按需 MCP、分頁、篩選、分享、版本衝突、併發、防誤寫與資料隔離通過")
