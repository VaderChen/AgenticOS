"""比對工作範本、按需派送與實際工具，僅使用固定測試資料。"""
import json
import subprocess
import sys

binary = sys.argv[1]
cases = {
    "list-reconciliation": ("compare_lists", {"left": "甲\n甲\n乙", "right": "甲\n丙"}),
    "score-target": ("weighted_average", {"items": '[{"name":"平時","weight":"2","score":"0"},{"name":"期末","weight":"3"}]', "target":"50"}),
    "pivot-review": ("table_query", {"from":"csv","text":"店,月,營收\n甲,一,35\n甲,一,45\n乙,二,10",
                                      "query":json.dumps(dict(group_by=[1],pivot=[2],avg=[3]))}),
    "bill-settlement": ("split_bill", {"people": '[{"name":"甲","paid":"100"},{"name":"乙","paid":"0"}]', "decimals": "2"}),
    "mail-merge-preview": ("mail_merge", {"request": json.dumps(dict(template="Hi {{name}}", data="name\nAda"))}),
    "table-review": ("table_compare", {"request": json.dumps(dict(before="ID,v\n01,2", after="ID,v\n01,3", keys=["ID"]))}),
    "json-record-changes": ("json_compare_records", {"before": '[{"id":1,"v":2}]', "after": '[{"id":1,"v":3}]', "key": "/id"}),
    "schedule-review": ("cron_preview", {"expression": "0 9 * * MON-FRI", "after": "2026-12-16T08:00"}),
}


def run(args, data=None):
    return subprocess.check_output([binary, *args], input=data, timeout=20, text=True)


