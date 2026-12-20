"""用獨立的 CSV 讀寫器驗證欄位遮蔽與工具管線，並確認本機標準輸入不隨結果傳出。"""
import csv
import io
import json
import random
import subprocess
import sys
import tempfile
from pathlib import Path

binary = sys.argv[1]


def dump(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    result = subprocess.run([binary, *args], input=data.encode(), capture_output=True, timeout=40)
    assert fail == bool(result.returncode), (args, result.stderr[:250])
    if fail:
        if "--calculate-flow" not in args:
            assert not result.stdout
        assert "隱私測試" not in result.stderr.decode()
    return result.stdout.decode()


def mask(request):
    return json.loads(run("--table-mask", "-", data=dump(request)))


def rule(name, action):
    return dict(name=name, action=action)


source = '客戶,分機,備註,費用,電話\r\n私有名字97A,007,"隱私測試,一",280,111\r\n小晴,,隱私測試,450,222\r\n私有名字97A,008,"註\n記",120,333'
policy = dict(format="csv", to="csv", columns=[rule("客戶","alias"),rule("費用","keep"),
                                              rule("分機","mask"),rule("備註","drop")])
job = dict(policy, data=source)
actual = mask(job)
expected = "客戶,費用,分機\nID1-001,280,•••\nID1-002,450,\nID1-001,120,•••"
assert actual == dict(rows=3, removed=2, masked=2, aliases=2, guarded=0, fields=["客戶","費用","分機"],
                      text=expected, format="csv")
assert all(secret not in dump(actual) for secret in ("隱私測試","私有名字97A","電話","備註","007"))
template = json.loads(run("--table-mask", "--inspect", "csv", data=source))
assert template == mask(dict(data=source, format="csv", inspect=True))
assert all(col["action"] == "mask" for col in template["columns"])
assert "私有名字97A" not in dump(template)
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)/"policy.json"
    path.write_text(dump(policy))
    assert run("--table-mask","--policy",str(path),data=source) == expected+"\n"
    path.write_text(dump(template))
    assert "私有名字97A" not in run("--table-mask","--policy",str(path),data=source)
    path.write_text(dump(job))
    run("--table-mask","--policy",str(path),data=source,fail=True)
for change in [dict(format="text"),dict(extra="隱私測試"),dict(columns=[]),dict(columns=[rule("客戶","drop")]),
               dict(columns=[rule("費用","keep")]*2),dict(columns=[rule("費用","names")]),
               dict(columns=[rule("未知","keep")]),dict(to="records"),dict(inspect=True),
               dict(data='客戶,客戶\n隱私測試,1'),dict(data='費用,分機\n隱私測試'),dict(data="客戶, 費用\n甲,1"),
               dict(data="客戶,分機,備註,費用\n隱私測試,1,2,3\x00"),dict(data='"隱私測試'),dict(data="x"*65537),
               dict(data='{"a":"隱私測試","a":1}',format="jsonl")]:
    run("--table-mask","-",data=dump(dict(job,**change)),fail=True)
run("--table-mask","-",data=dump(job).replace('"format":','"format":"tsv","format":'),fail=True)
for fmt,data in [('records','[{"客戶":"A","x":"隱私測試","費用":12345678901234567891},{"費用":null,"客戶":"A"}]'),
                 ('jsonl','{"客戶":"A","費用":12345678901234567891}\n{"客戶":"A","x":"隱私測試"}'),
                 ('json','[["費用","客戶"],["12345678901234567891","A"],["","A"]]')]:
    answer = mask(dict(format=fmt,to='tsv',columns=policy["columns"][:2],data=data))
    assert answer["text"] == "客戶\t費用\nID1-001\t12345678901234567891\nID1-001\t"
sensitive = dict(format="csv",columns=[rule("x","keep")],data="x\n=1+2\n +SUM(2)\n-0.40\n@foo\n +12")
assert mask(sensitive)["text"]=="x\n'=1+2\n' +SUM(2)\n-0.40\n'@foo\n +12"
assert mask(sensitive)["guarded"]==3
assert "ID1-001" not in mask(dict(format="csv",columns=[rule("x","alias")],data="x\nID1-001"))["text"]
rng=random.Random(42)
for fmt,sep in [('csv',','),('tsv','\t')]:
    rows=[[rng.choice(['安','晴','', '安 ']),rng.choice(['換\n行','a"b','南,區','\t','１','']),
           '隱私測試'] for _ in range(190)]
    table=io.StringIO()
    csv.writer(table,delimiter=sep).writerows([['姓名','地區','備註']]+rows)
    out=mask(dict(format=fmt,data='\ufeff'+table.getvalue(),columns=[rule('地區','keep'),rule('姓名','alias')],preview=True))
    names={}
    expected_rows=[[region,names.setdefault(name,'ID2-%03d'%(len(names)+1)) if name else ''] for name,region,_ in rows]
    assert list(csv.reader(io.StringIO(out['text'])))[1:]==expected_rows
    assert out["sample"]==expected_rows[:12] and '隱私測試' not in dump(out)
