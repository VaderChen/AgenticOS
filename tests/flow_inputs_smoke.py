"""以同一個受限流程驗證範本重跑、型別、規格、參數隔離與各個服務入口。"""
import json
import subprocess
import sys
import tempfile
from copy import deepcopy
from pathlib import Path

binary = sys.argv[1]
secret = "PRIVATE_INPUT_937"
tool = "desktop.calculate_flow"
allow = tool + ",calculate,text_stats,table_compare,table_tools,json_tools,usage_report"


def dump(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    text = data if isinstance(data, str) else dump(data)
    p = subprocess.run([binary, *args], text=True, input=text, capture_output=True, timeout=25)
    assert bool(p.returncode) == fail, (args, p.stderr[:160])
    assert secret not in p.stdout + p.stderr
    return p.stdout


def ref(pointer, origin="inputs", **rest):
    return dict(pointer=pointer, **{"from": origin}, **rest)


def cli(plan, *options, fail=False):
    text = run("--local-tool", "--calculate-flow", *options, data=plan, fail=fail)
    return json.loads(text) if text else {}


def invoke(plan):
    return dict(name=tool, arguments=dict(request=plan if isinstance(plan,str) else dump(plan)))


def view(plan):
    request = dict(jsonrpc="2.0", id=31, method="tools/call", params=invoke(plan))
    return json.loads(run("--local-tool", "--analysis-request", data=request))["result"]


def error(report, reason, index=0):
    assert report["ok"] is False and report["dispatched"] is False
    assert report["failed_index"] == index and report["error"] == reason, report
    assert not {"result", "result_bytes", "profile"} & report.keys()


plan = dict(input_schema={"type": "object", "required": ["算式"], "additionalProperties": False,
                          "properties": {"算式": {"type": "string", "minLength": 1}}},
            calls=[dict(name="calculate", arguments=dict(expression=ref("/算式"))),
                   dict(name="text_stats", arguments=dict(text=ref("/result", 0)))],
            outputs={"答案": ref("/result", 0), "字元數": ref("/characters", 1)},
            output_schema={"type": "object", "required": ["答案", "字元數"]})
job = dict(plan, inputs={"算式": "137*2"})
report = cli(job)
assert report["result"] == {"答案": "274", "字元數": 3}
assert "profile" not in report and cli(dict(job, profile=False)) == report
assert cli(dict(job, profile="true"), fail=True) == {}
error(cli(dict(job, profile=True, output_schema={"type":"array"}), fail=True), "output_schema_mismatch", 1)
assert json.loads(run("--local-tool", tool, data=invoke(job)["arguments"])) == report
assert tool in run("--find-tools", "ids:app:development.flow-studio", "--json")
checked = view(job)
assert checked["structuredContent"] == report and json.loads(checked["content"][0]["text"]) == report["result"]
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "共用流程.json"
    path.write_text(dump(plan))
    options = ["--template", str(path), "--allow", "calculate,text_stats"]
    assert cli(job["inputs"], *options) == report
    assert cli({"算式": "42/2"}, *options)["result"] == {"答案": "21", "字元數": 2}
    assert path.read_text() == dump(plan)
    for bad in ["", "[]", '{"算式":"1","算式":"2"}', '{"算式":18446744073709551616}', '{"算式":"'+secret+"a"*65536+'"}']:
        assert cli(bad, *options, fail=True) == {}
    error(cli(dict(算式="42", calls=[dict(name="host_log_tail")]), *options, fail=True), "input_schema_mismatch")
    error(cli(job["inputs"], *options, "--deny", "text_stats", fail=True), "unavailable", 1)
    for raw in [dump(job), '{"calls":[],"calls":[]}', "a"*65537, "[]"]:
        path.write_text(raw)
        assert cli(job["inputs"], *options, fail=True) == {}
    assert cli(job["inputs"], "--template", directory, fail=True) == {}
    assert cli({}, "--template", fail=True) == {}
    assert cli(dict(job, template=str(path)), fail=True) == {}
print("CLI 範本重跑、欄位覆寫阻擋、重複鍵、數字和容量驗證通過")

for invalid in [{"算式": 4}, {"算式": ""}, {"算式": "1", secret: secret}]:
    failed = dict(plan, inputs=invalid)
    error(cli(failed, fail=True), "input_schema_mismatch")
    answer = view(failed)
    assert answer["isError"]
    error(answer["structuredContent"], "input_schema_mismatch")
assert cli(dict(job, input_schema={"$ref": secret}), fail=True) == {}
assert cli(dict(job, inputs=None), fail=True) == {}
assert cli(dict(job, inputs={secret: "a"*65536}), fail=True) == {}
assert cli(dump(job)[:-1]+',"inputs":{}}', fail=True) == {}
for raw in ["18446744073709551616", "-9223372036854775809", "0.10000000000000000001", "1e-500"]:
    precise = dump(dict(job, input_schema={"type":"object"},inputs={"算式":"1","id":"NUM"})).replace('"NUM"',raw)
    assert cli(precise, fail=True) == {}
    assert view(precise)["isError"]
error(cli(dict(job, outputs={"x": ref("/no", 0)}), fail=True), "missing_output")
assert cli(dict(job, outputs={"x": ref("/算式")}), fail=True) == {}
for origin in ["0", "input", "INPUTS", ["inputs"], {"call_id": secret, "source": "result"}]:
    failed = dict(inputs={"key": secret}, calls=[dict(name="text_stats", arguments={"text": ref("/key", origin)})])
    error(cli(failed, fail=True), "invalid_reference")
error(cli(dict(inputs={}, calls=plan["calls"]), fail=True), "missing_reference")
error(cli(dict(inputs={"算式": []}, calls=plan["calls"]), fail=True), "reference_type")
error(cli(dict(job, calls=plan["calls"]+[dict(name="host_log_tail", arguments={"path": secret})]),
          "--allow", "calculate,text_stats", fail=True), "unavailable", 2)
assert not cli(dict(inputs={"a": 0}, calls=[dict(name="text_stats", arguments={})]),
               "--allow", "text_stats", fail=True)["ok"]
print("輸入規格、錯誤不洩漏資料、來源隔離、輸出限制與權限通過")

# 將外部陣列投影至請求的 null 欄位，檢查大整數、空值與數字型別皆被保留。
rows = [{"項/目": x} for x in [None, False, 9007199254740993, "3", {"from": 5, "pointer": ""}]]
direct = dict(inputs={"a~b": rows}, calls=[dict(name="json_tools", arguments={
    "text": ref("/a~0b", each="/項~1目", format="json"), "mode": "compact"})])
assert json.loads(cli(direct)["result"]["text"]) == [r["項/目"] for r in rows]
assert "9007199254740993" in view(direct)["content"][0]["text"]
for projection in [["/項~1目", "/項~1目"], {"值": "/項~1目"}]:
    direct["calls"][0]["arguments"]["text"]["each"] = projection
    expected = [[r["項/目"]]*2 if isinstance(projection, list) else {"值": r["項/目"]} for r in rows]
    assert json.loads(cli(direct)["result"]["text"]) == expected
calls = [dict(name="table_tools", arguments=dict(action="trim", text=ref("/before"), **{"from":"csv","to":"csv"})),
         dict(name="table_compare", arguments={"request":{"json":{"before":None,"after":None,"keys":None,"limit":1},
             "bindings":{"/before":ref("/text",0),"/after":ref("/after"),"/keys":ref("/keys")}}},
              collect=dict(pointer="/changes",each="/kind",max_pages=3))]
tables = dict(inputs=dict(before="id,qty\n A , 10\nB,90",after="id,qty\nA,12\nC,80",keys=["id"]), calls=calls)
assert cli(tables)["result"] == dict(items=["changed","removed","added"],count=3,pages=3,next_offset=None)
def check_profile(value, counts):
    assert value["completed"] == len(value["profile"]) == len(counts)
    assert [p["calls"] for p in value["profile"]] == counts
    for p in value["profile"]:
        assert set(p) == {"calls","elapsed_us"} and type(p["elapsed_us"]) is int and p["elapsed_us"] >= 0


check_profile(cli(dict(tables,profile=True)), [1,3])
check_profile(view(dict(job,profile=True))["structuredContent"], [1,1])
tokens = dict(inputs={"rows":[dict(inCount=10,outCount=3),dict(inCount=20,outCount=4)]}, calls=[
    dict(name="usage_report", arguments={"request":{"json":{"records":None},"bindings":{
        "/records":ref("/rows",each={"input_tokens":"/inCount","output_tokens":"/outCount"})}}})])
assert cli(tokens)["result"]["total_tokens"] == 37
print("外部資料、步驟混合引用、長整數、陣列投影、JSON 綁定與跨頁收集通過")

# 只有請求診斷時傳回停止位置。未通過的步驟不能公開中間結果或效能數字。
assert cli(dict(job, failure_context=True)) == report
assert cli(dict(job, failure_context=1), fail=True) == {}
limited = dict(tables, calls=[calls[0],dict(calls[1],collect=dict(calls[1]["collect"],max_pages=2))])
missing = dict(job, calls=[plan["calls"][0],dict(name="text_stats", arguments=dict(text=ref("/missing",0)))])
rejected = dict(job, calls=[plan["calls"][0],dict(plan["calls"][1],expect=[dict(pointer="/characters",equals=0)])])
for case, reason, index, stage, completed, page in [
    (dict(job,calls=plan["calls"]+[dict(name="text_stats",arguments=dict(text=ref("",9)))]),
     "invalid_reference",2,"preflight",0,None),
    (dict(job,inputs={"算式":False}),"input_schema_mismatch",0,"input_schema",0,None),
    (missing,"missing_reference",1,"resolve",1,None),
    (rejected,"expectation_failed",1,"call",1,None),
    (limited,"page_limit",1,"collect",1,2),
    (dict(tables,calls=[calls[0],dict(calls[1],expect=[dict(pointer="/changes/0/kind",equals="changed")])]),
     "expectation_failed",1,"call",1,2),
    (dict(job,outputs={secret:ref("/missing",1)}),"missing_output",1,"select",1,None),
    (dict(job,output_schema={"type":"array"}),"output_schema_mismatch",1,"output_schema",2,None),
]:
    default = cli(case,fail=True)
    assert "stopped" not in default and default == cli(dict(case,failure_context=False),fail=True)
    traced = dict(case,failure_context=True,profile=True)
    answer = cli(traced,fail=True)
    error(answer,reason,index)
    position = dict(stage=stage,completed=completed)
    if page:
        position["page"] = page
    assert answer == dict(default,stopped=position),answer
    assert view(traced)["structuredContent"] == answer
print("預檢、輸入、引用、呼叫、續頁、輸出與最終驗證停止位置通過")

# 標準工具與自訂方法沿用相同的資料和權限，進度從 0 開始，不以資料冒充流程。
method = "agenticos/calculateFlow"
for deferred in [False, True]:
    for deny in [False, True]:
        flags = ["--allow", allow]
        if deny:
            flags.extend(["--deny", "text_stats"])
        if deferred:
            flags.extend(["--defer-tools", "--parallel-queries"])
        params = dict(name="agenticos.call", arguments=invoke(job)) if deferred else invoke(job)
        packets = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
                   dict(method="notifications/initialized"),
                   dict(id=2,method="tools/call",params=params),
                   dict(id=3,method=method,params=dict(job,_meta={"progressToken":"p"})),
                   dict(id=4,method=method,params=tables),
                   dict(id=5,method=method,params=dict(tables,profile=True)),
                   dict(id=8,method="tools/call",params=dict(name="agenticos.call",arguments=invoke(dict(missing,failure_context=True)))
                        if deferred else invoke(dict(missing,failure_context=True))),
                   dict(id=7,method=method,params=dict(missing,failure_context=True)),
                   dict(id=6,method="tools/call",params=dict(name="agenticos.call", arguments=invoke(dict(job,profile=True))) if deferred else invoke(dict(job,profile=True)))]
        raw=run("--mcp",*flags,data="".join(dump(dict(packet,jsonrpc="2.0"))+"\n" for packet in packets))
        rows=[json.loads(line) for line in raw.splitlines()]
        replies={r["id"]:r["result"] for r in rows if "id" in r}
        progress=[r["params"]["progress"] for r in rows if r.get("method")=="notifications/progress"]
        caps=replies[1]["capabilities"]["experimental"][method]["inputs"]
        assert caps["from"]=="inputs" and caps["schemaField"]=="input_schema" and caps["maxBytes"]==65536
        assert replies[4]==cli(tables)
        assert replies[1]["capabilities"]["experimental"][method]["profiling"]["default"] is False
        assert replies[1]["capabilities"]["experimental"][method]["failureContext"]["default"] is False
        assert replies[8]["isError"] and replies[8]["structuredContent"] == replies[7]
        assert replies[7]["stopped"] == (dict(stage="preflight",completed=0) if deny else dict(stage="resolve",completed=1))
        check_profile(replies[5], [1,3])
        assert replies[2]["isError"]==deny and replies[2]["structuredContent"]==replies[3]
        if deny:
            error(replies[3],"unavailable",1)
            error(replies[6]["structuredContent"],"unavailable",1)
            assert not progress
        else:
            assert replies[3]==report and progress==[0,1,2]
            check_profile(replies[6]["structuredContent"], [1,1])
