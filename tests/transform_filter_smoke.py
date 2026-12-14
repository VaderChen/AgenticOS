"""用 Python 逐筆核對本機 JSON 與 JSONL 篩選，含大整數及巢狀欄位。"""
import json
import operator
import subprocess
import sys
from decimal import Decimal

binary = sys.argv[1]


def run(source, steps, valid=True):
    p = subprocess.run([binary, "--transform", json.dumps(steps)], input=source,
                       capture_output=True, text=True, timeout=15)
    assert (p.returncode == 0) == valid, (steps, p.stderr)
    if valid:
        return json.loads(p.stdout)
    assert not p.stdout


rows = [{"id": 2**64+i, "part": {"a/b": ["北\n區", "北區", "東區", "⚙️"][i % 4]},
         "amount": str(Decimal(i-30)/100)} for i in range(100)]
data = json.dumps(rows, ensure_ascii=False)
for test, fn in [("num_eq", operator.eq), ("num_ne", operator.ne), ("gt", operator.gt),
                 ("gte", operator.ge), ("lt", operator.lt), ("lte", operator.le)]:
    for key, value in (("id", str(2**64+18)), ("amount", "-0.0800")):
        step = dict(op="filter", pointer="/"+key, test=test, value=value)
        assert run(data, [step]) == [r for r in rows if fn(Decimal(r[key]), Decimal(value))]
lines = "\r\n\n".join(json.dumps({"items": rows[n:n+10]}) for n in range(0, 100, 10))
for test, fn in [("eq", operator.eq), ("ne", operator.ne), ("contains", operator.contains),
                 ("starts_with", str.startswith), ("ends_with", str.endswith)]:
    word = {"eq":"北區", "ne":"北區", "contains":"\n", "starts_with":"北", "ends_with":"區"}[test]
    step = {"op":"filter", "from":"jsonl", "rows_pointer":"/items", "pointer":"/part/a~1b",
            "test":test, "value":word}
    assert run(lines, [step]) == [r for r in rows if fn(r["part"]["a/b"], word)]
run(lines+"\n{", [step], False)
for term in ["篩選工具結果", "filter tool results", "ツール結果を絞り込む", "도구 결과 필터링"]:
    result = subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"], text=True)
    assert json.loads(result)["matches"][0]["tool"]["name"] == "transform_tool_result"
print("11 種條件、大整數、小數、JSONL 巢狀取值、錯誤隔離與四語探索通過")
