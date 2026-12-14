"""同一份訂單和價格表，核對 CLI、轉換流程與 MCP 的來源欄和鍵值順序。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]
main = "品號,說明,店\n01,甲,A\n01,乙,A\n1,丙,B\n,丁,A"
lookup = "店\t品號\t價格\nA\t01\t9\nB\t01\t8\nA\t\t3"
header = "品號,說明,店,價格,_source"
matched = ["01,甲,A,9,both", "01,乙,A,9,both"]
left = ["1,丙,B,,left", ",丁,A,,left"]
right = ["01,,B,8,right", ",,A,3,right"]


def run(*args, data=main):
    return subprocess.check_output([binary, *args], input=data, text=True, timeout=10)


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "價格.tsv"
    path.write_text(lookup)
    for mode, rows in (("full", matched + left + right), ("right", matched + right),
                       ("unmatched", left + right), ("left", matched + left), ("inner", matched)):
        expected = "\n".join([header, *rows])
        spec = dict(left=[1, 3], right=[2, 1], mode=mode, source=True)
        raw = json.dumps(spec)
        assert run("--table", "csv", "csv", "--join", "tsv", path, raw) == expected
        params = {"from": "csv", "to": "csv", "lookup": lookup, "lookup_format": "tsv"}
        step = dict(params, op="table_join", join=spec)
        assert run("--transform", json.dumps([step])) == expected
        args = dict(params, text=main, join=raw)
        messages = [
            dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call", params=dict(name="table_join", arguments=args)),
        ]
        wire = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
        result = json.loads(run("--mcp", "--allow", "table_join", data=wire).splitlines()[-1])["result"]
        assert result["structuredContent"] == dict(text=expected, rows=len(rows)+1, columns=5), result
        print(mode, "CLI、轉換與 MCP 一致")
