"""以相同允許清單檢查一般與按需 MCP 的工具目錄、分頁和實際調用。"""
import json
import subprocess
import sys

binary = sys.argv[1]
allowed = ("json_apply,json_compare_records,json_keys,json_patch,json_pointer,json_tools,"
           "table_query,table_tools,text_stats,text_diff,uuid_generate,uuid_inspect,calculate")
policy = ["--allow", allowed, "--deny", "cli.calculate"]


def session(options, calls):
    requests = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/list", params={}),
    ]
    for i, (name, args) in enumerate(calls, 3):
        requests.append(dict(id=i, method="tools/call", params={"name": name, "arguments": args}))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in requests)
    out = subprocess.check_output([binary, "--mcp", *policy, *options], input=data, text=True, timeout=20)
    lines = out.splitlines()
    assert len(lines) == len(calls) + 2
    results = [json.loads(line)["result"] for line in lines]
    return len(lines[1].encode()), results[1]["tools"], results[2:]


args = {"text": '{"b":2,"a":1}', "mode": "sort"}
normal, full, direct = session([], [("json_tools", args)])
assert len(full) == 12
search = "agenticos.search"
call = "agenticos.call"
calls = [(search, {"query": "", "offset": offset}) for offset in range(0, len(full), 3)]
calls.extend([
    (search, {"query": "套用 JSON Patch"}),
    (search, {"query": "cli.calculate"}),
    (call, {"name": "json_tools", "arguments": args}),
    (call, {"name": "cli.calculate", "arguments": {"expression": "2+2"}}),
    (call, {"name": "calculate", "arguments": {"expression": "2+2"}}),
    (call, {"name": call, "arguments": {}}),
    (call, {"name": "json_tools", "arguments": dict(args, mode="bad")}),
    ("json_tools", args),
    (search, {"query": "", "offset": -1}),
])
compact, entry, results = session(["--defer-tools"], calls)
assert [t["name"] for t in entry] == [search, call]
assert compact < normal
pages = [r["structuredContent"] for r in results[:4]]
assert [p["next_offset"] for p in pages] == [3, 6, 9, None]
assert [tool for page in pages for tool in page["tools"]] == full
assert results[4]["structuredContent"]["tools"][0]["name"] == "json_apply"
assert results[5]["structuredContent"]["tools"] == []
assert results[6] == direct[0] and not results[6]["isError"]
assert all(r["isError"] for r in results[7:])
print(f"MCP 按需搜尋與調用通過。12 個工具的初始目錄由 {normal} 降至 {compact} 位元組")

# 在服務端把多筆資料彙總成一張小表。核對兩個 MCP 回傳欄位皆不含原文。
assert entry[1]["inputSchema"]["properties"]["steps"]["maxItems"] == 8
assert any("json_tools" in p["transformable"] for p in pages)
for page in pages:
    assert set(page["transformable"]) <= {t["name"] for t in page["tools"]}
rows = [{"store": "乙" if n % 2 else "甲", "n": "0.1", "note": "only_in_original"} for n in range(300)]
params = {"name": "cli.json_tools", "arguments": {"mode": "compact", "text": json.dumps(rows, ensure_ascii=False)}}
steps = [{"op": "select", "pointer": "/text"},
         {"op": "table_query", "from": "records", "to": "csv", "query": {"group_by": [1], "sum": [2]}}]
bad = [[], None, "[]", [{"op": "shell"}], [{"op": "select", "pointer": "/missing"}],
       [{"op": "sha256"}]*9, [{"op": "lines", "contains": "甲"*1400}]]
requests = [(call, params), (call, dict(params, steps=steps)),
            (call, {"name": "calculate", "arguments": {"expression": "1+2"}, "steps": steps})]
assert "slice" in entry[1]["inputSchema"]["properties"]["steps"]["items"]["properties"]["op"]["enum"]
tail = [steps[0], {"op":"slice","offset":-3,"limit":3},
        {"op":"project","fields":[{"name":"shop","pointer":"/store"}]}]
