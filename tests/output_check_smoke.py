"""核對桌面、CLI、MCP 與範本共用的輸出檢查，包含大小、精度與資料保密。"""
import json
import subprocess
import sys

binary = sys.argv[1]
secret = "不可回傳的內容"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=20)
    assert secret not in proc.stdout + proc.stderr
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    return proc.stdout


def check(schema, value, valid=True):
    raw = encode(dict(schema=schema, value=value))
    report = json.loads(run("--output-check", "-", data=raw))
    assert report["valid"] is valid and (report["count"] == 0) == valid, report
    return report


schema = dict(type="object", properties={"清/單~": dict(type="array", minItems=1, items=dict(
    type="object", required=["數量"], properties={"數量": dict(type="integer", minimum=1)}))},
    required=["清/單~"], additionalProperties=False)
value = {"清/單~": [{"數量": 2}, {}, {"數量": 0}], secret: secret}
expected = check(schema, value, False)
assert expected["count"] == 3
assert {(i["pointer"], i["keyword"]) for i in expected["issues"]} == {
    ("", "additionalProperties"), ("/清~1單~0/1/數量", "required"), ("/清~1單~0/2/數量", "minimum")}
check(schema, {"清/單~": [{"數量": 2}]})
check(True, None)
check(False, 0, False)
check(dict(type=["null", "integer"]), None)
check(dict(type="integer"), True, False)
check(dict(minLength=2, maxLength=2), "🚀好")
check(dict(minProperties=1, maxProperties=2, additionalProperties=dict(type="number")), {"x": False}, False)
check(dict(enum=[{"a": [1, 2], "b": None}]), {"b": None, "a": [1.0, 2.0]})
check(dict(const=9007199254740992.0), 9007199254740993, False)
check(dict(exclusiveMinimum=9007199254740992.0), 9007199254740993)
check(dict(exclusiveMaximum=-1.0), -1, False)
check(dict(allOf=[{"not": {"const": 0}}, dict(anyOf=[False, {"type": "number"}])]), -1)
check(dict(oneOf=[dict(type="integer"), dict(type="number")]), 1, False)
check(dict(minimum=-2, maximum=0), -1.5)
check(dict(const=18446744073709551615), 18446744073709551615)
check(dict(const=0), -0.0)
assert check(dict(required=["字"*90]), {}, False)["issues"][0]["pointer"] is None
many = check(dict(items=False), [None]*40, False)
assert many["count"] == 40 and len(many["issues"]) == 32 and many["truncated"]
nested = True
for i in range(19):
    nested = {"items": nested}
check(nested, [])
for bad in [dict(items=nested), {"$ref": secret}, dict(anyOf=[True, dict(pattern=secret)]),
            {"type": ["number", "number"]}, dict(minItems=-1), dict(required=[1]), dict(allOf=[]),
            dict(properties={"x": 4}), None, dict(oneOf=[])]:
    run("--output-check", data=encode(dict(schema=bad, value=secret)), fail=True)
for raw in ['{"schema":true,"value":{"k":1,"\\u006b":2}}',
            '{"schema":true,"value":18446744073709552000}',
            '{"schema":{"const":9007199254740993.0},"value":null}',
            '{"schema":true,"value":42,"extra":true}',
            encode(dict(schema=dict(items=dict(enum=list(range(600)))), value=[-1]*500)),
            '{"schema":true,"value":null}' + ' '*65536]:
    run("--output-check", data=raw, fail=True)
print("規格、型別、長整數、指標跳脫、重複鍵、工作量與容量限制通過")

