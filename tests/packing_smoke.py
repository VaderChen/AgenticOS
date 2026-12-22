"""使用暫存帳號驗證行李清單的 CLI、MCP、版本檢查與存檔。"""
from concurrent.futures import ThreadPoolExecutor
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
    out=run("--packing", data=json.dumps(dict(op="packing_"+op, **fields), ensure_ascii=False), ok=ok)
    return json.loads(out) if ok else None

def rpc(op, fields, *, deferred=False, allowed=None, fail=False):
    name = "packing_"+op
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
    actions = ("query","trip_create","trip_update","trip_delete","add","mark","update","delete")
    for label in ("office.packing","行李清單","Packing List","持ち物リスト","여행 짐 목록"):
        tools=json.loads(run("--find-tools","app:"+label,"--limit","12","--json"))
        names={m["tool"]["name"] for m in tools["matches"]}
        assert {"packing_"+s for s in actions} <= names,(label,names)
    first=cli()
    assert first==rpc("query",{})==json.loads(run("--local-tool","packing_query",'{"request":"{}"}'))
    assert first["trip"] is None and first["revision"]=="empty"
    book=Path(tmp)/"agenticos"/"packing.json"
    assert not book.exists() and not book.with_suffix(".lock").exists()
    for flag in ("--daybook-ui","--inventory-ui","--occasions-ui","--calendar-ui"):
        run(flag,data='{"op":"packing_query"}',ok=False)
    for op in ("task_query","occasion_create","daybook_query","contacts_delete"):
        run("--packing-ui",data=json.dumps(dict(op=op)),ok=False)
    rpc("query",{"op":"packing_trip_create"},fail=True)
    rpc("trip_create",dict(revision="empty",trip={"name":"越權"}),allowed="packing_query",fail=True)
    for fields in (dict(name=""),dict(name="字"*41),dict(date="2027-02-29"),dict(date="0000-01-01"),
                   dict(date="2027-2-01"),dict(id=str(uuid4())),dict(checked_limit_g=-1)):
        cli("trip_create",revision="empty",trip={"name":"測試",**fields},ok=False)
    assert cli()==first
    trip=dict(name="週末旅行",date="2028-02-29",carry_limit_g=1800,checked_limit_g=2500)
    items=[dict(name="相機",quantity=3,packed=1,grams=810,note="側袋"),dict(name="證件",packed=1),
           dict(name="襪子",quantity=4,grams=40,bag="checked")]
    created=rpc("trip_create",dict(revision="empty",trip=trip,items=items),deferred=True)
    tid=created["trip"]["id"]
    def args(**data):
        return dict(trip_id=tid,revision=cli()["revision"],**data)
    original=cli()
    assert not book.stat().st_mode&0o077
    assert original["totals"]["all"]==dict(quantity=8,packed=2,grams=2590,packed_g=810,unknown=1,over_g=630)
    assert original["totals"]["checked"]["over_g"]==0
    assert cli(view="pending",bag="carry")["items"]==original["items"][:1]
    assert cli(view="packed")["items"]==original["items"][1:2]
    assert cli(text="側袋")["totals"]==original["totals"]
    a,b,c=[item["id"] for item in original["items"]]
    for override in (dict(name=""),dict(quantity=1000),dict(quantity=0),dict(packed=2),dict(note="字"*81),
                     dict(bag="bag"),dict(grams=-1),dict(grams=1.25),dict(id=a),dict(name="a\nb")):
        cli("add",**args(items=[dict(name="前一筆"),{"name":"測試",**override}]),ok=False)
    cli("mark",**args(updates=[dict(id=a,packed=2),dict(id=b,packed=2)]),ok=False)
    cli("mark",**args(updates=[dict(id=a,packed=2),dict(id=a,packed=1)]),ok=False)
    cli("delete",**args(id=str(uuid4())),ok=False)
    assert cli()==original
    marked=rpc("mark",args(updates=[dict(id=a,packed=3),dict(id=c,packed=2)]))
    assert marked["totals"]["all"]["packed"]==6
    assert rpc("mark",args(updates=[dict(id=a,packed=3)]))["revision"]==marked["revision"]
    cli("update",**args(id=a,item=dict(quantity=2)),ok=False)
    edited=rpc("update",args(id=a,item=dict(quantity=2,packed=1,bag="checked")))
    assert edited["item"]["name"]=="相機" and edited["item"]["note"]=="側袋"
    assert cli()["totals"]["all"]["over_g"]==0
    result=rpc("add",args(items=[dict(name=f"物品{i}") for i in range(10)]))
    start=cli()
    assert len(start["items"])==7 and start["item_count"]==13
    cli(offset=7,ok=False)
    second=cli(offset=start["next_offset"],revision=start["revision"])
    assert second==cli(anchor_id=result["ids"][-1]) and second["prev_offset"]==0 and second["next_offset"] is None
    copied=rpc("trip_create",dict(revision=start["revision"],trip={"name":"第二次旅行"},copy_from=tid))
    newer=cli()
    assert newer["trip"]["id"]==copied["trip"]["id"]!=tid
    assert newer["trip"]["date"]=="" and newer["trip"]["carry_limit_g"]==1800
    assert newer["totals"]["all"]["packed"]==0 and newer["item_count"]==13
    assert cli(trip_id=tid)["items"]==start["items"] and newer["items"][0]["id"]!=a
    cli("mark",trip_id=newer["trip"]["id"],revision=newer["revision"],updates=[dict(id=a,packed=1)],ok=False)
    assert cli(offset=7,revision=start["revision"])=={"error":"packing_changed"}
    assert cli("trip_delete",trip_id=tid,revision=start["revision"])=={"error":"packing_changed"}
    rpc("trip_update",args(trip={"name":"花蓮","date":""}))
    assert cli(trip_id=tid)["trip"]["date"]==""
    rpc("delete",args(id=b))
    assert cli(trip_id=tid)["item_count"]==12
    rpc("trip_delete",args())
    assert len(cli()["trips"])==1 and cli()["item_count"]==13
    print("8 個工具通過四語檢索、CLI、一般與延後載入 MCP、批次原子性、分袋限重、跨頁、複製及衝突驗證")
    tid=newer["trip"]["id"]
    v=args()
    def compete(i):
        p=subprocess.run([binary,"--packing"],input=json.dumps(dict(op="packing_add",**v,items=[dict(name=str(i))])),
                         text=True,capture_output=True,timeout=20,env=env)
        return p.returncode==0 and "ids" in json.loads(p.stdout)
    with ThreadPoolExecutor(max_workers=6) as pool:
        assert sum(pool.map(compete,range(6)))==1
    assert cli()["item_count"]==14
    while cli()["item_count"]<128:
        n=min(6,128-cli()["item_count"])
        cli("add",**args(items=[dict(name="字"*40,quantity=999,grams=1000000,note="測"*80) for _ in range(n)]))
    assert cli()["totals"]["all"]["grams"]>2**32
    cli("add",**args(items=[dict(name="滿")]),ok=False)
    for n in range(23):
        cli("trip_create",revision=cli()["revision"],trip=dict(name="字"*40),copy_from=tid)
    assert len(cli()["trips"])==24
    cli("trip_create",revision=cli()["revision"],trip=dict(name="滿"),ok=False)
    assert len(json.dumps(cli(offset=21,revision=cli()["revision"]),ensure_ascii=False).encode())<32*1024
    other=book.with_suffix(".source")
    book.rename(other)
    book.symlink_to(other)
    cli(ok=False)
    book.unlink()
    book.write_text('{"revision":"bad","trips":[]}')
    cli("trip_create",revision="empty",trip={"name":"防止覆寫"},ok=False)
    assert "bad" in book.read_text()
    print("並行寫入、24 趟共 3072 種物品、重量加總、檔案上限與損毀防護通過")
