"""以精確十進位逐筆計數，獨立驗證四種分區名次與分頁。"""
import json
import random
import subprocess
import sys
from collections import defaultdict
from decimal import Decimal


def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], text=True, input=data, timeout=15)


rng = random.Random(27)
choices = ["", " ", "-0", "0", "1.00", "1", "-.1", "9007199254740993", "9007199254740992"]
choices.extend(str(n) for n in range(-25, 25))
rows = [(str(i % 37), rng.choice(choices)) for i in range(2400)]
groups = defaultdict(list)
for group, text in rows:
    if text.strip():
        groups[group].append(Decimal(text))
spec = dict(partition_by=[1], rank=[2], dense_rank=[2], rank_asc=[2], dense_rank_asc=[2])
source = "\n".join(",".join(row) for row in rows)
expected = []
for group, text in rows:
    ranks = [""] * 4
    if text.strip():
        v = Decimal(text)
        values = groups[group]
        ranks = [str(1 + sum(x > v if desc else x < v for x in pool))
                 for desc in (True, False) for pool in (values, set(values))]
    expected.append(",".join([group, text, *ranks]))
assert run("--table", "csv", "csv", "--query", json.dumps(spec), data=source).splitlines() == expected
spec.update(offset=173, limit=31)
page = "\n".join(expected[173:204])
args = dict(text=source, query=json.dumps(spec), **{"from": "csv", "to": "csv"})
assert json.loads(run("--local-tool", "table_query", "-", data=json.dumps(args)))["text"] == page
assert json.loads(run("--find-tools", "升冪排名", "--json"))["matches"][0]["tool"]["name"] == "table_query"
for deferred in (False, True):
    call = dict(name="table_query", arguments=args)
    msgs = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call", params=dict(name="agenticos.call", arguments=call) if deferred else call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in msgs)
    reply = run("--mcp", "--allow", "table_query", *(["--defer-tools"] if deferred else []), data=wire)
    assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"]["text"] == page
print("表格排名 2400 列、37 組、雙向名次、分頁、CLI、直接與延遲 MCP 通過")