print("標準 MCP、按需工具、流程擴充、預先拒絕、能力公告和進度一致")

lines = [dump(dict(packet,jsonrpc="2.0")) for packet in packets[:2]]
packet = dump(dict(jsonrpc="2.0",id=9,method=method,params=job))
for bad in ['"算式":18446744073709551616', '"算式":"2","算式":"3"']:
    raw = run("--mcp","--allow",allow,data="\n".join(lines+[packet.replace('"算式":"137*2"',bad)])+"\n")
    assert json.loads(raw.splitlines()[-1])["error"]["code"] == -32602
print("流程計時、跨頁呼叫次數、擴充方法重複欄位與數字精度驗證通過")

# 專用入口一律只規劃，連範本顯式要求執行也不能改變模式。
plan_method = "agenticos/planFlow"
static_job = dict(plan, inputs={"算式":secret}, plan_only=False, profile=True)
expected_plan = cli(dict(static_job, plan_only=True))
assert expected_plan["completed"] == 0 and expected_plan["planned"] == 2
assert expected_plan["plan"][1]["depends_on"] == [0]
assert expected_plan["plan"][1]["deferred"] == 1
assert not {"result", "result_bytes", "profile"} & expected_plan.keys()
assert json.loads(run("--local-tool","--plan-flow",data=static_job)) == expected_plan
assert json.loads(view(dict(static_job,plan_only=True))["content"][0]["text"]) == expected_plan
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)/"檢查.json"
    path.write_text(dump(dict(plan, plan_only=False, profile=True)))
    args = ["--local-tool","--plan-flow","--template",str(path)]
    assert json.loads(run(*args, data=static_job["inputs"])) == expected_plan
    error(json.loads(run(*args,"--deny","text_stats",data=static_job["inputs"],fail=True)), "unavailable", 1)
    assert path.read_text() == dump(dict(plan, plan_only=False, profile=True))
