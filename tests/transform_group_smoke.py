"""以 CLI、MCP 及延遲調用核對多欄計數。"""
import json
import subprocess
import sys

binary = sys.argv[1]
fields = [dict(name="name", pointer="/a~1b"), dict(name="code", pointer="/code")]
group = dict(op="group_count", fields=fields)
rank = dict(op="rank", pointer="/count", limit=2)
rows = [r'{"a/b":"甲","code":null}', r'{"a/b":"乙","code":9007199254740993}',
        r'{"a/b":"\u4e59","code":9007199254740993}', r'{"a/b":"甲","code":"null"}']
expected = [{"name":"甲","code":None,"count":1},{"name":"乙","code":9007199254740993,"count":2},
            {"name":"甲","code":"null","count":1}]


def run(text, *steps, ok=True):
    result = subprocess.run([binary,"--transform",json.dumps(steps)], input=text,
                            capture_output=True, text=True, timeout=10)
    assert (result.returncode == 0) == ok, result.stderr
    if ok:
        return json.loads(result.stdout)
    assert not result.stdout


data = "["+",".join(rows)+"]"
assert run(data, group) == expected
lines = '\n\n'.join('{"items":['+r+']}' for r in rows)
assert run(lines, dict(group, rows_pointer="/items", **{"from":"jsonl"}),rank) == [expected[1],expected[0]]
scalar = dict(group, fields=[dict(name="v",pointer="")])
assert run('[]', scalar) == []
assert run('[1,1.0,1e0,"1",true,"true",null,"null"]', scalar) == [
    {"v":v,"count":1} for v in [1,1,1,"1",True,"true",None,"null"]]
assert run('['+'0,'*131070+'0]',scalar) == [{"v":0,"count":131071}]
for bad in ['[{}]','[[]]']:
    run(bad, scalar, ok=False)
for bad in ['[{}]',r'[{"a/b":1,"a\u002fb":1,"code":null}]']:
    run(bad, group, ok=False)
for invalid in [[],[dict(name="count",pointer="")],fields*2]:
    run(data,dict(group, fields=invalid),ok=False)
run(json.dumps(list(range(15000))),scalar,ok=False)


def mcp(deferred, params):
    messages = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),dict(id=2,method="tools/list"),
                dict(id=3,method="tools/call",params=params)]
    out = subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"] +
        (["--defer-tools"] if deferred else []), text=True,timeout=15,
        input="".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in messages))
    replies = {r["id"]:r["result"] for r in map(json.loads,out.splitlines())}
    if deferred:
        schema = next(t for t in replies[2]["tools"] if t["name"]=="agenticos.call")["inputSchema"]
        ops = schema["properties"]["steps"]["items"]["properties"]["op"]["enum"]
        assert {"group_count","dedup","regex_records","json_find_key"} <= set(ops)
    assert not replies[3]["isError"], replies[3]
    return json.loads(replies[3]["structuredContent"]["text"])


raw = "id=A id=B id=B"
pattern = "id=(?P<key>[AB])"
steps = [dict(op="regex_records",pattern=pattern),
         dict(group,fields=[dict(name="id",pointer="/key")]),rank]
target = [{"id":"B","count":2},{"id":"A","count":1}]
assert mcp(False,dict(name="data_pipeline",arguments=dict(text=raw,steps=json.dumps(steps)))) == target
call = dict(name="regex_test",arguments=dict(request=json.dumps(dict(text=raw,pattern=pattern,records=True))),
            steps=[dict(steps[1],rows_pointer="/records"),rank])
assert mcp(True,dict(name="agenticos.call",arguments=call)) == target
details = dict(group, include_rows=True)
members = [dict(e, rows=[json.loads(rows[i]) for i in indexes])
           for e, indexes in zip(expected, [[0], [1, 2], [3]])]
assert run(data,details) == members
assert run(lines,dict(details,rows_pointer="/items",**{"from":"jsonl"}),rank) == [members[1],members[0]]
assert run("[]",details) == []
assert run("[1,2,1]",dict(scalar,include_rows=True))[0] == {"v":1,"count":2,"rows":[1,1]}
reserved = dict(group,fields=[dict(name="rows",pointer="")])
assert run("[1]",reserved) == [{"rows":1,"count":1}]
run("[1]",dict(reserved,include_rows=True),ok=False)
run("[1]",dict(scalar,include_rows="true"),ok=False)
run('['+'0,'*131070+'0]',dict(scalar,include_rows=True),ok=False)
assert mcp(False,dict(name="data_pipeline",arguments=dict(text=data,steps=json.dumps([details])))) == members
nested = dict(call,steps=[dict(call["steps"][0],include_rows=True),rank])
assert mcp(True,dict(name="agenticos.call",arguments=nested)) == [
    dict(e,rows=[{"key":e["id"]}]*e["count"]) for e in target]
print("多欄分組、巢狀 JSONL、大數值、型別、邊界及兩種 MCP 調用通過")

