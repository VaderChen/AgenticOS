"""核對計畫預檢不派送、權限隔離、逐項診斷及回覆隱私。"""
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path

binary = sys.argv[1]
flags = ["--allow", "uuid_generate,calculate,json_tools,calendar_create,percentage_calc,trip_cost", "--deny", "calculate,trip_cost"]
secret = "機密欄位-不得回傳"
good = dict(name="uuid_generate", arguments=dict(count="1", version="v7", format="standard"))
bad = dict(name="uuid_generate", arguments={"version": secret, "count": 2, secret: "x"})
plan = dict(calls=[good, bad, dict(name="cli.calculate", arguments={}),
                   dict(name=secret, arguments={}), dict(good, check_only=False), good])


def check(params):
    return subprocess.run([binary, "--local-tool", "--check-batch", *flags],
                          input=json.dumps(params), capture_output=True, text=True, timeout=10)


out = check(plan)
assert out.returncode == 0 and secret not in out.stdout + out.stderr, out
expected = json.loads(out.stdout)
assert not expected["schema_valid"] and expected["valid_count"] == 2
assert not expected["dispatched"] and expected["execution_state"] == "not_dispatched"
rows = expected["results"]
assert [r["index"] for r in rows] == list(range(6))
assert rows[0]["schema_valid"] and rows[5]["schema_valid"]
assert rows[1]["argument_issues"] == dict(missing=["format"], unexpected_count=1,
    non_string=["count"], invalid_choices={"version": ["v4", "v7"]}, expected_object=False)
assert rows[2]["error"] == rows[3]["error"] == "unavailable"
assert rows[4]["error"] == "invalid_call"
assert json.loads(check(dict(calls=[good]*16)).stdout)["schema_valid"]
invalid = [dict(calls=[]), dict(calls=[good]*17), dict(plan, execute=True)]
for params in invalid:
    assert check(params).returncode != 0

select = dict(op="select", pointer="/text")
digest = dict(op="sha256")
target = dict(name="cli.json_tools", arguments=dict(mode="compact", text=secret))

steps_plan = dict(calls=[
    dict(target, steps=[select, digest]), dict(target, steps=[digest]*8),
    dict(target, steps=[select, dict(op=secret), digest, dict(op="select")]),
    dict(target, steps=None), dict(target, steps=[]), dict(target, steps=[digest]*9),
    dict(target, steps=[dict(op="select", pointer="/"+"字"*1400)]),
    dict(name="calendar_create", arguments=dict(request='{"revision":"test"}'), steps=[digest]),
    dict(name="calculate", arguments={}, steps=[dict(op=secret)]),
    dict(name=secret, arguments={}, steps=None), dict(bad, steps=[select]),
    dict(target, steps=[select], execute=True),
    dict(target, arguments={"mode": "compact", secret: secret},
         steps=[dict(op="select"), digest, dict(op="rank", pointer="", limit=0)]),
    dict(target, arguments={}, steps=[digest]),
    dict(name="calendar_create", arguments={}, steps=[dict(op=secret)]),
    dict(target, arguments={}, steps=[digest]*9),
])
out = check(steps_plan)
assert out.returncode == 0 and secret not in out.stdout + out.stderr
report = json.loads(out.stdout)
assert report["valid_count"] == 2 and not report["dispatched"]
checks = report["results"]
assert [row["steps_checked"] for row in checks[:2]] == [2, 8]
assert checks[2]["step_issues"] == dict(reason="invalid_steps", indexes=[1, 3], details=[
    dict(index=1, reason="invalid_structure"),
    dict(index=3, reason="missing_field", field="pointer")])
assert [r["step_issues"]["reason"] for r in checks[3:7]] == [
    "expected_array", "step_count", "step_count", "too_large"]
assert [r["error"] for r in checks[7:12]] == ["unsupported_steps", "unavailable", "unavailable",
                                          "invalid_tool_arguments", "invalid_call"]
# 同一筆的兩類問題同時可見，無權限的工具仍不透露規格。
for index in (8, 9):
    assert checks[index] == dict(index=index, schema_valid=False, error="unavailable")
for row in checks[12:]:
    assert not row["schema_valid"] and row["error"] == "invalid_tool_arguments", row
    assert row["argument_issues"]["missing"]
assert checks[12]["argument_issues"]["missing"] == ["text"]
assert checks[12]["argument_issues"]["unexpected_count"] == 1
assert checks[12]["step_issues"] == dict(reason="invalid_steps", indexes=[0, 2], details=[
    dict(index=0, reason="missing_field", field="pointer"),
    dict(index=2, reason="invalid_setting", field="limit")])