packet = dump(dict(jsonrpc="2.0", id=9, method=plan_method, params=static_job))
assert json.loads(run("--local-tool","--analysis-request",data=packet))["result"] == expected_plan
run("--local-tool","--analysis-request","--deny",tool,data=packet,fail=True)
for bad in ['"算式":18446744073709551616','"算式":"2","算式":"3"']:
    invalid = packet.replace('"算式":"'+secret+'"',bad)
    run("--local-tool","--analysis-request",data=invalid,fail=True)
    raw=run("--mcp",data="\n".join(lines+[invalid])+"\n")
    assert json.loads(raw.splitlines()[-1])["error"]["code"] == -32602
for extra in [[], ["--allow",allow,"--defer-tools","--parallel-queries"]]:
    wire=lines+[packet, dump(dict(jsonrpc="2.0",id=10,method="tools/call",params=dict(invoke(job),plan_only=True))),
                dump(dict(jsonrpc="2.0",id=11,method=method,params=job,plan_only=True))]
    replies={r["id"]:r for r in map(json.loads,run("--mcp",*extra,data="\n".join(wire)+"\n").splitlines())}
    assert replies[1]["result"]["capabilities"]["experimental"][plan_method]["executes"] is False
    assert replies[9]["result"]==expected_plan
    assert all(replies[k]["error"]["code"]==-32602 for k in (10,11))
