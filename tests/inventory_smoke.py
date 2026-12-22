"""以隔離個人目錄驗證桌面、CLI 與 Agent 共用物品庫存。"""
from concurrent.futures import ThreadPoolExecutor
from datetime import date, timedelta
import json
import os
import subprocess
import sys
import tempfile

binary = sys.argv[1]

def run(*args, data="", ok=True):
    proc = subprocess.run([binary, *args], env=env, input=data, capture_output=True,
                          timeout=20, text=True)
    assert (proc.returncode == 0) == ok, (args, proc.stderr, proc.stdout)
    return proc.stdout

def cli(op="inventory_query", ui=False, ok=True, **fields):
    raw = run("--inventory-ui" if ui else "--inventory", data=json.dumps(dict(op=op, **fields)), ok=ok)
    if ok:
        return json.loads(raw)

def rpc(name, fields, allow=None, fail=False, deferred=False):
    inputs = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=dict(request=json.dumps(fields)))),
    ]
    args = ["--mcp", "--allow", allow or name]
    if deferred:
        args.append("--defer-tools")
        inputs[-1]["params"] = dict(name="agenticos.call", arguments=inputs[-1]["params"])
    data = "".join(json.dumps(dict(jsonrpc="2.0", **i))+"\n" for i in inputs)
    reply = json.loads(run(*args, data=data).splitlines()[-1])
    if fail:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    assert not reply["result"]["isError"], reply
    return reply["result"]["structuredContent"]

