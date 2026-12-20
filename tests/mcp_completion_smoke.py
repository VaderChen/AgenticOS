"""核對 CLI 與 MCP 的補全值、連線政策及 JSON Pointer。"""
import json
import subprocess
import sys

binary = sys.argv[1]
method = "completion/complete"


def tool(prefix):
    return {"ref": {"type": "ref/resource", "uri": "agenticos://mcp/tools/{name}"},
            "argument": {"name": "name", "value": prefix}}


def prompt(name, field, prefix="", **context):
    return {"ref": {"type": "ref/prompt", "name": name},
            "argument": {"name": field, "value": prefix}, "context": {"arguments": context}}


def keys(prefix="", **context):
    return prompt("json-record-changes", "key", prefix, **context)


before = json.dumps([{"id": 1, "dup": 0, "meta": {"a/b~": "甲"}, "temp": 3},
                     {"id": "1", "dup": 0, "meta": {"a/b~": "乙"}, "temp": 4}])
after = json.dumps([{"id": 2, "dup": 1, "meta": {"a/b~": "丙"}}])
wide = {f"k{i:03}": i for i in range(103)}
for deferred in (False, True):
    flags = ["--allow", "text_stats,calculate,desktop.local_time,json_compare_records,image_size_calc,image_print_size,split_bill",
             "--deny", "calculate"]
    names = ["desktop.local_time", "image_print_size", "image_size_calc", "json_compare_records", "split_bill", "text_stats"]
    if deferred:
        flags.append("--defer-tools")
        names = ["agenticos.call", "agenticos.search", *names]
    cases = [
        (tool(""), names), (tool("ＴＥＸＴ＿"), ["text_stats"]), (tool("calc"), []),
        (tool("cli."), []), (prompt("image-layout", "anchor", "bottom"), ["bottom", "bottom-left", "bottom-right"]),
        (prompt("bill-settlement", "decimals"), ["0", "2"]),
        (keys(before=before, after=after), ["/id", "/meta/a~1b~0"]),
        (keys("/me", before=before), ["/meta/a~1b~0"]),
        (keys(before=before, after="["), []), (keys(before="[]"), []),
        (keys(before=json.dumps([wide, {}])), []),
        (keys(before=json.dumps([wide])), ["/"+k for k in wide]),
        (tool("des"), ["desktop.local_time"]), (tool("desktop."), ["desktop.local_time"]),
        (tool("ＤＥＳＫＴＯＰ．ＬＯ"), ["desktop.local_time"]), (tool("desktop.xyz"), []),
        (tool("image_"), ["image_print_size", "image_size_calc"]),
        (tool("agenticos."), ["agenticos.call", "agenticos.search"] if deferred else []),
        (keys(before=3), None), (keys(unknown=""), None),
        (prompt("schedule-review", "expression"), None),
        (prompt("image-layout", "wrong"), None),
        (dict(tool(""), ref={"type": "ref/resource", "uri": "file:///"}), None),
    ]
    calls = [dict(id=-1, method=method, params=tool("")),
             dict(id=0, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized")]
    calls.extend(dict(id=i, method=method, params=p) for i, (p, _) in enumerate(cases, 1))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in calls)
    raw = subprocess.check_output([binary, "--mcp", *flags], input=data, text=True, timeout=20)
    replies = {r["id"]: r for r in map(json.loads, raw.splitlines())}
    assert replies[-1]["error"]["code"] == -32002
    assert replies[0]["result"]["capabilities"]["completions"] == {}
    for i, (params, expected) in enumerate(cases, 1):
        reply = replies[i]
        if expected is None:
            assert reply["error"]["code"] == -32602, reply
            continue
        assert reply["result"]["completion"] == dict(values=expected[:100], total=len(expected),
                                                      hasMore=len(expected)>100), (i, reply)
        if i in (1, 7):
            cli = subprocess.check_output([binary, "--local-tool", "--complete", *flags],
                                          input=json.dumps(params), text=True, timeout=10)
            assert json.loads(cli) == reply["result"]
print("工具與範本補全測試通過")

# 用實際目錄核對排序、同前綴名稱及跨命名空間的分界，避免目錄擴充後漏列。
catalog = json.loads(subprocess.check_output([binary, "--local-tool", "--list"], timeout=15))
ids = sorted(t["name"] for t in catalog["tools"])
prefixes = {"", "desktop.", "system.", "d", "s", "text_", "json_", "zzz"}
for name in ids:
    prefixes.add(name[:2])
requests = [dict(id=0, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized")]
requests.extend(dict(id="prefix:"+p, method=method, params=tool(p)) for p in sorted(prefixes))
data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in requests)
raw = subprocess.check_output([binary, "--mcp"], input=data, text=True, timeout=30)
replies = {r["id"]: r for r in map(json.loads, raw.splitlines())}
for prefix in prefixes:
    expected = [name for name in ids if name.startswith(prefix)]
    result = replies["prefix:"+prefix]["result"]["completion"]
    assert result == dict(values=expected[:100], total=len(expected), hasMore=len(expected)>100), prefix
print(f"已核對 {len(ids)} 個工具及 {len(prefixes)} 組前綴")
