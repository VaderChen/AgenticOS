"""透過真正的終端機、桌面服務與 MCP 比對多表彙整，測試檔僅存在暫存目錄。"""
import csv
import io
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile

bin_path = sys.argv[1] if len(sys.argv)>1 else "target/debug/agenticos"
tool = "table_stack"
flag = "--table-stack"


def encode(x):
    return json.dumps(x, ensure_ascii=False, separators=(",", ":"))


def call(*args, data="", ok=True):
    p = subprocess.run([bin_path,*args], input=data.encode(), capture_output=True, timeout=15)
    assert ok == (p.returncode==0), (args[:4],p.stderr[:300],p.stdout[:140])
    return p.stdout.decode()


def request(obj, ok=True):
    response = call(flag, "-", data=encode(obj), ok=ok)
    if ok:
        return json.loads(response)


def table(name, text, fmt="csv"):
    return dict(name=name,format=fmt,text=text)


a=table("甲","\ufeffID,額,註\r\n01,20,\"雙\"\"引,\n號\"\r\n02,03,\r\n")
b=table("乙","額\tID\n03\t02\n12\t03\n","tsv")
c=table("丙",'{"ID":"04","額":1234567890123456789,"區":"南"}\n',"jsonl")
req=dict(tables=[a,b,c],source_column="來源",dedup=True,to="csv")
result=request(req)
assert result["page_size"] == 20 and result["next_offset"] is None
assert result["columns"]==["來源","ID","額","註","區"]
assert result["items"]==[["甲","01","20",'雙"引,\n號',""],["甲","02","03","",""],["乙","03","12","",""],["丙","04","1234567890123456789","","南"]]
assert result["summary"]==dict(total=5,kept=4,columns=5,duplicates=1,filled=5,sources=3)
assert list(csv.reader(io.StringIO(result["text"])))==[result["columns"],*result["items"]]
assert result["sources"][1]==dict(name="乙",fields=2,rows=2,kept=1,duplicates=1,missing=[3,4],excluded_missing=[])
common=request(dict(req,mode="common",dedup=False))
assert common["columns"]==["來源","ID","額"] and common["excluded"]==["註","區"]
assert common["sources"][1]["excluded_missing"]==[0,1]
assert common["summary"]["filled"]==0 and common["summary"]["duplicates"]==1
assert request(dict(tables=[a,table("空","額,註,ID")],mode="strict"))["summary"]["total"]==2
assert request(dict(tables=[table("A","x"),table("B","x")],to="tsv"))["text"]=="x"
for bad in (dict(mode="strict"),dict(mode="other"),dict(tables=[a,table("B",'[["x"],["\\u0000"]]','json')]),dict(offset=5),dict(limit=0),dict(limit=101),
            dict(to="sql"),dict(dedup="true"),dict(source_column="註"),dict(tables=[a]),dict(foo=0),
            dict(tables=[a,a]),dict(tables=[a,table(" ","a")]),dict(tables=[a,table("B","x,x\n1,2")]),
            dict(tables=[a,table("B","x,y\n1")]),dict(tables=[a,table("B",'x\n"unterminated')]),
            dict(tables=[a,table("B","x\n","\n")]),dict(tables=[a,table("B","x")],mode="common"),
            dict(tables=[a,table("B","x\n"+"白"*23000)]),dict(tables=[a,dict(name="b",path="/tmp/b.csv")])):
    request({**req,**bad},False)
protected=request(dict(tables=[table("@A","=X\n+2"),table("B","=X\n  @SUM(1)")],to="tsv",protect=True,source_column="原表"))
assert protected["text"]=="原表\t'=X\n'@A\t'+2\nB\t'  @SUM(1)"
assert protected["items"][0]==["@A","+2"]
large=dict(tables=[table(str(i),"name,v\n"+"\n".join(f"{j:03},\"{'a'*235}\"" for j in range(100))) for i in range(2)],limit=100,to="csv")
offset=0
items=[]
while offset is not None:
    page=request(dict(large,offset=offset))
    assert page["summary"]["duplicates"]==100 and 0<len(page["items"])<100
    assert page["page_size"] == (len(page["items"]) if page["next_offset"] is not None else 100)
    assert len(encode(page).encode())<=60*1024
    assert len(list(csv.reader(io.StringIO(page["text"]))))==len(page["items"])+1
    items.extend(page["items"])
    offset=page["next_offset"]