requests.insert(2, (call, dict(params, steps=tail)))
requests.extend((call, dict(params, steps=invalid)) for invalid in bad)
requests.append((call, dict(params, steps=[{"op": "select", "pointer": "/valid"}])))
_, _, replies = session(["--defer-tools"], requests)
original, reduced = replies[:2]
assert "only_in_original" in original["structuredContent"]["text"]
expected = "store,count,sum_2\n甲,150,15\n乙,150,15"
assert not reduced["isError"] and reduced["structuredContent"] == {"bytes":len(expected.encode()),"text":expected}, reduced
assert json.loads(reduced["content"][0]["text"]) == reduced["structuredContent"]
assert json.loads(replies[2]["structuredContent"]["text"]) == [{"shop":"乙"},{"shop":"甲"},{"shop":"乙"}]
assert all(r["isError"] for r in replies[3:-1])
assert "only_in_original" not in json.dumps(replies[1:])
assert replies[-1]["structuredContent"]["text"] == "true"
def size(reply):
    return len(json.dumps(reply, ensure_ascii=False, separators=(",", ":")).encode())
assert size(reduced)*10 < size(original)
print(f"300 筆資料在 MCP 服務端彙總，回應結果由 {size(original)} 降至 {size(reduced)} 位元組")
assert size(replies[2])*10 < size(original)
print(f"300 筆資料僅取末 3 筆指定欄位，MCP 回應由 {size(original)} 降至 {size(replies[2])} 位元組")

# 第二份資料與主資料來自同一次調用，兩側都保留原始換行。
operations = entry[1]["inputSchema"]["properties"]["steps"]["items"]["properties"]["op"]["enum"]
assert set(("text_diff", "text_patch", "json_patch", "json_apply", "json_merge", "table_join")) <= set(operations)


def pair(data, step, *tail):
    args = {"mode": "compact", "text": json.dumps(data, ensure_ascii=False)}
    pipeline = [{"op": "select", "pointer": "/text"}, step, *tail]
    return call, {"name": "json_tools", "arguments": args, "steps": pipeline}


left, right = "相同\r\n舊文", "相同\r\n新文"
diff = {"op": "text_diff", "pointer": "/old", "right": {"pointer": "/new"}, "context": 0}
data = {"old": left, "new": right}
_, _, responses = session(["--defer-tools"], [
    pair(data, diff),
    pair(data, dict(diff, right={"call_id": "unrelated", "pointer": "/text"})),
    pair({"orders": "id,n\nA,2\nB,3", "prices": "id,price\nA,12"},
         {"op": "table_join", "pointer": "/orders", "lookup": {"pointer": "/prices"},
          "from": "csv", "to": "csv", "lookup_format": "csv",
          "join": {"left": [1], "right": [1], "mode": "inner"}},
         {"op": "table_query", "from": "csv", "to": "csv", "query": {"header": True, "columns": [3]}}),
])
delta = responses[0]["structuredContent"]["text"]
assert "相同" not in delta and "-舊文" in delta and "+新文" in delta
assert responses[1]["isError"]
assert responses[2]["structuredContent"]["text"] == "price\n12"
patch = {"op": "text_patch", "pointer": "/old", "patch": {"pointer": "/delta"}}
_, _, responses = session(["--defer-tools"], [
    pair(dict(old=left, delta=delta), patch),
    pair(dict(old=right, delta=delta), patch),
    pair(dict(old=right, delta=delta), dict(patch, reverse=True)),
    pair(dict(old=left, delta=delta), dict(patch, reverse=True)),
])
assert responses[0]["structuredContent"] == {"text": right, "bytes": len(right.encode())}
assert responses[1]["isError"] and "structuredContent" not in responses[1]
assert responses[2]["structuredContent"] == {"text": left, "bytes": len(left.encode())}
assert responses[3]["isError"] and "structuredContent" not in responses[3]
print("MCP 雙輸入文字差異、套用、跨表查找與呼叫範圍通過")

# 使用同一次調用的子物件比對和合併，僅送回所需欄位。
base = {"ui": {"sound": True, "lang": "zh-TW"}, "id": 9007199254740993}
changes = {"ui": {"sound": False, "lang": None}}
updated = {"ui": {"sound": False}, "id": 9007199254740993}
merge = {"op": "json_merge", "pointer": "/base", "patch": {"pointer": "/changes"}}
_, _, replies = session(["--defer-tools"], [
    pair(dict(base=base, changes=changes), merge, {"op": "select", "pointer": "/ui"}),
    pair(dict(base=base, updated=updated), {"op": "json_patch", "pointer": "/base", "right": {"pointer": "/updated"}}),
    pair(dict(base=base), dict(merge, patch={"pointer": "", "call_id": "external"})),
])
assert json.loads(replies[0]["structuredContent"]["text"]) == updated["ui"]
delta = json.loads(replies[1]["structuredContent"]["text"])
assert replies[2]["isError"]
_, _, replies = session(["--defer-tools"], [
    pair(dict(base=base, delta=delta), {"op": "json_apply", "pointer": "/base", "patch": {"pointer": "/delta"}})
])
assert json.loads(replies[0]["structuredContent"]["text"]) == updated
print("MCP 服務端 JSON 合併、產生差異、套用與取值通過")

