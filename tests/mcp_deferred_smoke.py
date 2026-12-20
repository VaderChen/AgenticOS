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

# 摘要沿用一般搜尋的權限、排序及頁碼。選擇後再取得單一工具的完整規格。
preview_calls = [(search, {"query": "brief:", "offset": i}) for i in range(0, 12, 3)]
query = "brief:multi:cli.json_tools|cli.calculate|cli.text_stats|cli.json_tools"
preview_calls.extend([(search, {"query": query}), (search, {"query": "brief:cli.calculate"})])
_, _, replies = session(["--defer-tools"], preview_calls)
previews = [r["structuredContent"] for r in replies]
for page, preview in zip(pages, previews[:4]):
    assert preview["next_offset"] == page["next_offset"]
    assert preview["transformable"] == page["transformable"]
    assert preview["tools"] == [
        {"id": "cli."+t["name"], "name": t["name"], "params": sorted(t["inputSchema"]["required"])}
        for t in page["tools"]]
assert previews[4]["task_offsets"] == [0, None, 1, 0]
assert previews[5]["tools"] == []
chosen = previews[4]["tools"][0]
_, _, fetched = session(["--defer-tools"], [
    (search, {"query": chosen["id"]}),
    (call, {"name": chosen["name"], "arguments": args}),
])
assert fetched[0]["structuredContent"]["tools"] == [next(t for t in full if t["name"] == "json_tools")]
assert fetched[1] == direct[0]
def size(data):
    return len(json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode())
assert size(previews[:4]) < size(pages)

# 同一連線可按需求選擇摘要筆數，不得改變工具順序、權限或突破管理員上限。
wide = (search, dict(query="brief:", limit=128))
_, tools, replies_wide = session(["--defer-tools"], [
    wide, (search, dict(query="", limit=128)), (search, dict(query="brief:", offset=4, limit=5)),
    (search, dict(query="brief:", offset=12, limit=1)),
    (search, dict(query=query, limit=6)),
    *[(search, dict(query="brief:", limit=n)) for n in [None, "2", -1, 0, 129, True, 1.5]],
])
assert tools[0]["inputSchema"]["properties"]["limit"]["maximum"] == 128
all_brief = replies_wide[0]["structuredContent"]
assert all_brief["tools"] == [t for page in previews[:4] for t in page["tools"]]
assert all_brief["transformable"] == [t for page in previews[:4] for t in page["transformable"]]
assert all_brief["next_offset"] is None and replies_wide[1]["structuredContent"] == pages[0]
middle = replies_wide[2]["structuredContent"]
assert middle["next_offset"] == 9 and middle["tools"] == all_brief["tools"][4:9]
assert replies_wide[3]["structuredContent"]["tools"] == []
assert replies_wide[4]["structuredContent"] == previews[4]
assert all(r["isError"] for r in replies_wide[5:])
_, _, capped = session(["--defer-tools", "--page-size", "2"], [wide])
assert capped[0]["structuredContent"]["tools"] == all_brief["tools"][:2]
assert capped[0]["structuredContent"]["next_offset"] == 2
print("摘要查詢四次合併為一次，結果位元組", sum(map(size, replies[:4])), "降至", size(replies_wide[0]))
print(f"四頁搜尋結果由 {size(pages)} 降至 {size(previews[:4])} 位元組，按名稱載入及調用通過")

# 僅查完整 ID，不載入說明或參數。權限、順序與多用途位置沿用摘要結果。
ids = [t["id"] for t in all_brief["tools"]]
wide_ids = (search, dict(query="ids:", limit=128))
task_query = "ids:multi:cli.json_tools|cli.calculate|cli.text_stats|cli.json_tools"
_, _, found = session(["--defer-tools"], [
    wide_ids, (search, dict(query=task_query)), (search, dict(query="ｉｄｓ：ｃｌｉ．ｔｅｘｔ＿ｓｔａｔｓ")),
    (search, dict(query="ids:cli.calculate")), (search, dict(query="ids:", offset=len(ids))),
    (search, dict(query="ids:", names=["json_tools"])),
])
assert found[0]["structuredContent"] == dict(tools=ids, next_offset=None)
assert found[1]["structuredContent"] == dict(tools=["cli.json_tools", "cli.text_stats"],
                                             next_offset=None, task_offsets=[0, None, 1, 0])
assert found[2]["structuredContent"]["tools"] == ["cli.text_stats"]
for item in found[3:5]:
    assert item["structuredContent"] == dict(tools=[], next_offset=None)