print("CLI 與 MCP 專用預檢入口、範本模式隔離、錯放旗標及工作台權限通過")

# 批次可直接套用單筆範本，參數、步驟及輸出規格都以單筆為單位。
batch_spec = {"pointer": "/資料~1列", "id": "/名稱"}
batch_template = dict(plan, batch=batch_spec, input_schema=dict(plan["input_schema"], additionalProperties=True))
data = {"資料/列": [{"名稱":"北區","算式":"5*9"},{"名稱":"南區","算式":"8*13"}]}
batch = dict(batch_template, inputs=data)
expected = [{"index":0, "id":"北區", "result":{"答案":"45","字元數":2}},
            {"index":1, "id":"南區", "result":{"答案":"104","字元數":3}}]
report = cli(batch)
assert report["result"] == expected and report["completed"] == 4 and report["batch"] == {"rows":2, "completed":2}
assert report == view(batch)["structuredContent"] and json.loads(view(batch)["content"][0]["text"]) == expected
assert cli(dict(batch,batch={"pointer":"/資料~1列"}))["result"] == [dict(index=i,result=r["result"]) for i,r in enumerate(expected)]
planned = cli(dict(batch,plan_only=True))
assert planned["planned"] == planned["max_calls"] == 4 and planned["batch"]["completed"] == 0
assert len(planned["plan"]) == 2 and planned["plan"][1]["depends_on"] == [0] and "result" not in planned
assert all(name not in dump(planned) for name in ("北區","南區","5*9","8*13"))
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "重複工作.json"
    path.write_text(dump(batch_template))
    assert cli(data,"--template",str(path)) == report
    assert json.loads(run("--local-tool","--plan-flow","--template",str(path),data=data)) == planned
    assert path.read_text() == dump(batch_template)
for extra in [[],["--defer-tools","--parallel-queries"]]:
    invocation = dict(name="agenticos.call",arguments=invoke(batch)) if extra else invoke(batch)
    wire = lines + [dump(dict(jsonrpc="2.0", id=9, method=method, params=dict(batch,_meta={"progressToken":"rows"}))),
                    dump(dict(jsonrpc="2.0", id=10, method="tools/call", params=invocation)),
                    dump(dict(jsonrpc="2.0", id=11, method=plan_method, params=batch))]
    packets = list(map(json.loads,run("--mcp","--allow",allow,*extra,data="\n".join(wire)+"\n").splitlines()))
    results = {p["id"]:p["result"] for p in packets if "id" in p}
    assert results[1]["capabilities"]["experimental"][method]["batch"]["maxTotalCalls"] == 16
    assert results[9] == results[10]["structuredContent"] == report and results[11] == planned
    progress = [p["params"] for p in packets if p.get("method") == "notifications/progress"]
    assert [p["progress"] for p in progress] == list(range(9)), progress
    assert all(p["total"] == 8 and p["progressToken"] == "rows" for p in progress)
    assert "北區" not in dump(progress)
print("逐筆範本、具名與匿名結果、標準與延遲 MCP、預檢和整批進度通過")

def batch_fail(rows,code,at,phase="preflight",**updates):
    params = dict(batch, inputs={"資料/列":rows}, profile=True, failure_context=True, **updates)
    bad = cli(params,fail=True)
    assert bad["error"] == code and bad["failed_row"] == at and bad["batch"]["phase"] == phase, bad
    assert bad["batch"]["completed"] == (at if phase=="execute" else 0)
    assert not ({"result","result_bytes","profile","plan"} & bad.keys())
    assert "北區" not in dump(bad) and "plan_only" not in bad
    assert view(params)["structuredContent"] == bad
    return bad

first = data["資料/列"][0]
# 第一筆算式無效，應先指出最後一筆缺欄，不得先執行帶錯的計算。
invalid = {"名稱":secret, "算式":"1/0"}
bad = batch_fail([invalid,{"名稱":"B"}],"input_schema_mismatch",1)
assert bad["stopped"]["stage"] == "input_schema"
bad = batch_fail([first,invalid],"invalid_input",1,"execute")
assert bad["failed_index"] == 0 and bad["stopped"]["stage"] == "call"
batch_fail([first,first],"duplicate_row_id",1)
for name in [" ",1,None,"🚀"*17,"a\nb"]:
    batch_fail([first,dict(first,名稱=name)],"invalid_row_id",1)
batch_fail([first,[]],"invalid_row",1)
bad = batch_fail([first,dict(first,名稱="B",算式="12345")],"output_schema_mismatch",1,"execute",
                 output_schema={"type":"object","properties":{"字元數":{"type":"integer","maximum":3}}})