print("五種輸入、欄名驗證、代號、文字前綴、規則檔及 380 列交叉檢查通過",flush=True)

tool="table_mask"
for query in ["欄位遮蔽", "Column Masking", "列のマスキング", "열 마스킹", "app:office.table-mask"]:
    listing=json.loads(run("--find-tools",query,"--json","--limit","1"))
    assert listing["matches"][0]["tool"]["name"]==tool,query
args=dict(request=dump(job))
call=dict(name=tool,arguments=args)
assert json.loads(run("--local-tool",tool,data=dump(args)))==actual
for mode in [["--allow",tool],["--allow",tool,"--defer-tools"],["--desktop-agent"]]:
    params=dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire=[dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
          dict(method="notifications/initialized"),dict(method="tools/list",id=2),
          dict(method="tools/call",id=3,params=params)]
    reply=run("--mcp",*mode,data="".join(dump(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    listing,report=[json.loads(line)["result"] for line in reply.splitlines()[-2:]]
    if mode==["--allow",tool]:
        assert [e['name'] for e in listing['tools']]==[tool]
    assert "隱私測試" not in reply and "私有名字97A" not in reply and report["structuredContent"]==actual
query=dict(header=True,group_by=[1],sum=[2])
steps=[dict(op=tool,policy=policy),dict(op="table_query",query=query,**{"from":"csv","to":"records"})]
totals=run("--transform",dump(steps),"-",data=source)
assert all(word in totals for word in ("ID1-001","400","ID1-002","450"))
assert "隱私測試" not in totals
pipeline=json.loads(run("--local-tool","data_pipeline",data=dump(dict(text=source,steps=dump(steps)))))
assert json.loads(pipeline["text"])==json.loads(totals)
flow=dump(dict(calls=[call,dict(name="table_query",arguments={"from":"csv","to":"records",
    "text":{"from":0,"pointer":"/text"},"query":dump(query)})]))
plan=json.loads(run("--local-tool","--plan-flow",data=flow))
assert plan["completed"]==0 and plan["plan"][1]["depends_on"]==[0]
report=json.loads(run("--local-tool","--calculate-flow",data=flow))
assert "私有名字97A" not in dump(report) and "隱私測試" not in dump(report)
assert json.loads(report["result"]["text"])==json.loads(totals)
print("四語探索、限權與按需 MCP、桌面 Agent、轉換管線、預檢與兩步彙總通過")

# 先解開內層 JSON，再投影欄位。回傳給 Agent 的金額仍為精確字串。
projected = {"from":1, "pointer":"/text", "json_pointer":"", "each":{"代號":"/客戶","合計":"/sum_2"}}
request = dict(json.loads(flow), outputs={"統計":projected})
def execute(spec,fail=False):
    answer = run("--local-tool","--calculate-flow",data=dump(spec),fail=fail)
    assert "私有名字97A" not in answer and "隱私測試" not in answer
    return json.loads(answer)
assert execute(request)["result"]["統計"] == [{"代號":"ID1-001","合計":"400"},{"代號":"ID1-002","合計":"450"}]
embedded = {"from":"inputs","pointer":"/doc","json_pointer":"/x~1y"}
flow = dict(inputs={"doc":dump({"x/y":{"v":[{"value":42},{"value":9}],"omit":"隱私測試"}})},
            calls=[dict(name="json_tools",arguments={"text":dict(embedded,format="json",json_pointer="/x~1y/v",each="/value"),"mode":"compact"})],
            outputs={"first":{"from":0,"pointer":"/text","json_pointer":"/0"}})
assert execute(flow)["result"] == {"first":42}
bound = dict(inputs={"doc":dump({"x/y": source})}, calls=[dict(name=tool,arguments={"request":{
    "json":dict(policy,data=None),"bindings":{"/data":embedded}}})])
assert execute(bound)["result"] == actual
for doc,reason in [('{"x/y":"隱私測試","x/y":3}','invalid_embedded_json'),
                   ('{"x/y":12345678901234567891234}','invalid_embedded_json'),
                   ('{"x/y":1.000000000000000001}','invalid_embedded_json'),
                   ({"x/y":source},'embedded_json_type'),('{"x":"隱私測試"}','missing_reference')]:
    result=execute(dict(bound,inputs={"doc":doc}),fail=True)
    assert result["error"]==reason and not result["ok"] and "result" not in result,result
for invalid in ["~",None,"/~2","/"*33,3]:
    broken=dict(request,outputs={"明細":dict(projected,json_pointer=invalid)})
    run("--local-tool","--plan-flow",data=dump(broken),fail=True)
print("內層 JSON 文字、投影、具名輸出、型別、精度、重複鍵和預檢攔截通過")
