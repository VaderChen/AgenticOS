"""使用暫存帳號驗證物品借還的 CLI、MCP、版本檢查與存檔。"""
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
    out=run("--lending", data=json.dumps(dict(op="lending_"+op, **fields)), ok=ok)
    return json.loads(out) if ok else None

def rpc(op, fields, *, deferred=False, allowed=None, fail=False):
    name = "lending_"+op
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
    for label in ("office.lending","物品借還","Item Lending","物品貸借","물품 대여"):
        tools=json.loads(run("--find-tools","app:"+label,"--limit","12","--json"))
        assert {r["tool"]["name"] for r in tools["matches"] if r["tool"]["name"].startswith("lending_")} == {
            "lending_"+s for s in ("query","history","create","update","return","undo_return","delete")
        },(label,tools)
    start=cli()
    assert start==rpc("query",{})==json.loads(run("--local-tool","lending_query",'{"request":"{}"}'))
    assert start["revision"]=="empty" and start["total"]==0
    day=start["today"]
    def when(n):
        return (date.fromisoformat(day)+timedelta(days=n)).isoformat()
    item=dict(name="轉接頭",direction="lent",person="測試 A",quantity=16,unit="個",start=when(-10),due=when(-1))
    rpc("create",dict(revision="empty",item=item),allowed="lending_query",fail=True)
    rpc("query",dict(op="lending_create",revision="empty",item=item),fail=True)
    run("--lending-ui",data='{"op":"inventory_query"}',ok=False)
    run("--inventory-ui",data='{"op":"lending_query"}',ok=False)
    for bad in (dict(name=" "),dict(quantity=0),dict(quantity=True),dict(person="A\nB"),dict(direction="private"),
                dict(due="2025-02-29"),dict(start=when(1)),dict(due=when(-11)),dict(note="甲"*108),dict(id="X")):
        cli("create",revision="empty",item=dict(item,**bad),ok=False)
    assert cli()==start
    first=rpc("create",dict(revision="empty",item=item),deferred=True)
    assert first["item"]["remaining"]==16 and first["item"]["status"]=="overdue"
    key=first["item"]["id"]
    rev=first["revision"]
    for n in range(10):
        res=cli("create",revision=rev,item=dict(item,name=f"設備{n}",direction="borrowed",due=when(n) if n<9 else "",note="工作室"))
        rev=res["revision"]
    page=cli()
    assert page["counts"]==dict(all=11,open=11,overdue=1,soon=8,closed=0)
    assert page["items"][0]["id"]==key and page["items"][1]["status"]=="today"
    assert cli(view="soon",days=0)["total"]==1
    assert cli(text="工作室",direction="borrowed")["total"]==10
    assert cli(view="overdue",text="a")["total"]==1
    assert cli(direction="lent")["total"]==1
    cursor=dict(revision=rev,today=day,offset=page["next_offset"])
    second=rpc("query",cursor,deferred=True)
    assert len(second["items"])==3 and second["next_offset"] is None and second["items"][-1]["due"] is None
    assert not {r["id"] for r in page["items"]}&{r["id"] for r in second["items"]}
    assert cli(**dict(cursor,today=when(-1)))=={"error":"lending_changed"}
    cli(offset=8,ok=False)
    cli("return",id=key,revision=rev,amount=17,ok=False)
    cli("return",id=key,revision=rev,amount=0,ok=False)
    cli("return",id=key,revision=rev,amount=1,date=when(1),ok=False)
    cli("return",id=key,revision=rev,amount=1,date=when(-11),ok=False)
    cli("undo_return",id=key,revision=rev,ok=False)
    loan=rpc("update",dict(id=key,revision=rev,item=dict(due=when(3))))
    assert loan["item"]["days_left"]==3 and cli(**cursor)=={"error":"lending_changed"}
    rev=loan["revision"]
    for n in range(9):
        result=cli("return",id=key,revision=rev,amount=1,date=when(n-9))
        rev=result["revision"]
        assert result["item"]["remaining"]==15-n
    assert cli("history",revision=rev,id=key,offset=8)["returns"]==[dict(date=when(-9),amount=1)]
    log=rpc("history",dict(revision=rev,id=key))
    assert log["total"]==9 and log["returns"][0]["date"]==when(-1)
    cli("update",id=key,revision=rev,item=dict(quantity=8),ok=False)
    cli("return",id=key,revision=rev,amount=1,date=when(-3),ok=False)
    final=rpc("return",dict(id=key,revision=rev,amount=7),deferred=True)
    assert final["item"]["status"]=="closed" and cli(view="closed")["total"]==1
    undo=rpc("undo_return",dict(id=key,revision=final["revision"]))
    assert undo["item"]["remaining"]==7 and undo["item"]["return_count"]==9
    rev=undo["revision"]
    def race(_):
        r=subprocess.run([binary,"--lending-ui"],env=env,capture_output=True,text=True,timeout=10,
                         input=json.dumps(dict(op="lending_return",revision=rev,id=key,amount=3)))
        return r.returncode==0 and "item" in json.loads(r.stdout)
    with ThreadPoolExecutor(max_workers=4) as pool:
        assert sum(pool.map(race,range(4)))==1
    restored=cli(direction="lent")
    assert restored["items"][0]["remaining"]==4
    assert cli("delete",id=key,revision=rev)=={"error":"lending_changed"}
    assert rpc("delete",dict(id=key,revision=restored["revision"]))["deleted"]==key
    assert cli(direction="lent")["total"]==0
    path=Path(tmp)/"agenticos"/"lending.json"
    saved=json.loads(path.read_text())
    saved["items"][0]["returns"]=[dict(date=day,amount=2**32-1)]
    path.write_text(json.dumps(saved))
    damaged=path.read_bytes()
    cli(ok=False)
    assert path.read_bytes()==damaged
    print("物品借還七個工具、四語搜尋、唯讀權限、跨應用隔離、期限、分頁、續借、分次歸還、撤回、競爭寫入及損毀保護通過。")
