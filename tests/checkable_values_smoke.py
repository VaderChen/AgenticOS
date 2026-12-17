"""用相同輸入比對預檢與本機執行，預檢不得傳回私人文字或計算結果。"""
import json
import subprocess
import sys

secret = "do-not-echo-98172"
obj = json.dumps({"k": secret})
rows = json.dumps([{"k": 3, "g": "a"}, {"k": 2, "g": "b"}])
rank = {"text": rows, "from": "array", "rows_pointer": "", "pointer": "/k", "order": "asc", "limit": "1"}
cases = [
    ("calculate", dict(expression="(2+3)*4"), dict(expression="1/0")),
    ("calculate_integer", dict(expression="7+1", bits="16", base="10", signed="true"), dict(expression="1/0")),
    ("estimate_transfer", dict(a="1",unit_a="GB",b="8",unit_b="Mbps",percent="80"), dict(percent="101")),
    ("convert_all_units", {"from":"km","value":"2"}, dict(value="abc")),
    ("data_checksums", {"from":"utf8","text":secret,"expected":"00000000"}, dict(expected="xyz")),
    ("data_codec", {"from":"hex","to":"utf8","text":"4142"}, dict(text="ff")),
    ("json_rank", rank, dict(text="[1")),
    ("json_rank_grouped", dict(rank, group_pointer="/g"), dict(text=secret)),
    ("json_pointer", dict(text=obj,pointer="/k"), dict(pointer="/no")),
    ("json_pointer_page", dict(text=obj,pointer="/k",page="1"), dict(page="abc")),
    ("json_find_key", dict(text=obj,key="k"), dict(text=secret)),
    ("json_keys", dict(text=obj,pointer=""), dict(text=secret)),
    ("json_set", dict(text="[1]",right="[2]",mode="union"), dict(right="{}")),
    ("json_zip", dict(text="[1]",right="[2]"), dict(right=secret)),
    ("json_concat", dict(text="[1]",right="[2]"), dict(right=secret)),
    ("json_merge", dict(text=obj,patch="{}"), dict(patch=secret)),
    ("json_apply", dict(text=obj,patch='[{"op":"remove","path":"/k"}]'), dict(patch="{}")),
    ("json_patch", dict(before=obj,after="{}"), dict(after=secret)),
]

def run(*args, data="", valid=True):
    p = subprocess.run([sys.argv[1], *args], input=data, text=True, capture_output=True, timeout=15)
    assert (p.returncode == 0 if valid else p.returncode > 0), (args[1], p.returncode, p.stderr[:180])
    return p.stdout

flags = ["--allow", ",".join(name for name, _, _ in cases)]
plans = []
for i in range(0,len(cases),8):
    calls = []
    for name, args, bad in cases[i:i+8]:
        for valid, values in [(True,args), (False,dict(args,**bad))]:
            run("--local-tool", name, json.dumps(values), valid=valid)
            calls.append(dict(name=name, arguments=values))
    plan = dict(calls=calls, check_values=True)
    report = run("--local-tool","--check-batch",*flags,data=json.dumps(plan))
    assert secret not in report
    result = json.loads(report)
    assert not result["dispatched"]
    for j,row in enumerate(result["results"]):
        assert row.get("value_check") == dict(status="invalid_input" if j%2 else "valid"), row
    plans.append((plan,result))

for extra in [[], ["--defer-tools"], ["--parallel-queries"], ["--parallel-queries","--defer-tools"]]:
    msgs = [dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized")]
    msgs.extend(dict(method="agenticos/checkTools",id=i,params=p) for i,(p,_) in enumerate(plans,2))
    wire = "".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in msgs)
    output = run("--mcp",*flags,*extra,data=wire)
    assert secret not in output
    received = {v["id"]:v["result"] for v in map(json.loads, output.splitlines())}
    for i,(_,expected) in enumerate(plans,2):
        assert received[i] == expected, (extra, i)
print(len(cases),"個工具的有效、無效輸入及四種 MCP 預檢與實際執行一致")
