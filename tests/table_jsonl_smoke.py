"""驗證表格工具 JSONL 的檔案、CLI、轉換流程及本機 MCP 介面。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def call(args, body=""):
    return subprocess.check_output([sys.argv[1], *args], input=body.encode(), env=env, timeout=12).decode()


source = '\ufeff{"店":"北","編號":9007199254740993}\r\n\t\n{"店":"南","值":1e999}'
csv = "店,編號,值\n北,9007199254740993,\n南,,1e999"
lines = '{"店":"北","編號":"9007199254740993","值":""}\n{"店":"南","編號":"","值":"1e999"}'
query = {"filter": {"column": 1, "equals": "南"}, "columns": [1, 3]}
join = {"left": [1], "right": [1], "mode": "left"}
with tempfile.TemporaryDirectory() as home:
    env = {"HOME": home, "PATH": "/usr/bin:/bin"}
    assert call(["--table", "jsonl", "csv"], source) == csv
    assert call(["--table", "csv", "jsonl"], csv) == lines
    assert call(["--table", "jsonl", "csv", "--query", json.dumps(query)], source) == "店,值\n南,1e999"
    steps = [{"op": "table", "from": "jsonl", "to": "csv", "action": "convert"}]
    assert call(["--transform", json.dumps(steps)], source) == csv
    for ext in ["jsonl", "NDJSON"]:
        path = str(Path(home) / ("報表." + ext))
        save = ["--files", "--ui", "table-copy", path, "jsonl", str(len(lines.encode()))]
        assert call(save, lines).startswith("S\t")
        assert call(save, lines).startswith("E\t")
        assert call(["--files", "--ui", "table-read", path]).split("\n", 3)[-1] == lines
    cases = [
        ("table_tools", dict(action="convert"), csv),
        ("table_query", dict(query=json.dumps(query)), "店,值\n南,1e999"),
        ("table_join", dict(lookup_format="jsonl", lookup='{"店":"北","區":"甲"}', join=json.dumps(join)),
         "店,編號,值,區\n北,9007199254740993,,甲\n南,,1e999,"),
    ]
    for deferred in [False, True]:
        requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                    dict(method="notifications/initialized")]
        for i, (name, args, expected) in enumerate(cases, 2):
            params = {"name": name, "arguments": {"from": "jsonl", "to": "csv", "text": source, **args}}
            if deferred:
                params = dict(name="agenticos.call", arguments=params)
            requests.append(dict(id=i, method="tools/call", params=params))
        body = "".join(json.dumps(dict(jsonrpc="2.0", **r)) + "\n" for r in requests)
        flags = ["--mcp", "--allow", "table_tools,table_query,table_join"]
        output = call(flags + (["--defer-tools"] if deferred else []), body)
        replies = {r["id"]: r for r in map(json.loads, output.splitlines())}
        for i, (name, _, expected) in enumerate(cases, 2):
            assert replies[i]["result"]["structuredContent"]["text"] == expected, name
print("JSONL 檔案往返、命令列、轉換流程、直接和按需 MCP 均通過")