with tempfile.TemporaryDirectory() as temp:
    env = dict(os.environ, HOME=temp, XDG_DATA_HOME=temp)
    tools = {"inventory_"+key for key in ("query","create","update","pick","withdraw","delete","count_preview","count")}
    for label in ["office.inventory","物品庫存","Inventory","在庫管理","재고 관리"]:
        result = json.loads(run("--find-tools", "app:"+label, "--limit", "8", "--json"))
        assert tools <= {r["tool"]["name"] for r in result["matches"]}, label
    initial = rpc("inventory_query", {})
    assert json.loads(run("--local-tool","inventory_query",json.dumps(dict(request="{}"))))==initial
    day = initial["today"]
    tomorrow = (date.fromisoformat(day)+timedelta(days=1)).isoformat()
    common = dict(name="咖啡",unit="包",quantity=2,location="A")
    lots = [dict(common,lot="無期限"),dict(common,lot="B",expires=tomorrow),
            dict(common,lot="C",expires=day),dict(common,lot="A",expires=day),
            dict(common,expires="1999-01-01"),dict(common,unit="盒"),
            dict(common,location=""),dict(common,name="茶"),dict(common,quantity=0)]
    fields = dict(revision=initial["revision"],items=lots)
    rpc("inventory_create",fields,allow="inventory_query",fail=True)
    rpc("inventory_query",dict(op="inventory_create",**fields),fail=True)
    cli("task_query",ui=True,ok=False)
    for bad in [dict(name=" "),dict(quantity=-1),dict(expires="2025-02-29"),dict(expires="0000-01-01"),
                dict(name="清\n單"),dict(quantity=1000001),dict(id="a")]:
        cli("inventory_create",revision=initial["revision"],items=[common,dict(common,**bad)],ok=False)
    assert cli()==initial
    batch=rpc("inventory_create",fields)
    ids=batch["created"]
    revision=batch["revision"]
    assert cli("inventory_create",**fields)["error"]=="inventory_changed"
    assert cli(ui=True,days=0)["counts"]==dict(stock=8,soon=2,expired=1,empty=1,all=9)
    assert cli(view="soon",days=1)["total"]==3 and cli(location="")["total"]==1
    assert cli(text="b",location="A")["items"][0]["lot"]=="B"
    assert cli(view="all",anchor_id=ids[8])["offset"]==8
    cli(view="all",offset=8,ok=False)
    params=dict(revision=revision,id=ids[0],amount=7,today=day)
    before=cli()
    plan=rpc("inventory_pick",params)
    assert plan["available"]==8 and [i["lot"] for i in plan["items"]]==["C","A","B","無期限"]
    assert [i["left"] for i in plan["items"]]==[0,0,0,1]
    rpc("inventory_withdraw",params,allow="inventory_pick",fail=True)
    assert cli("inventory_withdraw",**dict(params,today=tomorrow))["error"]=="inventory_changed"
    assert cli("inventory_withdraw",**dict(params,amount=9))["error"]=="inventory_shortage"
    assert cli()==before
    used=rpc("inventory_withdraw",params)
    assert used["withdrawn"]==7 and used["items"]==plan["items"]
    assert cli("inventory_withdraw",**params)["error"]=="inventory_changed"
    updated=rpc("inventory_update",dict(id=ids[0],revision=used["revision"],item=dict(quantity=10)))
    assert updated["item"]["quantity"]==10 and updated["item"]["name"]=="咖啡"
    deleted=rpc("inventory_delete",dict(id=ids[0],revision=updated["revision"]))
    assert deleted["deleted"]==ids[0] and cli(view="all")["total"]==8
    batch=cli("inventory_create",revision=deleted["revision"],items=[dict(common,lot=str(n)) for n in range(12)])
    params=dict(revision=batch["revision"],today=day,amount=23,id=batch["created"][0])
    first=cli("inventory_pick",**params)
    assert first["next_offset"]==8
    second=cli("inventory_pick",**params,offset=first["next_offset"])
    assert [i["lot"] for i in second["items"]]==["8","9","10","11"]
    def race(_):
        p=subprocess.run([binary,"--inventory"],input=json.dumps(dict(op="inventory_withdraw",**params)),
                         capture_output=True,text=True,env=env,timeout=20)
        return not p.returncode and json.loads(p.stdout).get("withdrawn")==23
    with ThreadPoolExecutor(max_workers=4) as pool:
        assert sum(pool.map(race,range(4)))==1
    assert cli(text="咖啡",location="A")["total"]==3
    assert cli(text="咖啡",location="A",view="empty")["total"]==15
    assert cli("inventory_pick",**params,offset=8)["error"]=="inventory_changed"
    # 混合單位、已用完及未到期的批次。以批次 ID 比對，不能依顯示次序寫入。
    seed=cli("inventory_create",revision=cli()["revision"],items=[
        dict(common,name="紙杯",unit="箱",quantity=i,lot=str(i)) for i in range(24)])
    ids=seed["created"]
    counts=[dict(id=ids[2],quantity=0),dict(id=ids[0],quantity=12),
            dict(id=ids[1],quantity=1),dict(id=batch["created"][0],quantity=1)]
    snapshot=cli(view="all",text="紙杯")
    request=dict(counts=counts,revision=snapshot["revision"],today=snapshot["today"])
    preview=rpc("inventory_count_preview",request)
    assert [r["delta"] for r in preview["items"]] == [-2,12,0,1]
    assert preview["items"][-1]["unit"]=="包" and preview["items"][0]["unit"]=="箱"
    assert [preview[k] for k in ("changed","increased","decreased","unchanged","applied")]==[3,2,1,1,0]
    assert cli("inventory_count_preview",ui=True,**request)==preview
    assert rpc("inventory_count_preview",request,deferred=True)==preview
    rpc("inventory_count",request,allow="inventory_count_preview",fail=True,deferred=True)
    assert cli(view="all",text="紙杯")==snapshot
    rpc("inventory_count",request,allow="inventory_count_preview",fail=True)
    rpc("inventory_count_preview",dict(request,op="inventory_count"),fail=True)
    for bad in ([],counts*7,counts+[counts[0]],counts+[dict(id="unknown",quantity=1)],
                counts+[dict(id=ids[8],quantity=1000001)],counts+[dict(id=ids[9],quantity=-1)],
                counts+[dict(id=ids[9],quantity=True)],counts+[dict(id=ids[9],quantity=0.5)],
                counts+[dict(id=ids[9],quantity=1,unit="箱")]):
        for op in ["inventory_count_preview","inventory_count"]:
            cli(op,**dict(request,counts=bad),ok=False)
    assert cli("inventory_count",**dict(request,today=tomorrow))["error"]=="inventory_changed"
    assert cli(view="all",text="紙杯")==snapshot
    applied=rpc("inventory_count",request)
    assert applied["items"]==preview["items"] and applied["applied"]==3
    assert applied["revision"]!=request["revision"]
    for op in ["inventory_count_preview","inventory_count"]:
        assert cli(op,**request)["error"]=="inventory_changed"
    assert cli(text="紙杯")["items"][0]["quantity"]==12
    assert cli(view="empty",text="紙杯")["items"][0]["id"]==ids[2]
    same=cli("inventory_count",**dict(request,revision=applied["revision"]))
    assert same["changed"]==0 and same["revision"]==applied["revision"]
    many=dict(request,revision=applied["revision"],counts=[dict(id=i,quantity=1000000) for i in ids])
    assert rpc("inventory_count_preview",many)["changed"]==24
    assert rpc("inventory_count",many,deferred=True)["applied"]==24
    # 兩個盤點者從相同版本送出不同內容。成功者只能有一位，跨頁結果不可交錯。
    shared=cli()["revision"]
    def stocktake(value):
        entries=[dict(id=i,quantity=value) for i in ids]
        payload=dict(op="inventory_count",revision=shared,today=day,counts=entries)
        result=subprocess.run([binary,"--inventory"],input=json.dumps(payload),capture_output=True,
                              text=True,env=env,timeout=20)
        return value if not result.returncode and json.loads(result.stdout).get("applied")==24 else None
    with ThreadPoolExecutor(max_workers=2) as pool:
        winner,=[v for v in pool.map(stocktake,[4,7]) if v is not None]
    saved=cli(text="紙杯")
    for offset in [0,8,16]:
        rows=cli(text="紙杯",offset=offset,revision=saved["revision"],today=day)["items"]
        assert len(rows)==8 and all(item["quantity"]==winner for item in rows)
    for term,tool in [("批次盤點","inventory_count"),("盤點差異","inventory_count_preview")]:
        assert json.loads(run("--find-tools",term,"--limit","1","--json"))["matches"][0]["tool"]["name"]==tool
print("庫存查詢、到期分頁、併發領用、跨日、混合單位與 24 批同時盤點、整批拒絕、版本、一般及按需 MCP 權限通過")
