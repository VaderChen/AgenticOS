"""比對工具輸出的逐行擷取、原始位元組和本機檔案入口。"""
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile

cli = sys.argv[1] if len(sys.argv) > 1 else "target/debug/agenticos"


def transform(steps, data=b"", *paths, ok=True):
    proc = subprocess.run([cli, "--transform", json.dumps(steps), *paths],
                          input=data, capture_output=True, timeout=10)
    assert (proc.returncode == 0) == ok, (steps, proc.stderr)
    if not ok:
        assert not proc.stdout
    return proc.stdout


with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "記錄 1.txt"
    path.write_bytes(b"first\r\nnext\nlast")
    assert transform([{"op": "lines", "start": 2}], b"", path) == b"next\nlast"

rng = random.Random(31)
for case in range(80):
    rows = [rng.choice(["錯誤", "error", "(ERROR)", "", "日誌 🗂", "略過"]) +
            rng.choice(["\r\n", "\n"]) for _ in range(40)]
    rows.append("error 結束")
    source = json.dumps({"stdout": "".join(rows)}, ensure_ascii=False).encode()
    start = rng.randint(1, 42)
    end = rng.randint(start, 45)
    before = rng.randrange(4)
    after = rng.randrange(4)
    folded = case % 2 == 0
    numbered = case % 3 == 0
    match = rng.choice(["error", "錯誤", "🗂", "找不到"])
    indices = set()
    for number, text in enumerate(rows, 1):
        if start <= number <= end and match in (text.lower() if folded else text):
            indices.update(range(max(start, number-before), min(end, len(rows), number+after)+1))
    expected = "".join((f"{n}\t" if numbered else "") + rows[n-1] for n in sorted(indices))
    steps = [{"op": "select", "pointer": "/stdout"},
             {"op": "lines", "contains": match, "start": start, "end": end,
              "before": before, "after": after, "ignore_case": folded, "numbered": numbered}]
    assert transform(steps, source) == expected.encode(), case

transform([{"op": "lines", "numbered": True}], b"\n" * 262144, ok=False)
transform([{"op": "lines", "start": 0}], b"text", ok=False)
for query in ["工具結果關鍵字前後文", "extract lines from tool output",
              "ツール出力から行を抽出", "도구 출력 줄 추출"]:
    found = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
    assert json.loads(found)["matches"][0]["tool"]["name"] == "transform_tool_result", query
print("檔案、80 組前後文、輸出限制及四語工具搜尋通過")