assert bad["stopped"]["stage"] == "output_schema"
denied = cli(batch,"--deny","text_stats",fail=True)
assert denied["error"]=="unavailable" and denied["batch"]["completed"]==0
for cfg in [None,[],{},dict(pointer="/missing"),dict(pointer="bad"),dict(pointer="/資料~1列",id=None),
            dict(batch_spec,extra=0),dict(batch_spec,id="/~2")]:
    assert cli(dict(batch,batch=cfg),fail=True) == {}
for size in [0,17]:
    assert cli(dict(batch,inputs={"資料/列":[first]*size}),fail=True) == {}
paged = dict(tables,inputs={"items":[tables["inputs"]]*4},batch={"pointer":"/items"},profile=True)
assert cli(dict(paged,plan_only=True))["max_calls"] == 16
full = cli(paged)
assert full["completed"] == 8 and [x["calls"] for x in full["profile"]] == [4,12]
assert all(item["result"]["pages"]==3 for item in full["result"])
assert cli(dict(paged,inputs={"items":[tables["inputs"]]*5}),fail=True)["error"]=="call_limit"
# 每筆結果都合法，組合後仍受共用的回傳容量與中間結果容量限制。
big = dict(batch={"pointer":"/rows"}, inputs={"rows":[{}]*6},
           calls=[dict(name="table_tools",arguments={"action":"trim","from":"csv","to":"records","text":"A"*450+"\n"+"x\n"*110})])
large = cli(big,fail=True)
assert large["error"]=="batch_output_too_large" and large["failed_row"]==1 and "result" not in large, str(large)[:320]
audit_large = dict(big, inputs={"rows":[{}]*4}, failures_only=True)
checked = cli(audit_large)
assert checked["result"] == [] and checked["batch"]["omitted"] == checked["completed"] == 4
assert 65536 < checked["result_bytes"][0] < 262144
assert cli(dict(big, failures_only=True), fail=True)["error"] == "result_too_large"
big["calls"].append(dict(name="calculate",arguments={"expression":"1+1"}))
large = cli(big,fail=True)
assert large["error"]=="result_too_large" and large["failed_row"]==5 and "result" not in large, str(large)[:320]
print("整批不執行預檢、無部分結果、逐列拒絕、續頁與整體用量限制通過")

# 明確要求逐筆回報才允許成功列跨越資料錯誤。失敗列不得含輸入或識別碼。
mixed = dict(batch, continue_on_error=True, failure_context=True,
             inputs={"資料/列":[first,invalid,data["資料/列"][1]]})
partial = cli(mixed, fail=True)
assert partial["ok"] is False and partial["error"] == "batch_rows_failed"
assert partial["batch"] == dict(rows=3, completed=2, failed=1, continue_on_error=True)
assert partial["completed"] == 4 and partial["result_bytes"] == report["result_bytes"]
assert partial["result"] == [expected[0],
    dict(index=1,error="invalid_input",failed_index=0,stopped=dict(stage="call",completed=0)),
    dict(expected[1],index=2)]
partial_view = view(mixed)
assert partial_view["isError"] and partial_view["structuredContent"] == partial
assert json.loads(partial_view["content"][0]["text"]) == partial["result"]
assert cli(dict(batch,continue_on_error=False)) == report
assert cli(dict(batch,continue_on_error=True))["batch"]["failed"] == 0
assert cli(dict(job,continue_on_error=True),fail=True) == {}
for flag in ["true",1,None,{}]:
    assert cli(dict(batch,continue_on_error=flag),fail=True) == {}
with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "逐筆回報.json"
    path.write_text(dump({k:v for k,v in mixed.items() if k!="inputs"}))
    assert cli(mixed["inputs"],"--template",str(path),fail=True) == partial
plan_mixed = cli(dict(mixed,plan_only=True))
assert plan_mixed["batch"]["continue_on_error"] and plan_mixed["planned"] == 6
assert plan_mixed["completed"] == 0 and "result" not in plan_mixed
for extra in [[],["--defer-tools","--parallel-queries"]]:
    invocation = dict(name="agenticos.call",arguments=invoke(mixed)) if extra else invoke(mixed)
    wire = lines + [dump(dict(jsonrpc="2.0", id=9, method=method, params=dict(mixed,_meta={"progressToken":"mixed"}))),
                    dump(dict(jsonrpc="2.0", id=10, method="tools/call", params=invocation)),
                    dump(dict(jsonrpc="2.0", id=11, method=plan_method, params=mixed))]
    packets = list(map(json.loads,run("--mcp","--allow",allow,*extra,data="\n".join(wire)+"\n").splitlines()))
    results = {p["id"]:p["result"] for p in packets if "id" in p}
    capability = results[1]["capabilities"]["experimental"][method]["batch"]["continueOnError"]
    assert capability["field"] == "continue_on_error" and not capability["default"]
    assert results[9] == results[10]["structuredContent"] == partial and results[10]["isError"]
    assert results[11] == plan_mixed
    progress = [p["params"] for p in packets if p.get("method") == "notifications/progress"]
    assert progress[-1]["progress"] == 12 and all(p["total"] == 12 for p in progress)
    assert all(a["progress"] < b["progress"] for a,b in zip(progress,progress[1:]))
    assert "北區" not in dump(progress)
