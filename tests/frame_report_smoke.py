"""核對時間順序、分位數、超時區段和本機工具介面。"""
import json
import itertools
import random
import subprocess
import sys

binary = sys.argv[1]
data = dict(source="desktop_submit", refresh_millihertz=60000,
            samples_us=[1000, 17000, 20000, 16666, 34000, 34000])


def cli(request, valid=True):
    result = subprocess.run([binary, "--frame-report", "-"], text=True,
                            input=json.dumps(request), capture_output=True, timeout=8)
    assert (result.returncode == 0) == valid, result
    if valid:
        return json.loads(result.stdout)


expected = cli(data)
assert expected == dict(data, slowest_5pct=dict(count=1,cutoff_us=34000,mean_us=34000), adjacent=dict(p95_us=17334,max_us=17334,peak_at=5), period_counts=[2,2,2,0], budget_us=16666, count=6, longest_run=2, max_us=34000,
                        over_budget=4, p50_us=17000, p95_us=34000, p99_us=34000, peak_at=5, run_start=2,
                        excess_us=38336, top_overruns=[
                            dict(start=5, end=6, peak_at=5, excess_us=34668),
                            dict(start=2, end=3, peak_at=3, excess_us=3668)])
assert cli(expected) == expected
unknown = cli(dict(data, refresh_millihertz=0))
assert all(unknown[k] is None for k in ["period_counts", "budget_us", "over_budget", "longest_run", "run_start", "excess_us", "top_overruns"])
within = cli(dict(data, samples_us=[16666]))
assert within["adjacent"] is None
assert cli(dict(data,baseline=within))["comparison"]["adjacent_p95_delta_us"] is None
assert cli(dict(data,samples_us=[7,7,7]))["adjacent"]==dict(peak_at=2,max_us=0,p95_us=0)
assert cli(dict(data,samples_us=[8000,1000,8000]))["adjacent"]==dict(peak_at=2,max_us=7000,p95_us=7000)
assert cli(dict(data,samples_us=[0]*20+[86400000000]))["adjacent"]==dict(peak_at=21,max_us=86400000000,p95_us=0)
assert within["over_budget"] == within["excess_us"] == 0 and within["top_overruns"] == []
ties = cli(dict(data, samples_us=[16667, 16666]*1023+[86400000000, 86400000000]))
assert [v["start"] for v in ties["top_overruns"]] == [2047, 1, 3, 5, 7]
assert ties["excess_us"] == 1023+2*(86400000000-16666)
assert ties["top_overruns"][0]["end"] == 2048
assert cli(ties) == ties
assert cli(dict(data, samples_us=[16667]*2048))["longest_run"] == 2048
assert cli(dict(data, source="webview_interval", samples_us=list(range(1,101))))["p99_us"] == 99
for bad in [[], [-1], [True], [1]*2049, [86400000001], [1.1], ["1"]]:
    cli(dict(data, samples_us=bad), False)
cli(dict(data, refresh_millihertz=999), False)
# 以逐段分組後全排序的獨立算法，核對只保留前五段的串流統計。
rng = random.Random(20261218)
for hz in (1000, 59940, 60000, 120000, 1000000):
    budget = 10**9 // hz
    values = [rng.randrange(2 * budget) for _ in range(2048)]
    result = cli(dict(data, samples_us=values, refresh_millihertz=hz))
    # 直接以毫赫茲乘積驗證整數邊界，避免截短一個週期後再相乘。
    edges = [k * 10**9 // hz + d for k in (1,2,3) for d in (0,1)]
    probe = cli(dict(data, samples_us=edges, refresh_millihertz=hz))
    assert probe["period_counts"] == [1,2,2,1]
    assert sum(result["period_counts"][1:]) == result["over_budget"]
    groups = []
    for above, rows in itertools.groupby(enumerate(values, 1), lambda row: row[1] > budget):
        if above:
            segment = list(rows)
            groups.append(dict(start=segment[0][0], end=segment[-1][0],
                               peak_at=max(segment, key=lambda row: row[1])[0],
                               excess_us=sum(v - budget for _, v in segment)))
    assert result["excess_us"] == sum(g["excess_us"] for g in groups)
    assert result["top_overruns"] == sorted(groups, key=lambda g: -g["excess_us"])[:5]
    assert result["peak_at"] == values.index(max(values)) + 1
args = dict(request=json.dumps(data))
call = dict(name="frame_report", arguments=args)
assert json.loads(subprocess.check_output([binary, "--local-tool", "frame_report", json.dumps(args)])) == expected
plan = dict(check_values=True, calls=[dict(call, expect=[dict(pointer="/slowest_5pct/mean_us",equals=34000),dict(pointer="/adjacent/max_us", equals=17334),dict(pointer="/longest_run", equals=2), dict(pointer="/top_overruns/0/excess_us", equals=34668)])])
report = subprocess.check_output([binary, "--local-tool", "--check-batch", "--strict"], input=json.dumps(plan), text=True)
assert json.loads(report)["value_summary"]["all_valid"]
msgs = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
raw = subprocess.check_output([binary, "--mcp", "--allow", "frame_report"], text=True,
                              input="".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in msgs), timeout=8)