assert checks[13]["steps_checked"] == 1 and "step_issues" not in checks[13]
assert checks[14]["step_issues"] == dict(reason="unsupported_steps")
assert checks[15]["step_issues"]["reason"] == "step_count"
# 語法正確但設定不可能成功的步驟，須在查詢來源工具前攔下。
field = dict(name="n", pointer="/n")
groups = [
    [dict(op="select", pointer=secret), dict(op="rank", pointer="/n", limit=0),
     dict(op="lines", start=0), dict(op="slice", pointer="/n", limit=1, **{"from":"text"}),
     dict(op="pluck", pointer="/n", rows_pointer="/~2"), dict(op="rank", pointer="", limit=4097),
     dict(op="filter", pointer="", test="gt", value=secret), dict(op="lines", after=1)],
    [dict(op="group_count", fields=[dict(field, name="count")]),
     dict(op="project", fields=[field, field]), dict(op="dedup", fields=[]),
     dict(op="collect", items=[dict(pointer="", json_pointer="bad")]),
     dict(op="json_concat", right=dict(pointer="/~")), dict(op="json_merge", pointer="a", patch="{}"),
     dict(op="filter", pointer="", test="contains", value=""), dict(op="select", pointer="/"*33)],
    [dict(op="regex_records", pattern=secret+"("),
     dict(op="regex_values", pattern="(x)", group="2"),
     dict(op="regex_unique", pattern="(?P<n>x)", group="missing"),
     dict(op="regex_frequency", pattern="x", group=""),
     dict(op="regex_csv", pattern="(.)"*33),
     dict(op="regex_split", pattern="x", flags="g"),
     dict(op="regex_replace", pattern="x", replacement="y", only="4-2"),
     dict(op="regex_format", pattern="x", template="")],
    [dict(op="regex_lines", pattern="x", lines="keep", before_context=21),
     dict(op="regex_lines", pattern="x", lines="exclude", after_context=1),
     dict(op="regex_replace", pattern="x", replacement="x"*513),
     dict(op="regex_split", pattern="x"*1025)],
    [dict(op="text_lines", mode=secret), dict(op="json", mode=secret),
     dict(op="json_set", mode=secret, right="[]"),
     dict(op="table", to="csv", action=secret, **{"from":"records"}),
     dict(op="codec", to=secret, **{"from":"utf8"})],
    [dict(op="group_count", fields=[field], stats_pointer=secret),
     dict(op="group_count", fields=[dict(field,name="stats")], stats_pointer="/x")],
]
valid_steps = [dict(op="group_count",fields=[field],stats_pointer="/x"),dict(op="select", pointer="/a~0~1"), dict(op="rank", pointer="", limit=4096),
               dict(op="lines", start=1, contains="x", before=100),
               dict(op="regex_split", pattern="(", flags="l"),
               dict(op="regex_values", pattern="(?P<id>x)", group="id"),
               dict(op="regex_replace", pattern="x", replacement="y", only="100")]