print("逐筆回報跨過中間錯誤、失敗識別碼保密、CLI 結束碼、標準和按需 MCP 一致")

# 只列失敗仍須執行每筆工具和選取輸出，並保留原始錯誤政策、索引和用量。
audit = dict(mixed, failures_only=True)
brief = cli(audit, fail=True)
assert brief == dict(partial, result=[partial["result"][1]],
                     batch=dict(partial["batch"], failures_only=True, omitted=2))
assert cli(mixed, "--failures-only", fail=True) == brief
assert "北區" not in dump(brief) and "南區" not in dump(brief)
assert cli(dict(mixed, failures_only=False), fail=True) == partial
stopped = cli(dict(audit, continue_on_error=False), fail=True)
assert stopped["failed_row"] == 1 and "result" not in stopped and stopped["batch"]["completed"] == 1
assert cli(dict(job, failures_only=True), fail=True) == {}
for invalid_flag in ["true", 1, None, {}]:
    assert cli(dict(batch, failures_only=invalid_flag), fail=True) == {}
preview_only = json.loads(run("--local-tool", "--plan-flow", "--failures-only", data=mixed))
assert preview_only["batch"]["failures_only"] and "result" not in preview_only
assert "omitted" not in preview_only["batch"] and preview_only["max_calls"] == plan_mixed["max_calls"]
assert cli(audit, "--deny", "calculate", fail=True)["error"] == "unavailable"
assert cli(dict(audit, row_indices=[2, 1]), fail=True)["result"] == brief["result"]
assert cli(dict(audit, row_indices=[2, 0]))["batch"]["omitted"] == 2
assert json.loads(view(audit)["content"][0]["text"]) == brief["result"]
for extra in [[], ["--defer-tools", "--parallel-queries"]]:
    target = dict(name="agenticos.call", arguments=invoke(audit)) if extra else invoke(audit)
    wire = lines + [dump(dict(jsonrpc="2.0", id=9, method=method, params=audit)),
                    dump(dict(jsonrpc="2.0", id=10, method="tools/call", params=target)),
                    dump(dict(jsonrpc="2.0", id=11, method=plan_method, params=audit))]
    packets = run("--mcp", "--allow", allow, *extra, data="\n".join(wire)+"\n")
    results = {p["id"]:p["result"] for p in map(json.loads, packets.splitlines()) if "id" in p}
    caps = results[1]["capabilities"]["experimental"][method]["batch"]["failuresOnly"]
    assert caps["field"] == "failures_only" and not caps["default"] and not caps["changesErrorPolicy"]
    assert results[9] == results[10]["structuredContent"] == json.loads(results[10]["content"][0]["text"]) == brief
    assert results[10]["isError"] and results[11] == preview_only
print("只列失敗、整批用量、錯誤停止、選取列、CLI 與兩種 MCP 回覆通過")

all_bad = cli(dict(mixed, failure_context=False, inputs={"資料/列":[invalid]}),fail=True)
assert all_bad["result"] == [dict(index=0,error="invalid_input",failed_index=0)]
assert all_bad["completed"] == 0 and all_bad["result_bytes"] == [0,0]
last_bad = dict(first,名稱=secret,算式="12345")
late = cli(dict(mixed, profile=True, inputs={"資料/列":[last_bad,first]},
                output_schema={"type":"object","properties":{"字元數":{"type":"integer","maximum":3}}}),fail=True)
assert late["result"][0] == dict(index=0,failed_index=1,error="output_schema_mismatch",
                                 stopped=dict(stage="output_schema",completed=2))
assert late["result"][1] == dict(expected[0],index=1) and late["completed"] == 2
assert [p["calls"] for p in late["profile"]] == [1,1] and "12345" not in dump(late)
schema_audit = cli(dict(audit, profile=True, inputs={"資料/列":[last_bad,first]},
                        output_schema={"type":"object","properties":{"字元數":{"type":"integer","maximum":3}}}),fail=True)
assert schema_audit["result"] == late["result"][:1] and schema_audit["batch"]["omitted"] == 1
assert schema_audit["result_bytes"] == late["result_bytes"] and [p["calls"] for p in schema_audit["profile"]] == [1,1]
for rows, reason in [([first,invalid,first],"duplicate_row_id"),([invalid,{"名稱":"B"}],"input_schema_mismatch")]:
    bad = cli(dict(mixed,inputs={"資料/列":rows}),fail=True)
    assert bad["error"]==reason and bad["batch"]["completed"]==0 and "result" not in bad
for p, reason, flags in [
    (mixed,"unavailable",["--deny","calculate"]),
    (dict(paged,calls=limited["calls"]),"page_limit",[]),
    (dict(big,calls=big["calls"][:1]),"batch_output_too_large",[]),
    (big,"result_too_large",[]),
]:
    bad = cli(dict(p,continue_on_error=True),*flags,fail=True)
    assert bad["error"]==reason and "result" not in bad, str(bad)[:140]
print("首筆與整批失敗、規格失敗用量隔離、整批額度與權限拒絕通過")

