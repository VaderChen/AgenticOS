"""驗證多來源彙整的型別、範圍、查詢邊界及 MCP 路徑。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

binary = sys.argv[1]


def command(args, text="", ok=True):
    result = subprocess.run([binary, *args], input=text, capture_output=True, text=True, timeout=15)
    if not ok:
        assert result.returncode and not result.stdout, result
        return
    assert result.returncode == 0, result.stderr
    return result.stdout


def collect(*items):
    return dict(op="collect", items=list(items))


def transform(text, items, ok=True):
    return command(["--transform", json.dumps([collect(*items)])], text, ok)


a = dict(pointer="/a~1b")
b = dict(pointer="/raw", json_pointer="/~0/1")
text = r'{"a/b":900719925474099312345,"raw":"{\"~\":[1,\"007\"]}","v":false,"n":null}'
assert transform(text, [b, a, dict(pointer="/v"), dict(pointer="/n"), a]).strip() == (
    '["007",900719925474099312345,false,null,900719925474099312345]')
assert json.loads(transform(text, [dict(a,name='甲"'),dict(b,name="乙")])) == {'甲"':900719925474099312345,"乙":"007"}
for items in ([], [a]*17, [a,dict(b,name="x")], [dict(a,name="x"),dict(b,name="x")],
              [dict(a,name=" ")], [dict(a,call_id="foreign")], [dict(a,json_pointer="")],
              [dict(b,json_pointer="/none")], [dict(a,resolved="bad")], [dict(pointer="/missing")]):
    transform(text,items,False)
transform('{"a/b":1,"a/b":2}', [a],False)
transform('{"raw":"not json"}', [b],False)
assert len(json.loads(transform("1",[dict(pointer="")]*16))) == 16
assert len(transform(json.dumps("x"*262140),[dict(pointer="")]).strip()) == 262144
transform(json.dumps("x"*262141),[dict(pointer="")],False)


def mcp(deferred, params, ok=True):
    calls = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),dict(id=2,method="tools/list"),
             dict(id=3,method="tools/call",params=params)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in calls)
    out = command(["--mcp","--allow","regex_test,data_pipeline"] + (["--defer-tools"] if deferred else []),wire)
    results = {msg["id"]:msg for msg in map(json.loads,out.splitlines())}
    if deferred:
        spec = next(t for t in results[2]["result"]["tools"] if t["name"]=="agenticos.call")
        assert "collect" in spec["inputSchema"]["properties"]["steps"]["items"]["properties"]["op"]["enum"]
    if not ok:
        assert "error" in results[3] or results[3]["result"]["isError"]
        return
    assert not results[3]["result"]["isError"],results[3]
    return json.loads(results[3]["result"]["structuredContent"]["text"])


assert mcp(False,dict(name="data_pipeline",arguments=dict(text=text,steps=json.dumps([collect(a,b)])))) == [900719925474099312345,"007"]
args = dict(name="regex_test",arguments=dict(request=json.dumps(dict(text="a=10 b=20",pattern=r"\d+",records=True))),
            steps=[collect(dict(pointer="/records/1/$0"),dict(pointer="/count"))])
assert mcp(True,dict(name="agenticos.call",arguments=args)) == ["20",2]
# 不同工具版本的欄位可各自指定備選路徑，不改動來源。
choice=dict(name="key",pointers=["/id","/device_id"],skip_empty=True,default_json='"unknown"')
rows=[dict(id=None,device_id="A"),dict(id="A"),dict(id="",device_id=False),dict(id=0),{}]
def process(op, **options):
    steps=[dict(op=op,fields=[choice],**options)]
    return mcp(False,dict(name="data_pipeline",arguments=dict(text=json.dumps(rows),steps=json.dumps(steps))))
assert process("project")==[dict(key=v) for v in ["A","A",False,0,"unknown"]]
assert process("dedup")==[rows[i] for i in [0,2,3,4]]
assert process("group_count")==[dict(key=v,count=n) for v,n in [("A",2),(False,1),(0,1),("unknown",1)]]
args["steps"]=[collect(dict(pointers=["/absent","/count"]),dict(pointers=["/no"],default_json="false"))]
assert mcp(True,dict(name="agenticos.call",arguments=args))==[2,False]
for bad in [dict(choice,pointer="/id"),dict(choice,pointers=[]),dict(choice,pointers=[""]*17),
            dict(choice,default_json="bad"),dict(choice,extra=True),dict(choice,pointers=["/id","/~bad"])]:
    transform(text,[bad],False)
transform('{"id":null,"id":2}',[choice],False)
assert transform(text,[dict(pointers=["/n","/a~1b"])]).strip()=="[900719925474099312345]"
args["steps"] = [collect(dict(call_id="private",pointer=""))]
mcp(True,dict(name="agenticos.call",arguments=args),False)
print("CLI、直接及延後 MCP、輸出界限與型別保留通過")


def sample(ref, usage, thread="local", tool="sample", code=0):
    stdout = json.dumps(dict(usage=usage, label=ref))
    return dict(Thread=thread,Run="snap",Call=ref,Name=tool,Arguments="cli {}",
                Result=json.dumps(dict(stdout=stdout,exit_code=code)))


with TemporaryDirectory() as root:
    path = Path(root)/"desktop.json"
    path.write_text(json.dumps(dict(Current="local",Threads=[dict(ID="local"),dict(ID="other")],
        Observations=[sample("a",17),sample("b",90),sample("c",40),sample("foreign",10,thread="other"),
                      sample("private",12,tool="vault_check"),sample("failed",13,code=1)])))
    original = path.read_bytes()
    def history(*steps,ok=True):
        return command(["--tool-log","--data-dir",root,"--result","history:snap:a","--transform",json.dumps(steps)],ok=ok)
    item = dict(pointer="/stdout",json_pointer="")
    def other(ref):
        return dict(item,call_id="history:snap:"+ref)
    items = collect(item,other("b"),other("c"))
    assert json.loads(history(items,dict(op="rank",pointer="/usage",limit=2))) == [
        dict(label="b",usage=90),dict(label="c",usage=40)]
    candidate=dict(pointers=["/data","/stdout"],json_pointer="/usage",default_json='"{}"')
    assert json.loads(history(collect(candidate,dict(candidate,call_id="history:snap:b"))))==[17,90]
    for ref in ["foreign","private","failed","missing"]:
        history(collect(dict(candidate,call_id="history:snap:"+ref)),ok=False)
        history(collect(item,other("b"),other(ref)),ok=False)
    assert original == path.read_bytes()
    print("三份歷史結果排名、跨對話隔離、失敗與私密紀錄拒絕、原始資料不變通過")
