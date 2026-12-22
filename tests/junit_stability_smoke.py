"""以逐輪的獨立統計核對測試穩定度、檔案命令、MCP、工作範本及流程權限。"""
import itertools
import json
import subprocess
import sys
import tempfile
from pathlib import Path

binary = sys.argv[1]
tool, flag = "test_stability", "--test-stability"


def encode(data):
    return json.dumps(data, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=30)
    assert bool(proc.returncode) == fail, (args[:2], proc.stderr[:180])
    assert "不可回傳" not in proc.stdout + proc.stderr
    return proc.stdout


def analyze(params):
    return json.loads(run(flag, "-", data=encode(params)))


cases = {"pay": "PFE-PS", "checkout": "FPPPF-", "retry": "FPSEPF", "cache": "---PFE",
         "stock": "PPSSPP", "query": "PFPFEF", "skip": "SS---S", "late": "-----P",
         "new": "PPPPPE", "fix": "EEEEEP", "same": "FFFFFF"}
labels = dict(P="passed", E="error", S="skipped", F="failed")
parts = dict(P="", F="<failure message='不可回傳'/>", E="<failure/><error/>", S="<skipped/>")


def suite(names):
    return ('<testsuites><testsuite name="Store"><testsuite name="測試">\n' +
            "\n".join(f'<testcase name="{name}" classname="Sales" time=".123">{parts[state]}</testcase>'
                      for name, state in names if state != "-") +
            '<system-out>不可回傳</system-out></testsuite></testsuite></testsuites>')


runs = [suite([(name, steps[i]) for name, steps in cases.items()]) for i in range(6)]
req = dict(runs=runs)
report = analyze(req)
summary = report["summary"]
assert summary["total"] == len(cases) and summary["runs"] == 6
for i, counts in enumerate(report["by_run"]):
    states = "".join(seq[i] for seq in cases.values())
    assert counts == dict(passed=states.count("P"), failed=states.count("F")+states.count("E"),
                          errors=states.count("E"), skipped=states.count("S"), missing=states.count("-"))
for key, value in report["by_run"][-1].items():
    assert summary[key] == value
expected = {f: set() for f in ("unstable", "streak", "regressed", "recovered", "insufficient",
                                "missing", "failed", "skipped")}
for row in report["items"]:
    name = row["name"]
    states = cases[name]
    tested = states.replace("E", "F").replace("S", "").replace("-", "")
    changes = sum(a != b for a, b in zip(tested, tested[1:]))
    streak = len(states)-len(states.rstrip("FE"))
    flags = dict(unstable=changes >= 2, streak=streak >= 2, regressed=states[-2:] in ("PF", "PE"),
                 recovered=states[-2:] in ("FP", "EP"), insufficient=len(tested) < 2,
                 missing=states.endswith("-"), failed=streak > 0, skipped=states.endswith("S"))
    assert row["switches"] == changes and row["streak"] == streak and row["unstable"] == flags["unstable"]
    assert row["history"] == [labels.get(s, "missing") for s in states]
    assert row["duration_ms"] == [None if s == "-" else 123 for s in states]
    assert row["executed"] == len(tested)
    assert row["failure_rate_bps"] == (int(10000 * tested.count("F")/len(tested)+0.5) if tested else None)
    for line, xml, s in zip(row["lines"], runs, states):
        assert (line is None) == (s == "-")
        if line is not None:
            assert f'name="{name}"' in xml.splitlines()[line-1]
    for key in flags:
        if flags[key]:
            expected[key].add(name)
assert {r["name"] for r in report["items"]} == set(cases)
for key, names in expected.items():
    page = analyze(dict(req, filter=key))
    assert page["summary"] == summary and page["matched"] == summary[key] == len(names)
    assert {r["name"] for r in page["items"]} == names
assert analyze(dict(req, query="CaChE"))["matched"] == 1
assert analyze(dict(req, query="測試"))["matched"] == len(cases)
dupes = [suite([("A", "P"), ("A", "E")]), suite([("A", "P")])]
assert analyze(dict(runs=dupes, filter="missing"))["items"][0]["occurrence"] == 2
for bad in ([], runs[:1], runs*3, ["<testsuite/>"]*3, ["<other/>"]+runs,
            ["/tmp/不可回傳"]+runs, ["<!DOCTYPE testsuite><testsuite/>"]+runs):
    run(flag, "-", data=encode(dict(runs=bad)), fail=True)
for extra in (dict(query="none", offset=1), dict(details=True), dict(filter="wrong"), dict(limit=31)):
    run(flag, "-", data=encode(dict(req, **extra)), fail=True)
long = suite([("長"*250+str(i), "P") for i in range(28)])
offset, names = 0, []
while offset is not None:
    page = analyze(dict(runs=[long, long], offset=offset, limit=30))
    assert 0 < len(page["items"]) < 28 and len(encode(page).encode()) < 12288
    names.extend(x["name"] for x in page["items"])
    offset = page["next_offset"]
