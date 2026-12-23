"""用獨立分數運算核對方案評比、整合工作流程及本機 MCP。"""
from fractions import Fraction
from pathlib import Path
from random import Random
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "decision_matrix"


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:240])
    if fail:
        assert not proc.stdout and "私人測試資料" not in proc.stderr
    return proc.stdout


def evaluate(request):
    return json.loads(run("--decision-matrix", "-", data=encode(request)))


def rounded(value, digits=4):
    unit = 10**digits
    return Fraction(int(value * unit + Fraction(1, 2)), unit)


def verify(rules, data, only=False, limit=13):
    expected = []
    weights = sum(Fraction(row[1]) for row in rules)
    for number, (name, *raw) in enumerate(data, 1):
        parts, blocked = [], []
        for v, spec in zip(raw, rules):
            v = Fraction(v)
            weight, start, end = map(Fraction, spec[1:4])
            part = min(1, max(0, (v-start)/(end-start)))
            parts.append(rounded(100*part, 6)*weight/weights)
            if len(spec) == 5 and spec[4]:
                if (v-Fraction(spec[4]))*(end-start) < 0:
                    blocked.append(spec[0])
        expected.append(dict(row=number, name=name, score=rounded(sum(parts)), values=raw,
                             points=list(map(rounded, parts)), blocked=blocked))
    eligible = [item for item in expected if not item["blocked"]]
    leaders = [item["name"] for item in eligible if item["score"] == max(x["score"] for x in eligible)]
    for item in expected:
        item["rank"] = None if item["blocked"] else 1 + sum(other["score"] > item["score"] for other in eligible)
    wanted = sorted(eligible if only else expected, key=lambda x: (bool(x["blocked"]), -x["score"]))
    actual = []
    while True:
        req = dict(criteria=rules,rows=data,eligible_only=only,offset=len(actual),limit=limit)
        page = evaluate(req)
        assert page["total"] == len(expected) and page["eligible"] == len(eligible)
        assert page["rejected"] == len(expected)-len(eligible)
        assert page["leaders"] == len(leaders)
        assert page["winner"] == (leaders[0] if len(leaders)==1 else None)
        assert page["criteria"] == [m[0] for m in rules]
        assert page["groups"] == len(wanted) and page["offset"] == len(actual)
        assert (Fraction(page["best_score"]) if eligible else page["best_score"]) == max((x["score"] for x in eligible),default=None)
        assert len(encode(page).encode()) + 37 < 16384
        assert len(page["items"]) == min(page["page_size"],len(wanted)-len(actual))
        for item in page["items"]:
            item["score"] = Fraction(item["score"])
            item["points"] = list(map(Fraction, item["points"]))
            actual.append(item)
        if page["next_offset"] is None:
            break
        assert page["next_offset"] == len(actual) and page["items"]
    assert actual == wanted
    return actual


rng=Random(1862)
for n in range(25):
    rules=[]
    for i in range(rng.randint(1,10)):
        x,y=rng.sample(range(-30,30),2)
        rules.append([str(i),str(rng.randint(1,999)/10),str(x),str(y)] +
                     ([str(rng.randint(-28,28))] if i%3==1 else []))
    data=[[f"方案{k}"]+[str(rng.randint(-50,50)) for _ in rules] for k in range(19)]
    verify(rules,data,n%2==0)
verify([["成本","1","10","-10","0"]], [["A","-2"],["B","-2"],["C","0"],["D","1"]],limit=1)
verify([["指標","0.0001","0","1","1"]],[["a","0"],["b","-1"]],True)
verify([["值","1","0","2"]],[[str(i),str(i)] for i in range(256)],limit=50)
q=dict(criteria="品質\t60\t60\t100\t80\n延遲\t40\t900\t100\t500",rows="甲\t92\t300\n乙\t99\t550")
expected=evaluate(q)
assert expected["winner"]=="甲" and expected["best_score"]=="78.0000" and expected["items"][1]["blocked"]==["延遲"]
assert evaluate(dict(q,rows=q["rows"]+"\n丙\t60\t999"))["items"][0]==expected["items"][0]
assert json.loads(run("--decision-matrix",encode(q)))==expected
for bad in [dict(limit=0),dict(limit=51),dict(offset=3),dict(eligible_only=1),dict(私人測試資料=True),
            dict(rows="私人測試資料\t1"),dict(rows="a\t1\t2\t3"),dict(rows="a\t1\t2\na\t2\t3"),
            dict(rows=[["a\tb","1","2"]]),dict(rows=[["a","2","1\nb"]]),dict(rows=[]),
            dict(rows="x"*65536),dict(criteria="n\t1\t0\t0"),dict(criteria="n\t0\t0\t1"),
            dict(criteria="n\t1\t1\t2\nn\t1\t1\t2"),dict(criteria="n\t1\t1\t2\t4\t5"),
            dict(criteria=[[str(i),"1","0","1"] for i in range(11)]),
            dict(rows=[[str(i),"1","2"] for i in range(257)])]+[
            dict(rows="a\t1\t"+v) for v in ["1.00001","- 1","1e2","NaN","1000000000","∞","2.","--1"]]:
    run("--decision-matrix",data=encode(dict(q,**bad)),fail=True)
print("分數、上下限、並列、拒絕、256 個方案、固定端點及輸入限制通過")
for query in ["方案評比","Decision Matrix","選択肢の比較","대안 평가","app:office.decision-matrix"]:
    assert json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"][0]["tool"]["name"]==tool,query
args = dict(request=encode(q))
call = dict(name=tool, arguments=args)
assert json.loads(run("--local-tool",tool,data=encode(args))) == expected
msg = dict(jsonrpc="2.0",id=3,method="tools/call",params=call)
for flag in ["--allow","--deny"]:
    result = json.loads(run("--local-tool","--analysis-request",flag,tool,data=encode(msg)))["result"]
    if flag == "--allow":
        assert result["structuredContent"] == expected
    else:
        assert result["isError"] and "structuredContent" not in result
for mode in [["--allow",tool], ["--allow",tool,"--defer-tools"], ["--desktop-agent"]]:
    params = dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire = [dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),dict(method="tools/list",id=2),
            dict(method="tools/call",id=3,params=params)]
    reply = run("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    listing, report = [json.loads(line)["result"] for line in reply.splitlines()[-2:]]
    if mode == ["--allow",tool]:
        assert [t["name"] for t in listing["tools"]] == [tool]
    assert report["structuredContent"] == expected
flow=json.loads((Path(__file__).resolve().parents[1]/"apps/decision-matrix/model-flow.json").read_text())
def run_flow(plan):
    return json.loads(run("--local-tool","--calculate-flow",data=encode(plan)))
want=run_flow(flow)["result"]
assert want["摘要"]=={"首選":"模型丙","合格數":2,"第一名人數":1}
assert want["評比"][-1]["未達標"]==["延遲 ms"]
flow["calls"][1]["arguments"]["request"]["json"]["limit"]=1
assert run_flow(flow)["result"]==want
assert run_flow(dict(flow,plan_only=True))["plan_only"]
print("四語查詢、CLI、分析權限、MCP、延遲載入、跨頁工作流程和預檢通過")