dedup = dict(op="dedup", fields=fields)
assert run(data,dedup) == [json.loads(rows[i]) for i in [0,1,3]]
events = [{"id":1,"status":"old"},{"id":"1"},{"id":2},{"id":1,"status":"new"}]
last = dict(op="dedup",fields=[dict(name="count",pointer="/id")],keep="last")
assert run(json.dumps(events),last) == events[1:]
nested = "\n".join(json.dumps({"rows":chunk}) for chunk in [events[:2], events[2:]])
assert run(nested,dict(last,rows_pointer="/rows",**{"from":"jsonl"})) == events[1:]
assert run('[1,1.0,1e0,1,null,null,"null"]',dict(scalar,op="dedup")) == [1,1,1,None,"null"]
assert run("[]",dedup) == []
run(data,dict(dedup,keep="latest"),ok=False)
for invalid in ['[{}]', '[{"id":{}}]', '[{"id":0,"id":1}]']:
    run(invalid,last,ok=False)
assert mcp(False,dict(name="data_pipeline",arguments=dict(text=json.dumps(events),steps=json.dumps([last])))) == events[1:]
call["steps"] = [dict(call["steps"][0],op="dedup",keep="last")]
assert mcp(True,dict(name="agenticos.call",arguments=call)) == [{"key":"A"},{"key":"B"}]
print("多欄去重、保留原列、JSONL 順序及兩種 MCP 調用通過")

distinct = dict(group, fields=[dict(name="team", pointer="/team")], distinct_pointer="/user")
users = ['"甲"',r'"\u7532"', 'null','null','"null"','1','1.0','"1"','9007199254740992','9007199254740993']
records = ['{"team":"A","user":'+u+'}' for u in users]+['{"team":"B","user":"甲"}']
payload = '['+','.join(records)+']'
totals = [dict(team="A",count=10,distinct_count=8),dict(team="B",count=1,distinct_count=1)]
assert run(payload,distinct)==totals
assert run('\n'.join(records),dict(distinct,**{"from":"jsonl"}))==totals
assert run(payload,dict(distinct,include_rows=True))[0]==dict(totals[0],rows=json.loads(payload)[:-1])
assert run('[1,1,2]',dict(scalar,distinct_pointer=""))[0]==dict(v=1,count=2,distinct_count=1)
for bad in ['[{"team":0}]','[{"team":0,"user":[]}]','[{"team":0,"user":1,"user":1}]']:
    run(bad,distinct,ok=False)
run(payload,dict(distinct,fields=[dict(name="distinct_count",pointer="/team")]),ok=False)
run('[]',dict(distinct,distinct_pointer="bad"),ok=False)
assert mcp(False,dict(name="data_pipeline",arguments=dict(text=payload,steps=json.dumps([distinct]))))==totals
call["steps"]=[dict(steps[1],rows_pointer="/records",distinct_pointer="/key"),rank]
assert mcp(True,dict(name="agenticos.call",arguments=call))==[dict(row,distinct_count=1) for row in target]
print("組內不重複值、明細、精度、空值與 MCP 回傳通過")

stats = dict(distinct, stats_pointer="/sample/ms")
samples = [dict(team=team,user=user,sample=dict(ms=value)) for team,user,value in [
    ("A",1,10),("B",1,2.5),("A",1,14),("A",2,None),("B",2,"3"),("C",3,False)]]
text = json.dumps(samples)
empty = dict(count=0, non_numeric=1, min=None, max=None, mean=None)
summary = [
    dict(team="A",count=3,distinct_count=2,stats=dict(count=2,non_numeric=1,min=10,max=14,mean=12)),
    dict(team="B",count=2,distinct_count=2,stats=dict(count=1,non_numeric=1,min=2.5,max=2.5,mean=2.5)),
    dict(team="C",count=1,distinct_count=1,stats=empty)]
assert run(text,stats)==summary
assert run("[]",stats)==[]
assert run(text,dict(stats,include_rows=True))==[
    dict(item,rows=[s for s in samples if s["team"]==item["team"]]) for item in summary]
assert run("\n".join(map(json.dumps,samples)),dict(stats,**{"from":"jsonl"}))==summary
assert run(json.dumps(samples[:-1]),stats,dict(rank,pointer="/stats/mean",limit=1))==summary[:1]
for bad in ["{}",'{"ms":1,"ms":2}','{"ms":9007199254740993}','{"ms":18446744073709551616}']:
    run('[{"team":0,"user":1,"sample":'+bad+'}]',stats,ok=False)
run(json.dumps(list(range(3500))),dict(scalar,stats_pointer=""),ok=False)
assert mcp(False,dict(name="data_pipeline",arguments=dict(text=text,steps=json.dumps([stats]))))==summary
call["steps"]=[dict(steps[1],rows_pointer="/records",stats_pointer="/key"),rank]
assert mcp(True,dict(name="agenticos.call",arguments=call))==[
    dict(row,stats=dict(empty,non_numeric=row["count"])) for row in target]
print("分組數值統計、混合型別、組內去重、排序與 MCP 回傳通過")
for query in ["JSON 分組平均值","average by group JSON","JSON グループ別平均","JSON 그룹별 평균"]:
    found = json.loads(subprocess.check_output([binary,"--find-tools",query,"--limit","1","--json"]))
    assert found["matches"][0]["tool"]["name"]=="data_pipeline", query
print("四語分組平均值工具探索通過")