assert json.loads(raw.splitlines()[-1])["result"]["structuredContent"] == expected, raw[-300:]
print("畫格分析 CLI、MCP、預檢、分位數、未知更新率和資料界限通過")

baseline = dict(data, samples_us=[10000, 11000, 22000])
comparison = cli(dict(data, baseline=baseline))
assert comparison["comparison"] == dict(baseline_count=3,slowest_5pct_mean_delta_us=12000, adjacent_p95_delta_us=6334, p50_delta_us=6000,
    p95_delta_us=12000, p99_delta_us=12000, max_delta_us=12000, over_budget_delta_bps=3334)
assert cli(comparison) == comparison
reverse = cli(dict(baseline, baseline=expected))
for field, value in comparison["comparison"].items():
    if field != "baseline_count":
        assert reverse["comparison"][field] == -value
assert cli(dict(unknown,baseline=unknown))["comparison"]["over_budget_delta_bps"] is None
for bad in [dict(baseline, source="webview_interval"), dict(baseline, refresh_millihertz=120000),
            dict(baseline,samples_us=[]),dict(baseline,samples_us=[-1]),dict(baseline,samples_us=[1]*2049)]:
    cli(dict(data, baseline=bad), False)
call["arguments"]["request"] = json.dumps(dict(data,baseline=baseline))
flow = dict(calls=[call],outputs={"delta":{"from":0,"pointer":"/comparison/p95_delta_us"}})
msgs.append(dict(id=3, method="tools/call", params=dict(name="desktop.calculate_flow",
    arguments=dict(request=json.dumps(flow)))))
raw = subprocess.check_output([binary, "--mcp", "--desktop-agent"], text=True,
    input="".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in msgs),timeout=8)
results = {m["id"]:m["result"]["structuredContent"] for m in map(json.loads,raw.splitlines()) if m.get("id") in (2,3)}
assert results[2] == comparison and results[3]["result"] == {"delta":12000}
print("不同樣本數、雙向差值、來源與頻率限制及桌面 Agent 多步比較通過")

# 不同長度與極值，獨立以每組取樣的超時筆數計算基點。
rng = random.Random(1802)
for hz in [0,1000,59940,60000,120000,1000000]:
    for size in [1,20,21,32,199,2048]:
        values = [rng.randrange(0,50000) for _ in range(size)]
        prior = [rng.randrange(0,50000) for _ in range(2049-size)]
        values[-1] = 86400000000
        result = cli(dict(data, refresh_millihertz=hz, samples_us=values,
                          baseline=dict(data, refresh_millihertz=hz, samples_us=prior)))
        def tail(seq):
            rows = sorted(seq,reverse=True)[:(len(seq)+19)//20]
            return dict(count=len(rows),cutoff_us=min(rows),mean_us=(2*sum(rows)+len(rows))//(2*len(rows)))
        assert result["slowest_5pct"]==tail(values)
        assert result["comparison"]["slowest_5pct_mean_delta_us"]==tail(values)["mean_us"]-tail(prior)["mean_us"]
        if hz:
            bins = [0]*4
            for v in values:
                bins[sum(v*hz > k*10**9 for k in (1,2,3))] += 1
            assert result["period_counts"] == bins
        change = result["comparison"]
        def percentile(items, percent):
            return sorted(items)[(len(items)*percent+99)//100-1]
        for metric, percent in [("p50",50),("p95",95),("p99",99),("max",100)]:
            assert change[metric+"_delta_us"] == percentile(values,percent)-percentile(prior,percent)
        def adjacent(items):
            gaps=[abs(b-a) for a,b in zip(items,items[1:])]
            if not gaps:
                return None
            return dict(p95_us=percentile(gaps,95),max_us=max(gaps),peak_at=gaps.index(max(gaps))+2)
        a,b=adjacent(values),adjacent(prior)
        assert result["adjacent"]==a
        assert change["adjacent_p95_delta_us"]==(a["p95_us"]-b["p95_us"] if a and b else None)
        def rate(items):
            late = sum(x*hz > 1000000000 for x in items)
            return (20000*late+len(items))//(2*len(items))
        assert change["over_budget_delta_bps"] == (rate(values)-rate(prior) if hz else None)
print("36 組更新率、極值與不同長度的比較通過")
