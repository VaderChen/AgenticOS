"""驗證預檢條件、隱私與 CLI / MCP 一致性。"""
import json
import subprocess
import sys

binary = sys.argv[1]
secret = "DO_NOT_ECHO"
flags = ["--allow", "project_schedule,uuid_generate,calculate", "--deny", "calculate"]
args = dict(request=json.dumps(dict(start="2026-12-18", rows="A\t企劃\t2\nB\t設計\t3\tA")))
good = dict(name="project_schedule", arguments=args, expect=[
    dict(pointer="/finish", equals="2026-12-24"), dict(pointer="/tasks", length=2),
    dict(pointer="/next_offset", exists=True), dict(pointer="/next_offset", equals=None),
    dict(pointer="/tasks/0/name", length=2), dict(pointer="", type="object"),
    dict(pointer="/absent", exists=False)])
selected = dict(good, steps=[dict(op="select", pointer="/tasks/0/name")],
                expect=[dict(pointer="/text", equals="企劃"), dict(pointer="/bytes", equals=6)])


def check(plan, success=False):
    out = subprocess.run([binary, "--local-tool", "--check-batch", "--strict", *flags],
                         input=json.dumps(plan), capture_output=True, text=True, timeout=15)
    assert secret not in out.stdout + out.stderr
    assert (out.returncode == 0) == success, out
    report = json.loads(out.stdout)
    assert not report["dispatched"]
    return report


ok = check(dict(check_values=True, calls=[good, selected]), True)
assert ok["results"][0]["value_check"]["expectations_checked"] == 7
bad = dict(good, expect=[dict(pointer="/days", equals="5"), dict(pointer="/"+secret, exists=True),
                         dict(pointer="/next_offset", exists=False), dict(pointer="/tasks", length=3),
                         dict(pointer="/days", length=5), dict(pointer="/finish", type="array"),
                         dict(pointer="/finish", equals=secret)])
uuid = dict(good, name="uuid_generate", arguments=dict(count="1", version="v7", format="standard"))
plan = dict(check_values=True, calls=[good, bad, selected, uuid, dict(good, name="calculate")])
report = check(plan)
summary = report["value_summary"]
assert summary["invalid_indexes"] == [1] and summary["unsupported_indexes"] == [3], report
assert report["results"][4]["error"] == "unavailable"
failures = report["results"][1]["value_check"]["failures"]
assert [f["reason"] for f in failures] == [
    "value_mismatch", "missing", "unexpected", "length_mismatch", "no_length", "type_mismatch", "value_mismatch"]
assert check(dict(calls=[good]))["results"][0]["expect_issues"]["reason"] == "requires_check_values"
for spec in [None, [], [good["expect"][0]]*17, [dict(pointer="", equals=secret*400)],
             [dict(pointer="bad", exists=True)], [dict(pointer="", length=-1)],
             [dict(pointer="", equals=1, exists=True)], [dict(pointer="", type=secret)]]:
    row = check(dict(check_values=True, calls=[dict(good, expect=spec)]))["results"][0]
    assert row["error"] == "invalid_expectations", row

method = "agenticos/checkTools"
msgs = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"), dict(method=method, id=2, params=plan)]
data = "".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in msgs)
for extra in [[], ["--defer-tools"]]:
    raw = subprocess.check_output([binary, "--mcp", *flags, *extra], input=data, text=True, timeout=15)
    assert secret not in raw
    replies = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
    assert replies[1]["capabilities"]["experimental"][method]["expect"]["maxItems"] == 16
    assert replies[2] == report
for name in ["project-review"] + (["chrome-render", "webview-render"] if sys.platform == "linux" else []):
    params = json.dumps(args if name == "project-review" else {})
    result = subprocess.check_output([binary, "--local-tool", "--check-prompt", name, params], timeout=15)
    assert json.loads(result)["schema_valid"]
result = subprocess.check_output([binary, "--local-tool", "--run-prompt", "project-review", json.dumps(args)], timeout=15)
assert json.loads(result)["results"][0]["result"]["finish"] == "2026-12-24"
print("預檢條件與唯讀工作流程通過")

# 整數、分數、邊界相等與非數字型別。界限未通過不回傳實際值。
bounds = [dict(pointer="/days", **{op:n}) for op,n in [
    ("gt",4.99),("gte",5),("lte",5.0),("lt",5.1)]]
check(dict(check_values=True, calls=[dict(good, expect=bounds)]), True)
bad_bounds = [dict(pointer="/days", gt=5), dict(pointer="/days", lt=5),
              dict(pointer="/finish", gte=1), dict(pointer="/next_offset", lte=0)]
failed = check(dict(check_values=True, calls=[dict(good, expect=bad_bounds)]))
assert [f["reason"] for f in failed["results"][0]["value_check"]["failures"]] == [
    "lower_bound_failed", "upper_bound_failed", "not_number", "not_number"]
for value in [None, True, "5", [], {}]:
    invalid = dict(good, expect=[dict(pointer="/days", lt=value)])
    row = check(dict(check_values=True, calls=[invalid]))["results"][0]
    assert row["expect_issues"]["details"][0]["reason"] == "invalid_bound"
assert set(replies[1]["capabilities"]["experimental"][method]["expect"]["operators"]) >= {"gt","gte","lt","lte"}
print("數值上下限、非數字與 MCP 能力宣告通過")

# 一次驗整份結果與逐項驗證共用相同規格。錯誤只回報索引與原因。
def schema_check(schema, success=False):
    call = dict(good, expect=[dict(pointer="/tasks", each="", schema=schema)])
    return check(dict(check_values=True, calls=[call]), success)["results"][0]


schema_check(dict(type="object", required=["name"], properties=dict(name=dict(type="string"))), True)
failed = schema_check(dict(required=[secret]))
assert failed["value_check"]["failures"] == [dict(index=0, item_index=0, reason="schema_mismatch")]
invalid = schema_check({"anyOf": [True, {"$ref": secret}]})
assert invalid["expect_issues"]["details"][0]["reason"] == "invalid_schema"
params = replies[1]["capabilities"]["experimental"][method]["expect"]
assert "schema" in params["operators"] and "properties" in params["schema"]["keywords"]
assert params["schema"]["externalReferences"] is False
print("逐項結構預檢、拒絕無效規格與欄位保密通過")
