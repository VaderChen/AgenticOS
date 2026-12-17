"""以獨立的高精度排序交叉核對排名、同分順序與輸入邊界。"""
import json
import random
import subprocess
import sys
from decimal import Decimal

binary = sys.argv[1]


def run(data, step, valid=True):
    process = subprocess.run([binary, "--transform", json.dumps([step])],
                             input=data, capture_output=True, text=True, timeout=15)
    assert (process.returncode == 0) == valid, (step, process.stderr)
    if valid:
        return json.loads(process.stdout)
    assert not process.stdout


rng = random.Random(432)
rows = [{"id": i, "k": {"a/b": str(Decimal(rng.randrange(-12, 13)) / 100)},
         "label": rng.choice(["乙", "甲", "A", "a", "⚙️", "a\nb"])} for i in range(1400)]
rows.extend({"id": len(rows), "k": {"a/b": n}, "label": "甲"}
            for n in [2**64 + 1, 2**64, "-0", "+0.000", "0.00"])
array = json.dumps(rows, ensure_ascii=False)
lines = "\r\n\n".join(json.dumps({"items": rows[i:i+25]}) for i in range(0, len(rows), 25))
for ascending in [False, True]:
    for text in [False, True]:
        def key(row):
            return row["label"] if text else Decimal(row["k"]["a/b"])

        ordered = sorted(rows, key=key, reverse=not ascending)
        for limit in [1, 8, 256, 4096]:
            step = dict(op="rank", limit=limit, pointer="/label" if text else "/k/a~1b",
                        text=text, ascending=ascending)
            assert run(array, step) == ordered[:limit]
            batch = dict(step, rows_pointer="/items")
            batch["from"] = "jsonl"
            assert run(lines, batch) == ordered[:limit]
run(lines + '\n{"items":[{}]}', dict(batch, limit=1), False)
step = dict(op="rank", pointer="", limit=3)
assert run("[]", step) == []
assert run("[" + "0," * 131069 + "1,2]", step) == [2, 1, 0]
for term in ["工具結果排名", "rank tool results", "ツール結果の順位", "도구 결과 순위"]:
    output = subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"])
    assert json.loads(output)["matches"][0]["tool"]["name"] == "transform_tool_result"
print("排名與 Python 交叉比對、同分順序、JSONL、十進位精度、接近 256 KiB 的輸入及四語探索通過")

# 跨 JSONL 各行取每組前幾筆，組別按首次出現，同分維持來源順序。
for ascending in [True, False]:
    for limit in [1, 4, 500]:
        step = dict(op="rank", group_pointer="/label", pointer="/k/a~1b", ascending=ascending, limit=limit)
        groups = {}
        for row in rows:
            groups.setdefault(row["label"], []).append(row)
        expected = []
        for group in groups.values():
            expected.extend(sorted(group, key=lambda row: Decimal(row["k"]["a/b"]), reverse=not ascending)[:limit])
        assert run(array, step) == expected
        assert run(lines, dict(step, rows_pointer="/items", **{"from": "jsonl"})) == expected
step = dict(op="rank", group_pointer="/g", pointer="/k", limit=1)
data = r'[{"g":"a","k":1},{"g":1,"k":3},{"g":"1","k":2},{"g":"\u0061","k":7},{"g":null,"k":0}]'
assert [r["k"] for r in run(data, step)] == [7, 3, 2, 0]
for end in ['{"k":0}', '{"g":[],"k":0}', '{"g":{},"k":0}', '{"g":1,"g":2,"k":0}']:
    run(data[:-1] + ',' + end + ']', step, False)
run("[]", dict(step, group_pointer="bad"), False)
step = dict(op="rank", group_pointer="", pointer="", limit=1)
assert run(json.dumps(list(range(4096))), step) == list(range(4096))
run(json.dumps(list(range(4097))), step, False)
for term in ["工具結果分組排名", "top rows per group", "グループ別順位", "그룹별 순위"]:
    output = subprocess.check_output([binary, "--find-tools", term, "--limit", "1", "--json"])
    assert json.loads(output)["matches"][0]["tool"]["name"] == "transform_tool_result"
print("分組排名、群組順序、同分、型別、跳脫字元、容量與四語探索通過")