assert found[5]["isError"]
assert size(found[0]) < size(replies_wide[0])
_, _, limited = session(["--defer-tools", "--page-size", "2"], [
    wide_ids, (search, dict(query="ids:", offset=2, limit=128)),
    (search, dict(query="schema:", names=found[1]["structuredContent"]["tools"])),
])
for i, reply in enumerate(limited[:2]):
    assert reply["structuredContent"] == dict(tools=ids[i*2:i*2+2], next_offset=i*2+2)
assert [t["name"] for t in limited[2]["structuredContent"]["tools"]] == ["json_tools","text_stats"]
cli_args = [binary, "--find-tools", "ids:first:cli.json_tools|cli.text_stats"]
pair = ["cli.json_tools", "cli.text_stats"]
assert json.loads(subprocess.check_output(cli_args + ["--json"]))["matches"] == pair
plain = subprocess.check_output(cli_args, text=True).splitlines()
assert plain[-2:] == pair, plain
old_policy = policy
try:
    policy = ["--allow", "desktop.find_tools,desktop.list_tools,text_stats,json_tools"]
    _, _, standard = session([], [
        ("desktop.find_tools", {"query":task_query}),
        ("desktop.list_tools", {"query":task_query, "offset":"1"}),
    ])
finally:
    policy = old_policy
assert standard[0]["structuredContent"]["matches"] == pair
assert standard[1]["structuredContent"]["tools"] == pair[1:]
assert "mcp_names" not in standard[1]["structuredContent"]
print("完整 ID、全形查詢、權限與跨頁規格回查通過。12 個工具的 MCP 結果由",
      size(replies_wide[0]), "降至", size(found[0]), "位元組")

cli = json.loads(subprocess.check_output([binary, "--find-tools", query.replace("cli.calculate","cli.not_found"), "--json"]))
assert cli["task_offsets"] == previews[4]["task_offsets"]
assert cli["matches"] == [dict(id=t["id"], params=t["params"]) for t in previews[4]["tools"]]
assert subprocess.check_output([binary, "--find-tools", "brief:cli.json_tools"], text=True).strip() == "cli.json_tools(mode, text)"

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