args = dict(request=encode(dict(schema=schema, value=value)))
job = dict(name="output_check", arguments=args)
local = ["--local-tool"]
assert "cli.output_check" in run("--find-tools", "app:development.output-check")
assert json.loads(run(*local, "output_check", data=encode(args))) == expected
assert json.loads(run(*local, "--run-prompt", "output-review", "-", data=encode(args)))["results"][0]["result"] == expected
run(*local, "output_check", "--deny", "output_check", data=encode(args), fail=True)
rpc = dict(jsonrpc="2.0", id=2, method="tools/call", params=job)
assert json.loads(run(*local, "--analysis-request", data=encode(rpc)))["result"]["structuredContent"] == expected
for extra in [[], ["--defer-tools"]]:
    target = dict(name="agenticos.call", arguments=job) if extra else job
    msgs = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(rpc, params=target),
            dict(method="agenticos/checkTools", id=3, params=dict(check_values=True, calls=[
                dict(job, expect=[dict(pointer="/valid", equals=False), dict(pointer="/issues",
                     schema=dict(type="array", minItems=3, items=dict(required=["keyword", "pointer"])))])])),
            dict(method="prompts/list", id=4, params={})]
    data = "".join(encode(dict(m, jsonrpc="2.0"))+"\n" for m in msgs)
    raw = run("--mcp", "--allow", "output_check", *extra, data=data)
    replies = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
    assert replies[2]["structuredContent"] == expected and replies[3]["value_summary"]["all_valid"]
    assert [p["name"] for p in replies[4]["prompts"]] == ["output-review"]
print("桌面訊息、CLI、唯讀範本、允許與拒絕、一般與按需 MCP 一致性通過")

# 樣本與待測資料獨立，輸出不回傳樣本值。待測值不參與型別與必填欄位推導。
samples = encode({"id":1,"備註":secret,"items":[{"id":2}]})+"\r\n \n"+encode({"id":2,"items":[]})
candidate = dict(id="3", items=[{}], other=secret)
sample_request = dict(examples_jsonl=samples,value=candidate)
draft = json.loads(run("--json-tools","infer-schema-jsonl",data=samples))
audit = check(draft,candidate,False)
assert audit["count"] == 2 and {e["pointer"] for e in audit["issues"]} == {"/id","/items/0/id"}
expected = dict(audit,example_count=2,inferred_schema=draft)
assert json.loads(run("--output-check","-",data=encode(sample_request))) == expected
assert json.loads(run("--output-check","-",data=encode(dict(sample_request,value=dict(id=3,items=[])))))["valid"]
assert json.loads(run("--output-check","-",data=encode(dict(examples_jsonl="null\ntrue",value=None))))["valid"]
for invalid in [dict(sample_request,schema=True),dict(examples_jsonl="\n",value=1),
                dict(examples_jsonl=[1],value=2),dict(examples_jsonl='{"a":1,"a":2}',value=1),
                dict(examples_jsonl=encode({str(i):0 for i in range(1500)}),value={}),
                dict(examples_jsonl="["*20+"0"+"]"*20,value=0)]:
    run("--output-check","-",data=encode(invalid),fail=True)
args = dict(request=encode(sample_request))
job = dict(name="output_check",arguments=args)
assert json.loads(run(*local,"--run-prompt","output-review","-",data=encode(args)))["results"][0]["result"]==expected
assert json.loads(run(*local,"--analysis-request",data=encode(dict(rpc,params=job))))["result"]["structuredContent"]==expected
for extra in [[],["--defer-tools"]]:
    target = dict(name="agenticos.call",arguments=job) if extra else job
    messages = msgs[:2]+[dict(rpc,params=target)]
    wire = "".join(encode(dict(m,jsonrpc="2.0"))+"\n" for m in messages)
    answer = json.loads(run("--mcp","--allow","output_check",*extra,data=wire).splitlines()[-1])
    assert answer["result"]["structuredContent"] == expected,answer
flow = dict(calls=[job],outputs={"draft":{"from":0,"pointer":"/inferred_schema"}})
assert json.loads(run(*local,"--calculate-flow",data=encode(flow)))["result"]==dict(draft=draft)
print("獨立樣本推導、輸出驗證、欄位保密、草稿擷取與各入口一致性通過")