# 修正列仍留在原陣列。只有選中的步驟佔用額度，列號、診斷與進度不可混用。
failed_indices = [r["index"] for r in partial["result"] if "error" in r]
retry = dict(mixed, row_indices=failed_indices, inputs={"資料/列":[first,{"名稱":"修正","算式":"6*7"},invalid]})
fixed = cli(retry)
assert fixed["result"] == [dict(index=1,id="修正",result={"答案":"42","字元數":2})]
assert fixed["batch"] == dict(rows=1,total_rows=3,row_indices=[1],completed=1,failed=0,continue_on_error=True)
assert fixed["completed"] == 2 and "北區" not in dump(fixed)
assert fixed == view(retry)["structuredContent"]
preview = json.loads(run("--local-tool","--plan-flow",data=retry))
assert preview["max_calls"] == preview["planned"] == 2 and preview["batch"]["row_indices"] == [1]
assert not {"profile","result"} & preview.keys()
for bad_selection in [None,[],{},1,"0",[True],[1.0],[0,0],[0,3],["1"],[-1],[2**64]]:
    assert cli(dict(retry,row_indices=bad_selection),fail=True) == {}
assert cli(dict(job,row_indices=[0]),fail=True) == {}
assert cli(dict(retry,inputs={"資料/列":[first,invalid,first]}),fail=True)["error"]=="duplicate_row_id"
for data_rows,code in [([first,invalid,{}],"invalid_row_id"),([first,invalid,False],"invalid_row")]:
    r=cli(dict(retry,inputs={"資料/列":data_rows},plan_only=True),fail=True)
    assert r["failed_row"]==2 and r["error"]==code and "result" not in r
denied = cli(retry,"--deny","text_stats",fail=True)
assert denied["error"]=="unavailable" and denied["failed_row"]==1 and "result" not in denied
only = cli(dict(mixed,row_indices=[2,0]))
assert only["result"]==[expected[0],dict(expected[1],index=2)] and only["batch"]["row_indices"]==[0,2]
for keep in [False,True]:
    sparse = dict(retry,row_indices=[2,1],continue_on_error=keep)
    failed=cli(sparse,fail=True)
    assert failed["batch"]["completed"]==1 and failed["batch"]["rows"]==2
    if keep:
        assert [x["index"] for x in failed["result"]]==[1,2] and "id" not in failed["result"][1]
    else:
        assert failed["failed_row"]==2 and "result" not in failed
sliced = dict(paged,inputs={"items":[tables["inputs"]]*5},row_indices=[4,2])
assert cli(dict(sliced,plan_only=True))["max_calls"]==8
page_report=cli(sliced)
assert [t["calls"] for t in page_report["profile"]]==[2,6] and [r["index"] for r in page_report["result"]]==[2,4]
assert cli(dict(sliced,row_indices=[4,3,2,0,1]),fail=True)["error"]=="call_limit"
with tempfile.TemporaryDirectory() as directory:
    path=Path(directory)/"修正.json"
    path.write_text(dump({k:v for k,v in retry.items() if k!="inputs"}))
    assert cli(retry["inputs"],"--template",str(path))==fixed
for flags in [["--desktop-agent"],["--allow",allow],["--allow",allow,"--defer-tools","--parallel-queries"]]:
    invocation = dict(name="agenticos.call",arguments=invoke(retry)) if "--defer-tools" in flags else invoke(retry)
    wire = lines + [dump(dict(jsonrpc="2.0", id=9, method=method, params=dict(retry,_meta={"progressToken":"subset"}))),
                    dump(dict(jsonrpc="2.0", id=10, method="tools/call", params=invocation)),
                    dump(dict(jsonrpc="2.0", id=11, method=plan_method, params=retry))]
    packets = list(map(json.loads,run("--mcp",*flags,data="\n".join(wire)+"\n").splitlines()))
    replies = {p["id"]:p["result"] for p in packets if "id" in p}
    assert replies[1]["capabilities"]["experimental"][method]["batch"]["rowSelection"]["field"]=="row_indices"
    assert replies[9]==replies[10]["structuredContent"]==fixed and replies[11]==preview
    progress=[p["params"] for p in packets if p.get("method")=="notifications/progress"]
    assert [p["progress"] for p in progress]==list(range(5)) and all(p["total"]==4 for p in progress)
    assert "北區" not in dump(progress) and "修正" not in dump(progress)
print("選列重跑、原序與錯誤列號、分頁上限、識別碼、權限、工作台、桌面 Agent 和 MCP 進度通過")

# 每筆和共用物件的同名鍵分開解析。巢狀、跳脫、同前綴的欄位都以完整路徑區分。
settings = {"算式": "99+1", "執行": True, "保密": secret, "值": [{"數字": 9007199254740993}, {"數字": False}]}
cfg = dict(pointer="/輸~1入/列", id="/名稱", shared="/輸~1入/列~0設定",
           shared_schema=dict(type="object", required=["算式"], properties={"算式": {"type":"string"}}))
values = {"輸/入": {"列": data["資料/列"], "列~設定": settings}}
shared_case = dict(batch=cfg, inputs=values,
    calls=[plan["calls"][0], dict(name="calculate", arguments={"expression": ref("/算式", "shared")},
                                  when={"from":"shared","expect":[dict(pointer="/執行", equals=True)],
                                        "otherwise": {"result":"略過"}})],
    outputs={"當筆": ref("/result", 0), "共用": ref("/result", 1)})