# 即使輸入管線尚未關閉，獨立檢查和無效步驟也須立即回覆。
def without_data(args, success):
    with subprocess.Popen([binary, "--transform", *args], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as proc:
        try:
            assert (proc.wait(timeout=5) == 0) == success
            return proc.stdout.read()
        finally:
            if proc.poll() is None:
                proc.kill()


assert json.loads(without_data(["--check", json.dumps(valid_steps)], True)) == dict(
    schema_valid=True, steps_checked=len(valid_steps), executed=False)
for group in groups:
    assert not without_data(["--check", json.dumps(group)], False)
    assert not without_data([json.dumps(group)], False)
# 必須精確指出錯誤步驟，不在標準錯誤中回傳模式。
broken = [digest, groups[2][0], digest]
problem = subprocess.run([binary, "--transform", "--check", json.dumps(broken)],
                         text=True, capture_output=True, timeout=5)
assert problem.returncode and "第 2 步" in problem.stderr and secret not in problem.stderr
static_plan = dict(calls=[dict(target, steps=g) for g in groups+[valid_steps]])
checked = check(static_plan)
assert checked.returncode == 0 and secret not in checked.stdout + checked.stderr
static_report = json.loads(checked.stdout)
assert static_report["valid_count"] == 1
for row, group in zip(static_report["results"], groups):
    assert row["step_issues"]["indexes"] == list(range(len(group))), row
assert static_report["results"][-1]["steps_checked"] == len(valid_steps)
for index, fields in [
    (0, ["pointer", "limit", "start", "pointer", "rows_pointer", "limit", "value", "contains"]),
    (2, ["pattern", "group", "group", "group", "pattern", "flags", "only", "template"]),
    (5, ["stats_pointer", "fields"]),
    (4, ["mode", "mode", "mode", "action", "to"]),
]:
    assert static_report["results"][index]["step_issues"]["details"] == [
        dict(index=i, reason="invalid_setting", field=field) for i, field in enumerate(fields)
    ], static_report["results"][index]
# 不回傳未知的參數名稱、未知操作或非法型別帶入的值。
private_steps = [{secret: secret}, {"op": "sha256", secret: secret},
                 dict(op="rank", pointer="", limit=secret), dict(op="select", pointer=secret)]
private = check(dict(calls=[dict(target, steps=private_steps)]))
assert private.returncode == 0 and secret not in private.stdout + private.stderr
details = json.loads(private.stdout)["results"][0]["step_issues"]["details"]
assert details == [dict(index=0, reason="missing_field", field="op"),
                   dict(index=1, reason="invalid_structure"),
                   dict(index=2, reason="invalid_structure"),
                   dict(index=3, reason="invalid_setting", field="pointer")], details
# 可選的修正規格以正式名稱去重。即使訂閱規格也不能看見拒絕項、未知欄位或值。
assert "error_schemas" not in expected
assert json.loads(check(dict(plan, include_error_schemas=False)).stdout) == expected
for option in [None, 1, "true", {}]:
    assert check(dict(plan, include_error_schemas=option)).returncode != 0
repair = dict(include_error_schemas=True, calls=plan["calls"] + [
    dict(bad, name="cli.uuid_generate"), dict(target, steps=[dict(op=secret)])])
repaired = json.loads(check(repair).stdout)
schema = json.loads(subprocess.check_output(
    [binary, "--local-tool", "--describe", "uuid_generate"], text=True))["inputSchema"]
assert repaired["error_schemas"] == {"uuid_generate":schema}
assert repaired["results"][:6] == rows and repaired["results"][6]["tool"] == "uuid_generate"
assert secret not in json.dumps(repaired, ensure_ascii=False)
assert json.loads(check(dict(calls=[good], include_error_schemas=True)).stdout)["error_schemas"] == {}

# 結構正確的參數也可能有非法值，數值報告不應洩露輸入或運算結果。
reverse = dict(name="cli.percentage_calc", arguments=dict(request=json.dumps(
    dict(mode="reverse", a="960", b="-20", digits=2))))
first = dict(op="select", pointer="/value")
values = dict(check_values=True, include_error_schemas=True, calls=[
    dict(reverse, steps=[first, digest]),
    dict(reverse, arguments=dict(request='{"mode":"share","a":"1","b":"0"}')),
    dict(reverse, steps=[first, dict(op="select", pointer="/missing")]),
    dict(reverse, arguments=dict(request=json.dumps(dict(mode="share", a=secret, b="1")))), good, dict(reverse, name="trip_cost"),
    dict(reverse, arguments={}), dict(reverse, steps=[dict(op=secret)])])
plain = dict(values, check_values=False)
assert check(plain).stdout == check(dict(calls=values["calls"], include_error_schemas=True)).stdout
for option in [None, 1, "true", {}]:
    assert check(dict(plan, check_values=option)).returncode != 0
out = check(values)
assert out.returncode == 0 and secret not in out.stdout + out.stderr and "1200.00" not in out.stdout, out
value_report = json.loads(out.stdout)
assert not value_report["dispatched"] and value_report["valid_count"] == 5, value_report
details = value_report["results"]
assert [row["value_check"] for row in details[:5]] == [
    dict(status="valid"), dict(status="invalid_input"), dict(status="invalid_step_input", index=1),
    dict(status="invalid_input"), dict(status="unsupported")], details
assert details[5]["error"] == "unavailable"
assert all("value_check" not in row for row in details[5:])

assert value_report["value_summary"] == dict(all_valid=False, valid_count=1,
    invalid_indexes=[1, 2, 3], unsupported_indexes=[4], skipped_indexes=[5, 6, 7])
assert "value_summary" not in json.loads(check(plain).stdout)

# 嚴格模式仍須完整輸出報告，單獨測試每種失敗，避免規格錯誤掩蓋數值錯誤。
def strict_check(params, passed):
    proc = subprocess.run([binary, "--local-tool", "--check-batch", "--strict", *flags],
                          input=json.dumps(params), capture_output=True, text=True, timeout=10)
    assert (proc.returncode == 0) == passed, proc
    assert secret not in proc.stderr + proc.stdout
    assert proc.stdout == check(params).stdout
    return json.loads(proc.stdout)

strict_check(plan, False)
strict_check(dict(calls=[good]), True)
strict_check(values, False)
for call in values["calls"][1:]:
    strict_check(dict(calls=[call], check_values=True), False)
complete = strict_check(dict(calls=[values["calls"][0]]*16, check_values=True), True)
assert complete["value_summary"] == dict(all_valid=True, valid_count=16,
    invalid_indexes=[], unsupported_indexes=[], skipped_indexes=[])

method = "agenticos/checkTools"
for extra in [[], ["--defer-tools"], ["--parallel-queries"], ["--parallel-queries", "--defer-tools"]]:
    msgs = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(method=method, id=2, params=plan)]
    msgs.extend(dict(method=method, id=i, params=p) for i, p in enumerate(invalid, 3))
    msgs.append(dict(method=method, id=6, params=steps_plan))
    msgs.append(dict(method=method, id=7, params=static_plan))
    msgs.append(dict(method=method, id=8, params=repair))
    msgs.append(dict(method=method, id=10, params=values))
    msgs.append(dict(method=method, id=9, params=dict(plan, include_error_schemas="false")))
    data = "".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in msgs)
    raw = subprocess.check_output([binary, "--mcp", *flags, *extra], input=data, text=True, timeout=15)
    assert secret not in raw
    replies = {r["id"]:r for r in map(json.loads, raw.splitlines())}
    assert replies[1]["result"]["capabilities"]["experimental"][method]["maxCalls"] == 16
    caps = replies[1]["result"]["capabilities"]["experimental"][method]
    assert caps["maxSteps"] == 8 and caps["maxStepBytes"] == 4096
    assert caps["valueSummary"] is True
    assert caps["includeErrorSchemas"] is True and caps["checkValues"] is True
    assert replies[10]["result"] == value_report
    assert replies[8]["result"] == repaired
    assert replies[9]["error"]["code"] == -32602
    assert replies[7]["result"] == static_report
    assert replies[6]["result"] == report
    assert replies[2]["result"] == expected, replies[2]
    assert all(replies[i]["error"]["code"] == -32602 for i in range(3, 6))