# 從完整結果選出指定門市後才取最後兩筆，避免其他欄位送回模型。
assert "filter" in entry[1]["inputSchema"]["properties"]["steps"]["items"]["properties"]["op"]["enum"]
filtered = [steps[0], {"op":"filter", "pointer":"/store", "test":"eq", "value":"乙"},
            {"op":"slice", "offset":-2, "limit":2}, tail[-1]]
_, _, results = session(["--defer-tools"], [
    (call, dict(params, steps=filtered)),
    (call, dict(params, steps=[steps[0], dict(filtered[1], pointer="/missing")])),
])
summary, rejected = results
assert not summary["isError"] and json.loads(summary["structuredContent"]["text"]) == [{"shop":"乙"}]*2
assert rejected["isError"] and "only_in_original" not in json.dumps(results)
assert size(summary) * 10 < size(original)
print(f"300 筆資料依條件篩選後取欄，MCP 回應由 {size(original)} 降至 {size(summary)} 位元組")

# 計算門市排名時只傳回入選的名稱，保留同分資料的先後順序。
assert "rank" in entry[1]["inputSchema"]["properties"]["steps"]["items"]["properties"]["op"]["enum"]
scores = [dict(row, score=str(i // 3), store=str(i)) for i, row in enumerate(rows)]
scored = dict(params, arguments={"mode":"compact", "text":json.dumps(scores)})
rank = {"op":"rank", "pointer":"/score", "limit":2}
_, _, results = session(["--defer-tools"], [
    (call, dict(scored, steps=[steps[0], rank, tail[-1]])),
    (call, dict(scored, steps=[steps[0], dict(rank, pointer="/missing")])),
])
assert json.loads(results[0]["structuredContent"]["text"]) == [{"shop":"297"},{"shop":"298"}], results[0]
assert results[1]["isError"] and "only_in_original" not in json.dumps(results)
print("MCP 本機排名、同分取前兩筆與輸出欄位限制通過")

# 同一份稀疏報表，直接與按需調用都應保留欄名、前導零及資料邊界。
for action, want in [
    ("fill_right", "區,碼\n,001\n北,北\n,0"),
    ("fill_left", "區,碼\n001,001\n北,\n0,0"),
    ("fill_down", "區,碼\n,001\n北,001\n北,0"),
    ("fill_up", "區,碼\n北,001\n北,0\n,0"),
]:
    args = {"text": "區,碼\n,001\n北,\n,0", "from": "csv", "to": "csv", "action": action}
    direct = session([], [("table_tools", args)])[2][0]
    lazy = session(["--defer-tools"], [(call, {"name": "table_tools", "arguments": args})])[2][0]
    for reply in (direct, lazy):
        assert reply["structuredContent"] == dict(text=want, rows=4, columns=2), reply
print("表格四向填滿的直接及按需 MCP 通過")

for action, want, rows, columns in [
    ("trim", "ID,,值\n001,,甲\n,,", 3, 3),
    ("drop_blank_rows", " ID , ,值\n001,, 甲 ", 2, 3),
    ("drop_blank_columns", " ID ,值\n001, 甲 \n ,", 3, 2),
    ("clean", "ID,值\n001,甲", 2, 2),
]:
    args = {"text": " ID , ,值\n001,, 甲 \n , ,", "from": "csv", "to": "csv", "action": action}
    direct = session([], [("table_tools", args)])[2][0]
    lazy = session(["--defer-tools"], [(call, {"name": "table_tools", "arguments": args})])[2][0]
    for reply in (direct, lazy):
        assert reply["structuredContent"] == dict(text=want, rows=rows, columns=columns), reply
print("表格整理的直接與按需 MCP 結果及尺寸通過")

for action, want in [
    ("halfwidth", "ID,值\nAz001,＝1+2　甲"),
    ("fullwidth", "ＩＤ,值\nＡｚ００１,＝１+２　甲"),
]:
    args = {"text": "ＩD,值\nＡz０01,＝１+2　甲", "from": "csv", "to": "csv", "action": action}
    direct = session([], [("table_tools", args)])[2][0]
    lazy = session(["--defer-tools"], [(call, {"name": "table_tools", "arguments": args})])[2][0]
    for reply in (direct, lazy):
        assert reply["structuredContent"] == dict(text=want, rows=2, columns=2), reply
print("表格英數全半形轉換直接與按需 MCP 通過")