# 同一次呼叫取各組前兩名。用 project 排除其餘欄位。
per_group = dict(rank, group_pointer="/store")
sample = [dict(row, score=i//4, id=i) for i,row in enumerate(rows)]
query = dict(params, arguments={"mode":"compact","text":json.dumps(sample,ensure_ascii=False)})
project_id = {"op":"project","fields":[{"name":"id","pointer":"/id"}]}
_, _, replies = session(["--defer-tools"], [
    (call, query),
    (call, dict(query, steps=[steps[0], per_group, project_id])),
    (call, dict(query, steps=[steps[0], dict(per_group, group_pointer="/missing")])),
])
full, top, invalid = replies
assert json.loads(top["structuredContent"]["text"]) == [{"id":i} for i in [296,298,297,299]]
assert invalid["isError"] and "only_in_original" not in json.dumps([top,invalid])
assert size(top)*10 < size(full)
print(f"分組取前兩筆，300 筆 MCP 回應由 {size(full)} 降至 {size(top)} 位元組")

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

# 按名稱查詢的分頁依輸入位置推進，不會跳過未授權項目或卡在整頁空結果。
specific = ["cli.json_tools", "json_tools", "calculate", "private-test", "text_stats"]
by_name = {tool["name"]:tool for page in pages for tool in page["tools"]}
requests = [(search, dict(query="", names=specific, offset=i, limit=9)) for i in [0,2,4,6]]
requests.extend((search, dict(query="", names=value)) for value in [[],False,None,["text_stats"]*17,
                ["text_stats","json_tools",None]])
requests.append((search,dict(query="brief:",names=["text_stats"])))
_, catalog_tools, replies = session(["--defer-tools","--page-size","2"],requests)
assert catalog_tools[0]["inputSchema"]["properties"]["names"]["maxItems"]==16
assert "private-test" not in json.dumps(replies)
for reply, indexes, names_page, next_offset in zip(replies,
        [[0,0],[None,None],[0],[]], [["json_tools"],[],["text_stats"],[]], [2,4,None,None]):
    assert reply["structuredContent"]==dict(indexes=indexes, tools=[by_name[k] for k in names_page],
            next_offset=next_offset,transformable=names_page), reply
assert all(reply["isError"] for reply in replies[4:])
_, _, single = session(["--defer-tools","--page-size","16"],[(search,dict(query="",names=specific))])
assert single[0]["structuredContent"]["indexes"]==[0,0,None,None,1]
print("依名稱取回規格、整批格式檢查、權限及空頁續查通過")

# 反覆解析同一工作流程的實際工具，核對規格相同並比較回應大小。
workflow = ["json_tools", "text_stats", "json_tools", "json_pointer", "text_stats"]
_, _, results = session(["--defer-tools","--page-size","8"],
    [(search, dict(query="cli."+key)) for key in workflow] +
    [(search, dict(query="", names=workflow))])
batch = results[-1]["structuredContent"]
assert [batch["tools"][i] for i in batch["indexes"]] == [
    item["structuredContent"]["tools"][0] for item in results[:-1]]
original = sum(map(size,results[:-1]))
assert size(results[-1]) < original
print(f"五步三工具的 MCP 搜尋結果由 {original} 降至 {size(results[-1])} 位元組")

# 說明按需讀取，不能混用查詢或改變連線的工具授權。
assert compact < 3000
_, _, docs = session(["--defer-tools"], [(search, {"query":"", "help":key})
    for key in ("search","steps","unknown",False)] + [(search, dict(query="",help="steps",**extra))
    for extra in ({"names":["json_tools"]},{"offset":0},{"limit":1})] + [(search,dict(query="text",help="search"))])
assert "multi:" in docs[0]["structuredContent"]["description"]
assert "group_count" in docs[1]["structuredContent"]["description"]
assert all(doc["isError"] for doc in docs[2:])

# 按需模式只核對本機試算結果，不傳回原文、路徑、目標值或實際值。
probe = dict(name="text_stats", arguments={"text":"資料"*1000}, check_only=True,
             expect=[dict(pointer="/bytes",lte=6000),dict(pointer="/characters",gt=1999)])
bad = dict(probe, expect=[dict(pointer="/bytes",lt=5999),dict(pointer="/private-marker",gte=0)])
transformed = dict(probe, steps=[{"op":"select","pointer":"/characters"}],
                   expect=[dict(pointer="/bytes",gte=4)])
checks = [probe,bad,transformed,dict(probe,expect=[dict(pointer="",lt="private-marker")]),
          dict(probe,name="calculate"),dict(probe,check_only=False)]
_, wrappers, answers = session(["--defer-tools"], [(call,item) for item in checks])
assert wrappers[1]["inputSchema"]["properties"]["expect"]["maxItems"]==16
for reply in answers:
    assert all(s not in json.dumps(reply,ensure_ascii=False) for s in ("資料","private-marker","5999","6000"))
for i in (0,1,2):
    row=answers[i]["structuredContent"]
    assert not row["dispatched"] and row["execution_state"]=="not_dispatched"
    assert row["value_check"]["status"]==("expectation_failed" if i==1 else "valid"),row
assert answers[1]["structuredContent"]["value_check"]["failures"]==[
    {"index":0,"reason":"upper_bound_failed"},{"index":1,"reason":"missing"}]
assert all(reply["isError"] for reply in answers[3:])
print("按需試算、轉換後檢查、隱私與拒絕未授權工具通過")

# 實際量測同一份大報表只要判斷門檻時，按需 MCP 的回覆大小。
# 省略工具長說明仍保留完整輸入結構，允許清單和頁面上限不變。
schema_calls = [(search,dict(query="schema:",offset=i,limit=128)) for i in range(0,12,3)]
schema_calls.extend([
    (search,dict(query="ｓｃｈｅｍａ：first:cli.json_tools|cli.calculate|cli.text_stats")),
    (search,dict(query="schema:",names=specific)),
    (search,dict(query="schema:cli.text_stats",names=["json_tools"])),
])
_,_,schema_replies = session(["--defer-tools"],schema_calls)
def without_description(item):
    return {k:v for k,v in item.items() if k!="description"}
for reference,reply in zip(pages,schema_replies[:4]):
    assert reply["structuredContent"]==dict(reference,tools=list(map(without_description,reference["tools"])))
selected=schema_replies[4]["structuredContent"]
assert selected["task_offsets"]==[0,None,1]
assert selected["tools"]==[without_description(by_name[k]) for k in ["json_tools","text_stats"]]
named=schema_replies[5]["structuredContent"]
assert named["indexes"]==[0,0,None] and named["next_offset"]==3
assert named["tools"]==[without_description(by_name["json_tools"])]
assert schema_replies[6]["isError"]
base=size(pages)
reduced=size([r["structuredContent"] for r in schema_replies[:4]])
assert reduced<base
print(f"12 項工具四頁結構化資料由 {base} 降至 {reduced} 位元組，完整輸入規格一致")

# 只保留必填字串欄名與原始選項，不展開說明，也不能越過權限。
def compact_options(t):
    schema=t["inputSchema"]
    assert set(schema["required"])==set(schema["properties"])
    assert all(v["type"]=="string" for v in schema["properties"].values())
    return dict(id="cli."+t["name"], name=t["name"],
                options={k:v.get("enum",[]) for k,v in schema["properties"].items()})

option_calls=[(k,dict(v,query=v["query"].replace("schema:","options:").replace("ｓｃｈｅｍａ：","ｏｐｔｉｏｎｓ："))) for k,v in schema_calls]
_,_,short=session(["--defer-tools"],option_calls)
for reference,reply in zip(schema_replies[:6],short[:6]):
    ref=reference["structuredContent"]
    assert reply["structuredContent"]==dict(ref,tools=list(map(compact_options,ref["tools"])))
assert short[6]["isError"] and "private-test" not in json.dumps(short)
option_size=size([r["structuredContent"] for r in short[:4]])
assert option_size<reduced
print(f"12 項工具四頁選項共 {option_size} 位元組，與完整規格的參數和列舉一致")
opt_query="options:first:cli.json_tools|cli.text_stats"
opt_cli=json.loads(subprocess.check_output([binary,"--find-tools",opt_query,"--json"]))
items=[compact_options(by_name[n]) for n in ("json_tools","text_stats")]
assert opt_cli["matches"]==[dict(id=t["id"],options=t["options"]) for t in items]
plain=subprocess.check_output([binary,"--find-tools","options:cli.json_tools"],text=True).splitlines()
assert plain[0]=="cli.json_tools" and json.loads(plain[1])==items[0]["options"]
previous=policy
try:
    policy=["--allow", "desktop.find_tools,desktop.list_tools,text_stats,json_tools"]
    _,_,direct=session([],[
        ("desktop.find_tools",dict(query=opt_query)),
        ("desktop.list_tools",dict(query=opt_query,offset="1"))])
finally:
    policy=previous
assert direct[0]["structuredContent"]["matches"]==[dict(id=t["id"],options=t["options"],mcp_name=t["name"]) for t in items]
page=direct[1]["structuredContent"]
assert page["tools"]==["cli.text_stats"] and page["options"]==[items[1]["options"]]
assert page["mcp_names"]==["text_stats"] and page["next_offset"] is None

policy = ["--allow","frame_report"]
sample = dict(source="webview_interval", refresh_millihertz=60000,
              samples_us=[16000,16500,16666,17200]*512)
frame = dict(name="frame_report", arguments=dict(request=json.dumps(sample)))
guarded = dict(frame, check_only=True, expect=[
    dict(pointer="/p95_us",lte=17200),dict(pointer="/period_counts/3",equals=0)])
_, _, (full_frame, verdict) = session(["--defer-tools"],[(call,frame),(call,guarded)])
assert full_frame["structuredContent"]["p95_us"] == 17200
assert verdict["structuredContent"]["value_check"] == dict(status="valid", expectations_checked=2)
assert "samples_us" not in str(verdict) and size(verdict)<size(full_frame)
print(f"2048 筆畫格報告，MCP 結果由 {size(full_frame)} 降至 {size(verdict)} 位元組")

# 以本站可用的 CLI 目錄比對整頁，平台不同時工具數也會不同。
catalog_ids = []
for offset in range(0, 128, 32):
    chunk = json.loads(subprocess.check_output(
        [binary, "--find-tools", "ids:cli:", "--limit", "32", "--offset", str(offset), "--json"],
        timeout=15))
    catalog_ids.extend(chunk["matches"])
    if chunk["next_offset"] is None:
        break
    assert chunk["next_offset"] == offset + 32
assert 0 < len(catalog_ids) == len(set(catalog_ids)) <= 128
policy = ["--allow", ",".join(catalog_ids)]
_, _, (summary, identifiers) = session(["--defer-tools"], [
    (search, dict(query=prefix+"cli:", limit=128)) for prefix in ("brief:", "ids:")
])
assert [t["id"] for t in summary["structuredContent"]["tools"]] == catalog_ids
assert identifiers["structuredContent"] == dict(tools=catalog_ids, next_offset=None)
assert size(identifiers) < size(summary)
print(len(catalog_ids), "項 CLI 工具與 MCP 順序一致，摘要及 ID 結果位元組", size(summary), size(identifiers))