# 同一條連線先定位缺欄步驟，再補齊並交由正式工具執行。
fixed = dict(target, arguments=dict(text="[ 1, 2 ]", mode="compact"), steps=[select, digest])
wrong = dict(fixed, arguments=dict(mode="compact"), steps=[dict(op="select"), digest])
messages = [
    dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
    dict(method="notifications/initialized"),
    dict(method=method, id=2, params=dict(calls=[wrong, fixed])),
    dict(method="tools/call", id=3, params=dict(name="agenticos.call", arguments=dict(fixed, check_only=True))),
    dict(method="tools/call", id=4, params=dict(name="agenticos.call", arguments=fixed)),
]
for i, flag in enumerate([True, False],5):
    invalid_rank = dict(fixed, steps=[select, groups[0][1]], check_only=flag)
    messages.append(dict(method="tools/call", id=i, params=dict(name="agenticos.call", arguments=invalid_rank)))
for i, flag in enumerate([True, False], 7):
    bad_regex = dict(fixed, steps=broken, check_only=flag)
    messages.append(dict(method="tools/call", id=i, params=dict(name="agenticos.call", arguments=bad_regex)))
data = "".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in messages)
raw = subprocess.check_output([binary, "--mcp", *flags, "--defer-tools"], input=data, text=True, timeout=15)
answers = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
assert secret not in raw
assert all(answers[i]["isError"] for i in (5, 6, 7, 8))
failed, passed = answers[2]["results"]
assert failed["argument_issues"]["missing"] == ["text"]
assert failed["step_issues"]["indexes"] == [0]
assert passed["steps_checked"] == answers[3]["structuredContent"]["steps_checked"] == 2
assert answers[4]["structuredContent"]["text"] == hashlib.sha256(b"[1,2]").hexdigest()

if "document_create" in subprocess.check_output([binary, "--local-tool", "--list", "--names"],
                                                 text=True, timeout=10).splitlines():
    with tempfile.TemporaryDirectory() as folder:
        draft = Path(folder) / "草稿.md"
        flags = ["--allow", "document_create"]
        create = dict(name="document_create", arguments=dict(path=str(draft), request='{"text":"草稿"}'))
        docs = json.loads(check(dict(check_values=True, calls=[create, dict(create, steps=[digest])])).stdout)
        assert docs["valid_count"] == 1 and not draft.exists()
        assert docs["results"][0]["value_check"] == dict(status="unsupported")
        assert docs["results"][1]["error"] == "unsupported_steps"
print("CLI 嚴格模式、數值摘要與四種 MCP 模式批次預檢、拒絕清單、混合錯誤及資料保密通過")