common_result = cli(shared_case)
assert [i["result"] for i in common_result["result"]] == [{"當筆":"45","共用":"100"},{"當筆":"104","共用":"100"}]
assert view(shared_case)["structuredContent"] == common_result
only = dict(shared_case, row_indices=[1])
assert cli(only)["result"] == common_result["result"][1:]
preview = cli(dict(only, plan_only=True))
assert preview["plan"][1]["when"] == {"from":"shared","checks":1} and preview["plan"][1]["shared"]
assert preview["plan"][1]["deferred"] == 0 and not preview["plan"][1]["depends_on"]
assert not {"result","inputs","profile"} & preview.keys() and "99+1" not in dump(preview)
shared_json = dict(only, calls=[dict(name="json_tools", arguments={
    "mode":"compact","text":ref("/值", "shared", each="/數字", format="json")})])
del shared_json["outputs"]
assert json.loads(cli(shared_json)["result"][0]["result"]["text"]) == [9007199254740993, False]

# 相同批次讀取多頁。混合綁定中即使另有待執行的前步引用，缺少共用資料也須在預檢時發現。
joined = deepcopy(tables)
joined["batch"] = dict(pointer="/rows", shared="/defaults")
joined["inputs"] = {"defaults": {"keys": ["id"]}, "rows": [tables["inputs"]]*2}
joined["calls"][1]["arguments"]["request"]["bindings"]["/keys"] = ref("/keys", "shared")
combined = cli(joined)
assert [v["result"] for v in combined["result"]] == [cli(tables)["result"]]*2
del joined["inputs"]["defaults"]["keys"]
missing = cli(dict(joined, continue_on_error=True, profile=True), fail=True)
error(missing, "missing_reference", 1)
assert missing["batch"]["phase"] == "preflight" and missing["batch"]["completed"] == 0

for path in ["", "/", "非指標", "/~3", cfg["pointer"], "/輸~1入", "/輸~1入/列/0",
             "/輸~1入/列/1/內文", None, 0, False, []]:
    malformed = dict(shared_case, batch=dict(cfg, shared=path))
    # "/" 是指向空鍵的有效指標，但本資料沒有這個欄位。
    bad = cli(malformed, fail=True)
    assert (bad.get("error") == "invalid_shared_input" if path == "/" else not bad), bad
for malformed in [dict(pointer=cfg["pointer"], shared_schema={}), dict(cfg,shared_schema={"$ref":secret})]:
    assert cli(dict(shared_case, batch=malformed), fail=True) == {}
for item, reason in [(None,"invalid_shared_input"), ([secret],"invalid_shared_input"),
                     ({"算式":1},"shared_schema_mismatch"), ({},"shared_schema_mismatch")]:
    malformed = dict(only, inputs={"輸/入":{"列":data["資料/列"],"列~設定":item}},
                     profile=True, continue_on_error=True, failure_context=True)
    for preview in [False, True]:
        bad = cli(dict(malformed, plan_only=preview), fail=True)
        assert bad["error"] == reason and bad["batch"]["completed"] == 0 and bad["batch"]["phase"] == "preflight"
        assert bad.get("plan_only", False) == preview and not bad["ok"] and not bad["dispatched"]
        assert not {"result","failed_row","failed_index","profile","result_bytes"} & bad.keys()
        reply = view(dict(malformed,plan_only=preview))
        assert reply["isError"] and reply["structuredContent"] == bad
# 共用規格檢查超量也必須在執行第一步前停止，不受選列與容錯選項影響。
costly = deepcopy(only)
costly["batch"]["shared_schema"] = {"properties": {"文字": {"allOf": [{"minLength": 1}]*16}}}
costly["inputs"]["輸/入"]["列~設定"]["文字"] = "x"*17000
for preview in (False, True):
    bad = cli(dict(costly, continue_on_error=True, plan_only=preview), fail=True)
    assert bad["error"] == "shared_schema_limit" and bad["batch"]["phase"] == "preflight"
    assert bad["batch"]["completed"] == 0 and "failed_row" not in bad and "result" not in bad

for unit in [dict(shared_case, batch={"pointer":cfg["pointer"]}),
             dict(inputs=values, calls=shared_case["calls"])]:
    error(cli(unit,fail=True), "invalid_reference", 1)
disabled = deepcopy(shared_case)
disabled["inputs"]["輸/入"]["列~設定"]["執行"] = False
disabled["calls"][1]["arguments"]["expression"] = ref("/不存在","shared")
skipped = cli(dict(disabled,profile=True))
assert all(row["skipped"] == [1] and row["result"]["共用"] == "略過" for row in skipped["result"])
assert skipped["profile"][1]["calls"] == 0
skip_summary = cli(dict(disabled, failures_only=True, profile=True))
assert skip_summary["batch"]["skipped_by_step"] == [0, len(skipped["result"])]
assert skip_summary["result"] == [] and skip_summary["profile"][1]["calls"] == 0
assert cli(disabled, "--deny", "calculate", fail=True)["error"] == "unavailable"
# 不可從任一筆跨到其他資料列，或讓 shared 在未指定時退回 inputs。
for source in ["inputs","shared"]:
    forbidden = dict(only, calls=[dict(name="text_stats",arguments=dict(text=ref("/輸~1入/列/0/名稱",source)))])
    del forbidden["outputs"]
    error(cli(forbidden,fail=True),"missing_reference")
print("批次共用與當筆同名鍵、共用條件、投影、混合綁定、預檢、選列、路徑及回覆隔離通過")