assert [r[0] for r in items]==[f"{i:03}" for i in range(100)]*2
print("欄序、缺欄、前導零、引號、精確整數、空表、輸入拒絕、公式文字與分頁通過")

rng=random.Random(20261220)
for _ in range(35):
    data=[]
    expected=[]
    cols=[]
    for i in range(rng.randrange(2,7)):
        header=["代碼"]+rng.sample(["甲","乙","丙","丁"],rng.randrange(1,5))
        rng.shuffle(header)
        cols.extend(k for k in header if k not in cols)
        grid=[header]
        for row in range(rng.randrange(1,5)):
            grid.append([rng.choice(["","0","10","01","a,b","\"","a\tb","a\nb"]) for _ in header])
            expected.append(dict(zip(header,grid[-1])))
        data.append(table(str(i),encode(grid),"json"))
    want=list(dict.fromkeys(tuple(row.get(k,"") for k in cols) for row in expected))
    got=request(dict(tables=data,dedup=True,limit=100))
    assert got["columns"]==cols and [tuple(row) for row in got["items"]]==want
with tempfile.TemporaryDirectory() as directory:
    folder=Path(directory)
    files=[folder/"甲.csv",folder/"乙.tsv",folder/"丙.ndjson",folder/"丁.json"]
    for dest,text in zip(files,[a["text"],b["text"],c["text"],'[{"ID":"05","額":"15"}]']):
        dest.write_bytes(text.encode())
    out=call(flag,"--files","--dedup","--source-column","來源","--to","tsv",*files)
    rows=list(csv.reader(io.StringIO(out),delimiter="\t"))
    assert rows[0]==result["columns"] and rows[-1]==["丁.json","05","15","",""]
    assert [r[1:] for r in rows[1:-1]]==[r[1:] for r in result["items"]]
    assert not call(flag,"--files","--mode","strict",*files,ok=False)
    assert files[0].read_bytes()==a["text"].encode()
    for i,p in enumerate(files[:2]):
        p.write_text("ID\n"+"\n".join(f"{x:06}" for x in range(i*30000,(i+1)*30000)))
    assert len(call(flag,"--files",*files[:2]).splitlines())==60001
print("35 組亂序表格與獨立比對、檔案模式 60,000 列、失敗不輸出及來源保留通過")

for query in ["多表彙整","Append Tables","テーブルの追加","표 이어 붙이기","app:office.table-stack"]:
    found=json.loads(call("--find-tools",query,"--json","--limit","1"))
    assert found["matches"][0]["tool"]["name"]==tool,query
args=dict(request=encode(req))
action=dict(name=tool,arguments=args)
assert json.loads(call("--local-tool",tool,data=encode(args)))==result
for perm in ["--allow","--deny"]:
    msg=dict(jsonrpc="2.0",id=1,method="tools/call",params=action)
    reply=json.loads(call("--local-tool","--analysis-request",perm,tool,data=encode(msg)))["result"]
    if perm=="--allow":
        assert reply["structuredContent"]==result
    else:
        assert reply["isError"] and "structuredContent" not in reply
for mode in [["--allow",tool],["--allow",tool,"--defer-tools"],["--desktop-agent"]]:
    params=dict(name="agenticos.call",arguments=action) if "--defer-tools" in mode else action
    wire=[dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
          dict(method="notifications/initialized"),dict(method="tools/call",id=2,params=params)]
    reply=call("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"]==result
flow=dict(calls=[action,dict(name="table_tools",arguments={"from":"csv","to":"tsv","action":"convert","text":{"from":0,"pointer":"/text"}})],
          outputs={"保留":{"from":0,"pointer":"/summary/kept"},"清單":{"from":1,"pointer":"/text"}})
reply=json.loads(call("--local-tool","--calculate-flow",data=encode(flow)))
assert reply["result"]["保留"]==4 and reply["result"]["清單"].startswith("來源\tID\t額"),reply
prompt=json.loads(call("--local-tool","--run-prompt","stack-tables","-","--allow",tool,data=encode(args)))
assert prompt["results"][0]["result"]==result
print("四語搜尋、桌面工具授權、MCP、按需工具、桌面 Agent、跨工具串接與工作範本通過")
