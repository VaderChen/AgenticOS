"""批次核對離線輸出，測試同分退步、錯誤隔離、分頁、CLI 與 MCP 一致性。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]
secret = "不可出現在報告的輸出"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    raw = data if isinstance(data, str) else encode(data)
    proc = subprocess.run([binary, *args], input=raw, text=True, capture_output=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:100])
    assert secret not in proc.stdout + proc.stderr
    return proc.stdout


def check(request, *opts, fail=False):
    result = run("--output-eval", "-", *opts, data=request, fail=fail)
    return json.loads(result) if result else None


suite = dict(expect=[dict(pointer="", schema=dict(type="object", required=["rows"])),
                     dict(pointer="/rows", each="/件~1數", gte=1)],
             cases=[dict(id=n, expect=[dict(pointer="/ok", equals=True)]) for n in "甲乙丙丁"])
good = {"rows": [{"件/數": 1}], "ok": True, secret: secret}
low = {"rows": [{"件/數": 1}, {"件/數": 0}], "ok": True}
bad = dict(good, ok=False)
outputs = {"丁": good, "乙": good, "甲": low, "丙": bad}
baseline = {"甲": good, "丁": good, "乙": bad, "丙": None}
request = dict(suite=suite, outputs=outputs, baseline=baseline)
report = check(request)
assert not report["valid"]
assert report["summary"] == dict(passed=2, total=4, failed=2, missing_outputs=0, pass_rate_bps=5000)
assert report["comparison"] == dict(baseline_passed=2, baseline_rate_bps=5000, fixes=1, regressions=1, delta_bps=0)
a, b, c, d = report["items"]
assert [x["status"] for x in (a, b, c, d)] == ["regressed", "fixed", "failed", "passed"]
assert a["issue"] == dict(scope="suite", index=1, item_index=1, reason="lower_bound_failed")
assert b["baseline_issue"] == c["issue"] == dict(scope="case", index=0, reason="value_mismatch")
assert c["baseline_issue"]["reason"] == "schema_mismatch"
for key, items in [("regressed", [a]), ("fixed", [b]), ("failed", [a, c])]:
    page = check(dict(request, filter=key))
    assert page["items"] == items and page["summary"] == report["summary"]
    assert page["comparison"] == report["comparison"]
assert report["reason_counts"] == dict(lower_bound_failed=1, value_mismatch=1)
assert check(dict(request, filter="persistent"))["items"] == [c]
assert check(dict(request, filter="persistent"))["reason_counts"] == dict(value_mismatch=1)
assert check(dict(request, filter="fixed", reason="value_mismatch"))["items"] == [b]
assert check(dict(request, filter="regressed"))["reason_counts"] == dict(lower_bound_failed=1)
assert check(dict(request, filter="regressed", reason="value_mismatch"))["matched"] == 0
focused = dict(request, filter="failed", reason="value_mismatch", limit=1)
selected = check(focused, "--fail-on", "regression", fail=True)
assert selected["items"] == [c] and selected["reason_counts"] == report["reason_counts"]
assert selected["reason"] == "value_mismatch" and selected["summary"] == report["summary"]
assert check(dict(request, reason="missing_output"), "--fail-on", "failure", fail=True)["items"] == []
for mode in ("regression", "failure"):
    assert check(request, "--fail-on", mode, fail=True) == report
assert check(dict(request, outputs=baseline), "--fail-on", "regression")["comparison"]["regressions"] == 0
assert check(dict(request, outputs={k: good for k in baseline}), "--fail-on", "failure")["valid"]
assert check(dict(request, outputs={}), "--fail-on", "regression", fail=True)["summary"]["missing_outputs"] == 4
assert check(dict(suite=suite, outputs=outputs), "--fail-on", "regression", fail=True) is None
with tempfile.TemporaryDirectory() as temp:
    args = ["--output-eval"]
    for field in request:
        path = Path(temp) / (field + ".json")
        path.write_text(encode(request[field]))
        args.extend(["--"+field, str(path)])
    assert json.loads(run(*args)) == report
    assert json.loads(run(*args, "--filter", "failed", "--reason", "value_mismatch",
                          "--limit", "1", "--offset", "0")) == selected
    run(*args, "--reason", "missing", "--reason", "missing", fail=True)
    run(*args, "--offset", "-1", fail=True)
    assert json.loads(run(*args, "--fail-on", "regression", fail=True)) == report
    path.write_text('{}, "offset":1')
    run(*args, fail=True)
print("同分退步、共同與個別條件、失敗狀態、基準完整性及分檔輸入通過")

cases = [dict(id=str(n)) for n in range(256)]
many = dict(suite=dict(cases=cases, expect=[dict(pointer="", equals=None)]),
            outputs={str(n): None for n in range(255)}, limit=32)
first = check(many)
assert first["summary"]["passed"] == 255 and first["comparison"] is None
assert first["next_offset"] == 32 and len(first["items"]) == 32
last = check(dict(many, offset=224))
assert last["next_offset"] is None and last["items"][-1]["issue"] == dict(reason="missing_output")
assert check(dict(many, filter="failed"))["items"] == last["items"][-1:]
small = dict(suite=dict(cases=[dict(id="a", expect=[dict(pointer="", equals=9007199254740993)])]),
             outputs={"a": 9007199254740993})
assert check(small)["valid"]
assert not check(dict(small, outputs={"a": 9007199254740992}))["valid"]
missing = dict(many, outputs={}, reason="missing_output", limit=10, offset=250)
page = check(missing)
assert len(page["items"]) == 6 and page["matched"] == 256 and page["reason_counts"] == {"missing_output":256}
for bad_input in [
        dict(many, filter="persistent"), dict(request, reason=None), dict(request, reason=secret),
        dict(request, baseline={}), dict(request, baseline=None), dict(request, outputs={"額外": secret}),
        dict(request, filter="unknown"), dict(many, filter="fixed"), dict(request, offset=5),
        dict(request, limit=33), dict(request, limit=0), dict(request, extra=1),
        dict(request, suite=dict(suite, cases=cases+[{"id":"x"}])),
        dict(request, suite=dict(suite, cases=[dict(id="甲"),dict(id="甲")])),
        dict(suite=dict(cases=[dict(id="x")]), outputs={}),
        dict(suite=dict(cases=[dict(id="x", expect=[dict(pointer="~1", exists=True)])]), outputs={}),
        dict(suite=dict(cases=[dict(id="x", expect=[dict(pointer="", schema={"$ref":secret})])]), outputs={}),
        encode(small).replace('"a":9', '"a":0,"a":9'),
        encode(small).replace("9007199254740993", "9007199254740993.0"),
        encode(small)+" "*65536,
        dict(suite=dict(cases=[dict(id="x")], expect=[dict(pointer="", each="", schema={"enum":[0]*600+[1]})]),
             outputs={"x":[1]*500})]:
    assert check(bad_input, fail=True) is None
print("分頁、空值與缺漏、整數精度、重複鍵、規格、工作量與容量上限通過")

assert json.loads(run("--local-tool","output_eval",data=dict(request=encode(focused)))) == selected
args = dict(request=encode(request))
job = dict(name="output_eval", arguments=args)
assert "cli.output_eval" in run("--find-tools", "app:development.output-eval")
assert json.loads(run("--local-tool", "output_eval", data=args)) == report
assert json.loads(run("--local-tool", "--run-prompt", "output-regression", "-", data=args))["results"][0]["result"] == report
run("--local-tool", "output_eval", "--deny", "output_eval", data=args, fail=True)
rpc = dict(jsonrpc="2.0", id=2, method="tools/call", params=job)
assert json.loads(run("--local-tool", "--analysis-request", data=rpc))["result"]["structuredContent"] == report
for flag in [[], ["--defer-tools"]]:
    target = dict(name="agenticos.call", arguments=job) if flag else job
    messages = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(rpc, params=target),
                dict(method="agenticos/checkTools", id=3, params=dict(check_values=True, calls=[
                    dict(job, expect=[dict(pointer="/comparison/regressions", equals=1)])])),
                dict(method="prompts/list", id=4, params={})]
    raw = run("--mcp", "--allow", "output_eval", *flag,
              data="".join(encode(dict(m, jsonrpc="2.0"))+"\n" for m in messages))
    replies = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
    assert replies[2]["structuredContent"] == report and replies[3]["value_summary"]["all_valid"]
    assert [p["name"] for p in replies[4]["prompts"]] == ["output-regression"]
print("搜尋、GUI、CLI、範本、權限、本機 MCP 與按需載入及條件預檢通過")
