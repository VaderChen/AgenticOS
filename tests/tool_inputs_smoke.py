"""以本機實際可用的 CLI 目錄逐項核對 inputs: 結果、順序與跨頁完整性。"""
import json
import subprocess
import sys


def lookup(query):
    rows = []
    while True:
        page = json.loads(subprocess.check_output(
            [sys.argv[1], "--find-tools", query, "--json", "--limit", "16",
             "--offset", str(len(rows))], timeout=15))
        rows.extend(page["matches"])
        if not page["more"]:
            assert page["next_offset"] is None
            return rows
        assert page["matches"] and page["next_offset"] == len(rows)


catalog = lookup("options:cli:")
assert catalog and len({row["id"] for row in catalog}) == len(catalog)
for spec in ["text", "request", "mode=sort,text,pointer", "mode=regex,path,filter,offset,limit",
             "path,text,request,mode,query,units,offset,limit"]:
    fields = {k: v for k, _, v in (pair.partition("=") for pair in spec.split(","))}
    expected = [row["id"] for row in catalog if row["options"] and all(
        k in fields and (not fields[k] or fields[k] in opts) for k, opts in row["options"].items())]
    actual = lookup("ids:cli:inputs:" + spec)
    assert expected == actual, (spec, expected, actual)
    print(spec, len(actual))
print("目錄逐項比對通過", len(catalog))