assert len(set(names)) == len(names) == 28
with tempfile.TemporaryDirectory() as folder:
    args = []
    for i, xml in enumerate(runs):
        path = Path(folder)/f"{i}.xml"
        path.write_text(xml)
        args.extend(["--run", str(path) if i != 1 else "-"])
    assert json.loads(run(flag, *args, data=runs[1])) == report
    for condition in ["failure", "unstable", "regression", "streak", "missing"]:
        result = json.loads(run(flag, *args, "--query", "nohit", "--fail-on", condition, data=runs[1], fail=True))
        assert result["summary"] == summary and result["matched"] == 0
    for extra in [["--run", "-"], ["--current", str(path)], ["--fail-on", "invalid"]]:
        assert not run(flag, *args, *extra, data=runs[1], fail=True)
    large = suite([(str(k), "F") for k in range(3000)])
    stats = json.loads(run(flag, "--run", str(path), "--run", "-", data=large))
    assert stats["summary"]["failed"] == 3000
    # 各種篩選條件彼此可重疊，用全部可見的五輪序列交叉驗證。
    sequences = ["".join(seq) for seq in itertools.product("PFE-S", repeat=5) if seq != tuple("-----")]
    inputs = []
    for index in range(5):
        path = Path(folder)/f"sequence-{index}.xml"
        path.write_text(suite([(seq, seq[index]) for seq in sequences]))
        inputs.extend(["--run", str(path)])
    stats = json.loads(run(flag, *inputs))["summary"]
    effective = [k.replace("E", "F").replace("S", "").replace("-", "") for k in sequences]
    assert stats["total"] == len(sequences) == 3124
    assert stats["insufficient"] == sum(len(v) < 2 for v in effective)
    assert stats["unstable"] == sum(sum(a != b for a, b in zip(v, v[1:])) >= 2 for v in effective)
    for key, endings in dict(streak=("FF", "FE", "EF", "EE"), failed=("F", "E"), missing=("-",),
                             regressed=("PF", "PE"), recovered=("FP", "EP"), skipped=("S",),
                             passed=("P",), errors=("E",)).items():
        assert stats[key] == sum(seq.endswith(endings) for seq in sequences)
    path = Path(folder)/"large.xml"
    path.write_text(suite([(str(i), "P") for i in range(30000)]))
    many = ["--run", str(path)] * 4
    last = json.loads(run(flag, *many, "--offset", "29999"))
    assert last["summary"]["total"] == 30000 and len(last["items"]) == 1
    assert not run(flag, *many, "--run", "-", data=suite([("extra", "P")]), fail=True)
    assert not run(flag, "--run", str(path), "--run", "-", data=suite([("A", "P")]*30001), fail=True)
print("3,124 種序列、120,000 筆案例、連敗、缺測、同名、長列分頁、檔案模式及五項退出條件通過")
for q in ["測試穩定度", "flaky tests", "テストの安定性", "테스트 안정성", "app:development.test-stability"]:
    matches = json.loads(run("--find-tools", q, "--limit", "1", "--json"))["matches"]
    assert matches[0]["tool"]["name"] == tool, q
args = dict(request=encode(req))
call = dict(name=tool, arguments=args)
assert json.loads(run("--local-tool", tool, data=encode(args))) == report
assert json.loads(run("--local-tool", "--describe", tool))["annotations"] == dict(
    readOnlyHint=True, destructiveHint=False, openWorldHint=False)
for mode in [["--allow", tool], ["--allow", tool, "--defer-tools"], ["--desktop-agent"]]:
    params = dict(name="agenticos.call", arguments=call) if "--defer-tools" in mode else call
    wire = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(method="tools/call", id=2, params=params)]
    reply = run("--mcp", *mode, data="".join(encode(dict(jsonrpc="2.0", **m))+"\n" for m in wire))
    assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"] == report
for option in ["--allow", "--deny"]:
    message = dict(jsonrpc="2.0", id=2, method="tools/call", params=call)
    result = json.loads(run("--local-tool", "--analysis-request", option, tool, data=encode(message)))["result"]
    if option == "--allow":
        assert result["structuredContent"] == report
    else:
        assert result["isError"] and "structuredContent" not in result
flow = dict(calls=[call], outputs={"反覆變化": {"from": 0, "pointer": "/summary/unstable"}})
assert json.loads(run("--local-tool", "--calculate-flow", data=encode(flow)))["result"] == {"反覆變化": summary["unstable"]}
prompt = json.loads(run("--local-tool", "--run-prompt", "test-stability", "-", "--allow", tool, data=encode(args)))
assert prompt["results"][0]["result"] == report
print("四語搜尋、桌面授權、CLI、一般與延後 MCP、桌面 Agent、範本與純計算流程一致")
