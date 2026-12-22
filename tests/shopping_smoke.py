"""使用暫存帳號驗證採買清單的 CLI、MCP、版本檢查與存檔。"""
from concurrent.futures import ThreadPoolExecutor
from decimal import Decimal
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
    out=run("--shopping", data=json.dumps(dict(op="shopping_"+op, **fields), ensure_ascii=False), ok=ok)
    return json.loads(out) if ok else None

def rpc(op, fields, *, deferred=False, allowed=None, fail=False):
    name = "shopping_"+op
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
    actions = ("query","list_create","list_update","list_delete","add","mark","update","delete")
    for label in ("office.shopping","採買清單","Shopping List","買い物リスト","장보기 목록"):
        tools=json.loads(run("--find-tools","app:"+label,"--limit","12","--json"))
        names={m["tool"]["name"] for m in tools["matches"]}
        assert {"shopping_"+s for s in actions} <= names,(label,names)
    for phrase,action in [("購物清單","shopping_query"),("加入購物清單","shopping_add"),
                          ("食材採買清單","recipe_scale"),("記錄實付","shopping_mark")]:
        tools=json.loads(run("--find-tools",phrase,"--limit","3","--json"))
        assert tools["matches"][0]["tool"]["name"]==action,phrase
    first=cli()
    assert first==rpc("query",{})==json.loads(run("--local-tool","shopping_query",'{"request":"{}"}'))
    assert first["list"] is None and first["revision"]=="empty"
    book=Path(tmp)/"agenticos"/"shopping.json"
    assert not book.exists() and not book.with_suffix(".lock").exists()
    for flag in ("--packing-ui","--daybook-ui","--inventory-ui","--occasions-ui","--calendar-ui"):
        run(flag,data='{"op":"shopping_query"}',ok=False)
    for op in ("packing_query","task_query","occasion_create","daybook_query","contacts_delete"):
        run("--shopping-ui",data=json.dumps(dict(op=op)),ok=False)
    rpc("query",{"op":"shopping_list_create"},fail=True)
    rpc("list_create",dict(revision="empty",list={"name":"越權"}),allowed="shopping_query",fail=True)
    for value in ["-1","1e3","1.123","1000000000","7.","NaN",2.5]:
        cli("list_create",revision="empty",list=dict(name="測試",budget=value),ok=False)
    assert cli()==first
    info=dict(name="早午餐",budget="20.50")
    items=[dict(name="雞蛋",quantity=3,bought=1,price="5.10",paid_price="6.25",note="冷藏",unit="6 顆"),
           dict(name="試吃",bought=1,paid_price="0",price="0"),dict(name="豆漿",quantity=4,price="1.20")]
    created=rpc("list_create",dict(revision="empty",list=info,items=items),deferred=True)
    lid=created["list"]["id"]
    def args(**data):
        return dict(list_id=lid,revision=cli()["revision"],**data)
    original=cli()
    assert not book.stat().st_mode&0o077
    totals=original["totals"]
    assert totals["quantity"]==8 and totals["bought"]==2
    assert totals["planned"]["total"]=="20.10"
    assert totals["spent"]==dict(subtotal="6.25",total="6.25",unknown=0)
    assert totals["remaining"]["total"]=="15.00"
    assert totals["projected"]["total"]=="21.25" and totals["over_by"]=="0.75"
    assert cli(view="pending")["items"]==original["items"][::2]
    assert cli(view="bought")["items"]==original["items"][1:2]
    assert cli(view="unpriced")["total"]==0
    assert cli(text="冷藏")["totals"]==totals and cli(text="顆")["total"]==1
    a,b,c=[item["id"] for item in original["items"]]
    for override in (dict(name=""),dict(quantity=1000),dict(quantity=0),dict(bought=2),dict(note="字"*81),
                     dict(unit="料"*33),dict(price="-0.25"),dict(paid_price="3"),dict(price="1e3"),
                     dict(price=1.25),dict(price="7.111"),dict(id=a),dict(name="a\nb")):
        cli("add",**args(items=[dict(name="前一筆"),{"name":"測試",**override}]),ok=False)
    cli("mark",**args(updates=[dict(id=a,bought=2),dict(id=b,bought=2)]),ok=False)
    cli("mark",**args(updates=[dict(id=a,bought=0),dict(id=c,bought=1,paid_price="-1")]),ok=False)
    cli("mark",**args(updates=[dict(id=c,bought=0,paid_price="2.00")]),ok=False)
    cli("mark",**args(updates=[]),ok=False)
    cli("add",**args(items=[dict(name="超出上限")]*25),ok=False)
    cli("mark",**args(updates=[dict(id=a,bought=2),dict(id=a,bought=1)]),ok=False)
    cli("delete",**args(id=str(uuid4())),ok=False)
    assert cli()==original
    marked=rpc("mark",args(updates=[dict(id=a,bought=3),dict(id=c,bought=2)]))
    t=marked["totals"]
    assert t["bought"]==6 and t["projected"]==dict(subtotal="21.15",unknown=2,total=None)
    assert t["balance"] is None and t["over_by"]=="0.65"
    assert cli(view="unpriced")["items"][0]["id"]==c
    assert rpc("mark",args(updates=[dict(id=a,bought=3)]))["revision"]==marked["revision"]
    r=rpc("mark",args(updates=[dict(id=c,bought=2,paid_price="0.10")]))
    assert r["totals"]["spent"]["total"]=="18.95"
    cli("update",**args(id=a,item=dict(quantity=2)),ok=False)
    edited=rpc("update",args(id=a,item=dict(quantity=2,bought=0)))
    assert edited["item"]["name"]=="雞蛋" and edited["item"]["paid_price"]==""
    assert cli()["totals"]["balance"]=="7.70"
    cli("update",**args(id=a,item=dict(price="")))
    assert cli()["totals"]["balance"] is None and cli()["totals"]["over_by"] is None
    cli("update",**args(id=a,item=dict(price="5.1")))
    result=rpc("add",args(items=[dict(name=f"物品{i}") for i in range(10)]))
    start=cli()
    assert len(start["items"])==7 and start["item_count"]==13
    cli(offset=7,ok=False)
    second=cli(offset=start["next_offset"],revision=start["revision"])
    assert second==cli(anchor_id=result["ids"][-1]) and second["prev_offset"]==0 and second["next_offset"] is None
    copied=rpc("list_create",dict(revision=start["revision"],list={"name":"下週清單"},copy_from=lid))
    newer=cli()
    assert newer["list"]["id"]==copied["list"]["id"]!=lid
    assert newer["list"]["budget"]=="20.50"
    assert newer["totals"]["bought"]==0 and newer["item_count"]==13
    assert all(x["paid_price"]=="" for x in newer["items"])
    assert cli(list_id=lid)["items"]==start["items"] and newer["items"][0]["id"]!=a
    cli("mark",list_id=newer["list"]["id"],revision=newer["revision"],updates=[dict(id=a,bought=1)],ok=False)
    assert cli(offset=7,revision=start["revision"])=={"error":"shopping_changed"}
    assert cli("list_delete",list_id=lid,revision=start["revision"])=={"error":"shopping_changed"}
    rpc("list_update",args(list={"name":"週末","budget":"0"}))
    assert cli(list_id=lid)["totals"]["over_by"]=="12.80"
    rpc("list_update",args(list={"budget":""}))
    assert cli(list_id=lid)["totals"]["over_by"] is None
    rpc("delete",args(id=b))
    assert cli(list_id=lid)["item_count"]==12
    rpc("list_delete",args())
    assert len(cli()["lists"])==1 and cli()["item_count"]==13
    print("8 個工具通過四語檢索、CLI、一般與延後載入 MCP、批次原子性、定點小數、預算、部分採買、缺價、跨頁、複製及衝突驗證")
    lid=newer["list"]["id"]
    v=args()
    def compete(i):
        p=subprocess.run([binary,"--shopping"],input=json.dumps(dict(op="shopping_add",**v,items=[dict(name=str(i))])),
                         text=True,capture_output=True,timeout=20,env=env)
        return p.returncode==0 and "ids" in json.loads(p.stdout)
    with ThreadPoolExecutor(max_workers=6) as pool:
        assert sum(pool.map(compete,range(6)))==1
    assert cli()["item_count"]==14
    while cli()["item_count"]<128:
        n=min(6,128-cli()["item_count"])
        cli("add",**args(items=[dict(name="字"*40,quantity=999,price="999999999.99",unit="盒"*32,note="測"*80) for _ in range(n)]))
    # 保留原來的兩項估價，再加 114 種各 999 件，分幣總額超過 JavaScript 的安全整數。
    expected=Decimal("15.00")+114*999*Decimal("999999999.99")
    assert cli()["totals"]["planned"]["subtotal"]==str(expected)
    cli("add",**args(items=[dict(name="滿")]),ok=False)
    for n in range(23):
        cli("list_create",revision=cli()["revision"],list=dict(name="字"*40),copy_from=lid)
    assert len(cli()["lists"])==24
    cli("list_create",revision=cli()["revision"],list=dict(name="滿"),ok=False)
    assert len(json.dumps(cli(offset=21,revision=cli()["revision"]),ensure_ascii=False).encode())<32*1024
    other=book.with_suffix(".source")
    book.rename(other)
    book.symlink_to(other)
    cli(ok=False)
    book.unlink()
    book.write_text('{"revision":"bad","lists":[]}')
    cli("list_create",revision="empty",list={"name":"防止覆寫"},ok=False)
    assert "bad" in book.read_text()
    print("並行寫入、24 份共 3072 種物品、金額加總、檔案上限與損毀防護通過")