def mcp(options, requests, notices=None):
    messages = [dict(method="initialize", id=0, params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    messages.extend(dict(id=i, method=method, params=params) for i, (method, params) in enumerate(requests, 1))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in messages)
    rows = list(map(json.loads, run(["--mcp", *options], data).splitlines()))
    replies = {r["id"]: r for r in rows if "id" in r}
    if notices is not None:
        notices.extend(r["params"] for r in rows if r.get("method") == "notifications/progress")
    extensions = replies[0]["result"]["capabilities"]["experimental"]
    assert "agenticos/checkPrompt" in extensions and extensions["agenticos/runPrompt"]["readOnly"]
    assert extensions["agenticos/findPrompts"] == dict(defaultLimit=5,maxLimit=20,maxQueryBytes=1024)
    assert "prompts" in replies[0]["result"]["capabilities"]
    return [replies[i] for i in range(1, len(messages)-1)]


def plan(result):
    msg, = result["messages"]
    assert msg["role"] == "user" and msg["content"]["type"] == "text"
    return json.loads(msg["content"]["text"].split("\n")[-1])


policy = ["--allow", ",".join(v[0] for v in cases.values())]
listing = json.loads(run(["--local-tool", "--prompts", *policy]))
assert {p["name"] for p in listing["prompts"]} == set(cases)
expected = []
for key, (tool, args) in cases.items():
    call, = plan(json.loads(run(["--local-tool", "--prompt", key, "-"], json.dumps(args))))
    assert call["name"] == tool
    expected.append(json.loads(run(["--local-tool", tool, "-"], json.dumps(call["arguments"]))))
assert json.loads(expected[2]["text"])[-1] == ["total","40","10","30"]
assert expected[0]["different"] == 3
assert expected[1]["required_average"] == "83.34"
for opts in (policy, policy+["--defer-tools"], ["--desktop-agent"]):
    header, *results = mcp(opts, [("prompts/list", {})]+[
        ("prompts/get", {"name": key, "arguments": args}) for key, (_, args) in cases.items()])
    assert set(cases) <= {p["name"] for p in header["result"]["prompts"]}
    calls = [call for result in results for call in plan(result["result"])]
    assert len(calls) == len(cases)
    if "--defer-tools" in opts:
        assert all(c["name"] == "agenticos.call" for c in calls)
    replies = mcp(opts, [("tools/call", call) for call in calls])
    assert [r["result"]["structuredContent"] for r in replies] == expected
invalid = [("prompts/list", {"cursor": "1"}), ("prompts/get", {"name": "list-reconciliation",
           "arguments": cases["list-reconciliation"][1]})]
for arguments in ({}, {"expression": 1}, None, dict(cases["schedule-review"][1], extra="x")):
    invalid.append(("prompts/get", {"name": "schedule-review", "arguments": arguments}))
header, *errors = mcp(policy+["--deny", "compare_lists"], [("prompts/list", {})]+invalid)
assert len(header["result"]["prompts"]) == len(cases)-1
assert all(r["error"]["code"] == -32602 for r in errors)
print("工作範本、直接及按需調用、桌面 Agent 和權限過濾通過")

if sys.platform == "linux":
    calls = plan(json.loads(run(["--local-tool", "--prompt", "device-load"])))
    assert [c["name"] for c in calls] == ["cpu_activity", "memory_status", "gpu_status"]
    for call in calls:
        run(["--local-tool", "--check", call["name"], json.dumps(call["arguments"])])
    partial = ["--allow", "cpu_activity,memory_status"]
    assert not json.loads(run(["--local-tool", "--prompts", *partial]))["prompts"]
    print("Linux 本機負載快照的三項查詢參數及缺少 GPU 工具的情境通過")

# CLI 正式執行必須和範本所列的每個呼叫一致，包含同一工具不同參數。
def execute(key, args, options=()):
    return json.loads(run(["--local-tool", "--run-prompt", key, "-", *options], json.dumps(args)))


def reject(*args):
    r = subprocess.run([binary, "--local-tool", "--run-prompt", *args], capture_output=True, timeout=20)
    assert r.returncode != 0 and not r.stdout, args


for (key, (tool, args)), output in zip(cases.items(), expected):
    assert execute(key, args, policy) == {"workflow":key, "results":[{"name":tool, "result":output}]}

attendance = {"shifts":"2026-01-01\t06:00\t10:00\n2025-12-31\t20:00\t23:00", "minimum_minutes":"480"}
attendance_opts = ["--allow","timesheet_total"]
report = execute("attendance-review", attendance, attendance_opts)
first, second = report["results"]
assert first["result"]["longest_streak_days"] == 2
assert second["result"]["below_target_count"] == 1
assert second["result"]["gaps"][0]["shortfall_minutes"] == 60
for opts in (attendance_opts, attendance_opts+["--defer-tools"], ["--desktop-agent"]):
    answer, = mcp(opts, [("prompts/get", {"name":"attendance-review", "arguments":attendance})])
    calls = plan(answer["result"])
    assert len(calls) == 2
    outputs = mcp(opts, [("tools/call", call) for call in calls])
    assert [x["result"]["structuredContent"] for x in outputs] == [first["result"], second["result"]]
reject("attendance-review", json.dumps(dict(attendance, minimum_minutes="0")))
reject("attendance-review", json.dumps(attendance), "--deny", "timesheet_total")
reject("attendance-review", json.dumps(attendance), "--allow", "cron_preview")
reject("terminal_open", "{}")
reject("schedule-review", json.dumps(cases["schedule-review"][1]), "--allow", "cron_preview", "--defer-tools")
print("唯讀範本執行、重複工具、出勤與休息雙報表及排除規則通過")

if sys.platform == "linux":
    import os
    for key, arguments, names in [
        ("memory-changes", {}, ["top_memory_changes","memory_status"]),
        ("gpu-load", {}, ["gpu_activity","gpu_status"]),
        ("process-gpu-load", {"pid":str(os.getpid())}, ["process_gpu","gpu_activity"]),
    ]:
        opts = ["--allow", ",".join(names)]
        planned, = mcp(opts, [("prompts/get", {"name":key, "arguments":arguments})])
        assert [c["name"] for c in plan(planned["result"])] == names
        reject(key, json.dumps(arguments), *opts, "--deny", names[-1])
        results = execute(key, arguments, opts)["results"]
        assert [r["name"] for r in results] == names
        if key=="memory-changes":
            changes, memory = [json.loads(r["result"]["stdout"]) for r in results]
            assert changes["elapsed_ms"] >= 1000 and changes["compared"] > 0
            assert memory["total_bytes"] > 0 and "pressure" in memory
        if key=="process-gpu-load":
            assert json.loads(results[0]["result"]["stdout"])["pid"] == os.getpid()
    reject("process-gpu-load", '{"pid":"-1"}')
    reject("process-gpu-load", '{"pid":"1;id"}')
    print("程序與整機顯卡取樣、PID 驗證和部分工具停用通過")
    listing, denied = mcp(["--desktop-agent"], [
        ("prompts/list", {}),
        ("prompts/get", {"name":"process-gpu-load", "arguments":{"pid":str(os.getpid())}}),
    ])
    available = {p["name"] for p in listing["result"]["prompts"]}
    assert "gpu-load" in available and "process-gpu-load" not in available
    assert denied["error"]["code"] == -32602
    print("桌面允許整卡查詢，未授權程序工具時不提供程序範本")

# 預檢不回傳班表、工具參數或試算結果。相同工具的兩個步驟必須保留。
def preflight(key, arguments, *options):
    return json.loads(run(["--local-tool", "--check-prompt", key, "-", *options], json.dumps(arguments)))


for key, (tool, arguments) in cases.items():
    assert preflight(key, arguments, *policy) == {
        "workflow": key, "tools": [tool], "schema_valid": True,
        "execution_state": "not_dispatched", "dispatched": False,
    }
assert preflight("attendance-review", attendance, *attendance_opts)["tools"] == ["timesheet_total"] * 2
bad_inputs = {
    "attendance-review": dict(attendance, shifts="bad\trow"),
    "score-target": dict(cases["score-target"][1], target="101"),
    "bill-settlement": {"people": '[{"name":"a","paid":"-1"},{"name":"b","paid":"2"}]', "decimals":"2"},
    "json-record-changes": dict(cases["json-record-changes"][1], key="/missing"),
    "schedule-review": dict(cases["schedule-review"][1], expression="60 0 * * *"),
}
for mode in ("--prompt", "--check-prompt", "--run-prompt"):
    for key, arguments in bad_inputs.items():
        r = subprocess.run([binary, "--local-tool", mode, key, json.dumps(arguments)],
                           capture_output=True, timeout=20)
        assert r.returncode > 0 and not r.stdout, (mode, key)
    r = subprocess.run([binary, "--local-tool", mode, "attendance-review", json.dumps(attendance),
                        *attendance_opts, "--deny", "timesheet_total"], capture_output=True, timeout=20)
    assert r.returncode > 0 and not r.stdout
for opts in ([], ["--desktop-agent"], ["--allow", "timesheet_total,"+policy[1], "--defer-tools"]):
    invalid = mcp(opts, [("prompts/get", {"name": key, "arguments": args}) for key,args in bad_inputs.items()])
    assert all(item["error"]["code"] == -32602 for item in invalid)
if sys.platform == "linux":
    check = json.loads(run(["--local-tool", "--check-prompt", "gpu-load"]))
    assert not check["dispatched"] and check["tools"] == ["gpu_activity", "gpu_status"]
print("範本預檢、錯誤資料拒絕與排除優先通過")

check_method, run_method = "agenticos/checkPrompt", "agenticos/runPrompt"
params = dict(name="attendance-review", arguments=attendance)
for opts in (attendance_opts, attendance_opts+["--defer-tools"], ["--desktop-agent"]):
    notices = []
    checked, actual = mcp(opts, [(check_method, params),
                                (run_method, dict(params, _meta={"progressToken":"review"}))], notices)
    assert checked["result"] == preflight("attendance-review", attendance, *attendance_opts)
    assert actual["result"] == report
    assert [(r["progressToken"], r["progress"], r["total"]) for r in notices] == [
        ("review", i, 2) for i in range(3)]
    assert "2026-01-01" not in str(notices)
for method in (check_method, run_method):
    denied, = mcp(["--allow","timesheet_total,cron_preview","--deny","timesheet_total","--defer-tools"], [(method, params)])
    assert denied["error"]["code"] == -32602
    invalid = mcp(attendance_opts, [(method, v) for v in (
        dict(params, check_only=True), dict(params, arguments=None),
        dict(params, arguments=dict(attendance, shifts="private-input")), dict(name="terminal_open"))])
    assert all(r["error"]["code"] == -32602 and "private-input" not in str(r) for r in invalid)
if sys.platform == "linux":
    names = ["desktop_gpu_clients", "desktop_webview_performance", "desktop_browser_status"]
    opts = ["--allow", ",".join(names)]
    params = {"name":"gpu-clients"}
    shown, checked = mcp(opts, [("prompts/get", params), (check_method, params)])
    assert [c["name"] for c in plan(shown["result"])] == names
    assert checked["result"] == preflight("gpu-clients", {}, *opts)
    assert checked["result"]["tools"] == names and not checked["result"]["dispatched"]
    denied, = mcp(opts+["--deny", names[-1]], [(run_method, params)])
    assert denied["error"]["code"] == -32602
print("MCP 唯讀範本預檢、執行、進度與權限隔離通過")

# 搜尋只回傳此連線能完整執行的範本，不公開被排除的步驟。
find_method = "agenticos/findPrompts"
logs = {"text": "\n".join(["INFO private-example", "WARN disk"] +
                         [f"ERROR failure {i}" for i in range(12)] + ["INFO done"])}
log_opts = ["--allow", "log_query"]
searches = ["log-review", "日誌排查", "LOG_QUERY", "cli.log_query", "app:development.log-viewer", "ＬＯＧ＿ＱＵＥＲＹ",
            "inputs:text,request cli.log_query"]
for term in searches:
    found = json.loads(run(["--local-tool", "--find-prompts", term, *log_opts]))
    assert found["total"] == 1, term
    item, = found["prompts"]
    assert item["name"] == "log-review" and item["tools"] == ["log_query"]*2
    assert [a["name"] for a in item["arguments"]] == ["text"]
log_result = execute("log-review", logs, log_opts)
errors, warnings = [x["result"] for x in log_result["results"]]
assert errors["matched"] == 12 and warnings["matched"] == 1
assert errors["next_offset"] == 10 and warnings["next_offset"] is None
assert [r["line"] for r in errors["rows"] if r["hit"]] == list(range(5,15))
assert [r["line"] for r in warnings["rows"] if r["hit"]] == [2]
for opts in (log_opts, log_opts+["--defer-tools"], ["--desktop-agent"]):
    params = dict(name="log-review", arguments=logs)
    discovery, check, result = mcp(opts, [
        (find_method, {"query":"app:development.log-viewer"}),
        (check_method, params), (run_method, params)])
    assert discovery["result"] == found
    assert check["result"]["tools"] == ["log_query"]*2 and "private-example" not in str(check)
    assert result["result"] == log_result
denied = ["--allow","log_query,cron_preview","--deny","log_query","--defer-tools"]
for result in mcp(denied, [(find_method, {"query":q}) for q in searches]):
    assert result["result"] == {"prompts":[], "total":0}
for result in mcp(log_opts, [(find_method, p) for p in [
    {}, {"query":"  "}, {"query":"機"*342}, {"query":"x","limit":0}, {"query":"x","limit":21},
    {"query":"x","limit":"1"}, {"query":"private-example","extra":1}]]):
    assert result["error"]["code"] == -32602 and "private-example" not in str(result)
partial, = mcp(["--allow","image_size_calc"], [(find_method, {"query":"image-layout"})])
assert partial["result"]["total"] == 0
limited, full = mcp(["--allow","table_compare,project_schedule,log_query"], [
    (find_method, {"query":"review","limit":1}), (find_method, {"query":"review"})])
assert limited["result"]["total"] == full["result"]["total"] == 3
assert limited["result"]["prompts"] == full["result"]["prompts"][:1]
print("範本名稱、工具與應用搜尋、部分授權排除及最新錯誤與警告雙報表通過")
