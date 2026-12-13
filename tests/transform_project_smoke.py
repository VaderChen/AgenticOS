"""驗證 CLI 批次取欄、串接表格、失敗不輸出及四語工具查詢。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

cli = sys.argv[1] if len(sys.argv) > 1 else "target/debug/agenticos"


def transform(steps, data=b"", *paths, ok=True):
    result = subprocess.run([cli, "--transform", json.dumps(steps), *paths],
                            input=data, capture_output=True, timeout=20)
    assert (result.returncode == 0) == ok, (steps, result.stderr)
    if not ok:
        assert not result.stdout
    return result.stdout


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode()


rows = [{"info": {"x/y": [2**63+i, "資料, " + str(i)]}, "skip": "略過"} for i in range(500)]
expected = [{"編號": i["info"]["x/y"][0], '欄"名': i["info"]["x/y"][1]} for i in rows]
project = {"op": "project", "fields": [
    {"name": "編號", "pointer": "/info/x~1y/0"},
    {"name": '欄"名', "pointer": "/info/x~1y/1"},
]}
assert transform([project], encode(rows)) == encode(expected)
lines = b"\r\n\n".join(map(encode, rows))
with TemporaryDirectory() as tmp:
    file = Path(tmp) / "測試.jsonl"
    file.write_bytes(lines)
    assert transform([dict(project, **{"from": "jsonl"})], b"", file) == encode(expected)
table = {"op": "table", "from": "records", "to": "csv", "action": "convert"}
csv = transform([project, table], encode(rows[:1])).decode().splitlines()
assert csv == ['編號,"欄""名"', '9223372036854775808,"資料, 0"'], csv
for bad in [rows + [{}], rows + [None], {"data": rows}]:
    transform([project], encode(bad), ok=False)
for count in [0, 16, 17]:
    fields = [{"name": str(i), "pointer": ""} for i in range(count)]
    output = transform([dict(project, fields=fields)], b"[42]", ok=count == 16)
    if output:
        assert len(json.loads(output)[0]) == 16

limit = 256 * 1024
one = {"op": "project", "fields": [{"name": "v", "pointer": ""}]}
value = "x" * (limit - len(encode([{"v": ""}])))
assert len(transform([one], encode([value]))) == limit
transform([one], encode([value + "x"]), ok=False)
for query in ["工具結果批次取欄", "extract JSONL fields", "JSON 配列の列抽出", "JSON 배열 필드 추출"]:
    found = subprocess.check_output([cli, "--find-tools", query, "--limit", "1", "--json"])
    assert json.loads(found)["matches"][0]["tool"]["name"] == "transform_tool_result", query
print("500 筆 JSON 與 JSONL、CSV 串接、欄數及容量上限、四語搜尋通過")
