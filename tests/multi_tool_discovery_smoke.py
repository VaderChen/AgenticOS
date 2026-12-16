"""跨 CLI、一般及按需 MCP 核對分項搜尋、交錯順序、權限與分頁。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def report(query, limit=32, offset=0):
    raw = subprocess.check_output([binary, "--find-tools", query, "--limit", str(limit),
                                   "--offset", str(offset), "--json"], timeout=15)
    return json.loads(raw)


def find(query, limit=32, offset=0):
    result = report(query, limit, offset)
    return [m["tool"]["name"] for m in result["matches"]], result["next_offset"]


query = "multi:app:development.json | app:development.table | cli.data_codec | cli.json_tools"
# 每個分項只標示第一個候選的全域偏移，重複項保留原位置但不增加輪次。
mixed = "multi:cli.json_tools|cli.unknown_tool|cli.json_tools|cli.calculate|cli.text_stats"
for start in (0, 1, 2, 3):
    result = report(mixed, 1, start)
    assert result["task_offsets"] == [0, None, 0, 1, 2], result
    assert len(result["matches"]) == (start < 3)
assert report("cli:multi:desktop.find_tools|cli.text_stats")["task_offsets"] == [None, 0]
assert report("multi:cli.fake|cli.other_fake")["task_offsets"] == [None, None]
assert "task_offsets" not in report("cli.json_tools")
assert "task_offsets" not in report("multi:cli.calculate|")
assert report(query, 1)["task_offsets"] == [0, 1, 2, 0]
# 第一分項和第二分項重疊，其餘分項首選可能排在下一頁。
overlap = "multi:cli.json_tools | app:development.json | cli.calculate | cli.text_stats"
assert report(overlap, 1)["task_offsets"] == [0, 0, 2, 3]
assert report(overlap, 32)["task_offsets"] == [0, 0, 2, 3]
full, end = find(query)
assert end is None and len(full) == len(set(full))
assert full[:6] == ["json_tools", "table_query", "data_codec", "json_pointer", "table_join", "json_keys"], full
assert find("multi:文字統計 | 計算機", 2)[0] == ["text_stats", "calculate"]
assert find("cli:multi:desktop.find_tools | cli.text_stats")[0] == ["text_stats"]
assert find("app:development.json multi:cli.json_tools|cli.table_query")[0] == ["json_tools"]
assert find("is:transformable multi:cli.json_tools|cli.unicode_character")[0] == ["json_tools"]
assert find("multi:cli.json_tools | param:mode=sort cli.json_tools")[0] == ["json_tools"]
for invalid in ["", "cli.calculate |", "|a", "a||b", "cli.calculate|multi:x",
                "a|b|c|d|e|f|g", "is:bad|cli.calculate"]:
    assert find("multi:" + invalid) == ([], None), invalid
for size in [1, 3, 5]:
    page, offset = [], 0
    while offset is not None:
        hits, offset = find(query, size, offset)
        page.extend(hits)
        assert offset is None or (offset == len(page) and offset <= len(full))
    assert page == full, page


def mcp(deferred, request=query + " | cli.calculate"):
    allow = "json_tools,json_keys,table_query,table_join,data_codec,calculate"
    opts = ["--defer-tools", "--page-size", "2"] if deferred else []
    if not deferred:
        allow += ",desktop.find_tools,desktop.list_tools"
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized")]
    # 拒絕工具即使被完整名稱指定也不應出現，未允許的 JSON 工具亦同。
    for offset in (0, 2, 4) if deferred else (None, 2):
        name = "agenticos.search" if deferred else ("desktop.find_tools" if offset is None else "desktop.list_tools")
        args = dict(query=request)
        if offset is not None:
            args["offset"] = offset if deferred else str(offset)
        calls.append(dict(id=len(calls), method="tools/call", params=dict(name=name, arguments=args)))
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in calls)
    out = subprocess.check_output([binary, "--mcp", "--allow", allow, "--deny", "calculate", *opts],
                                  text=True, input=raw, timeout=20)
    return [json.loads(line)["result"]["structuredContent"] for line in out.splitlines()[1:]]


expected = ["json_tools", "table_query", "data_codec", "json_keys", "table_join"]
found, listed = mcp(False)
assert [t["mcp_name"] for t in found["matches"]] == expected, found
assert listed["mcp_names"] == expected[2:]
pages = mcp(True)
for response in (found, listed, *pages):
    assert response["task_offsets"] == [0, 1, 2, 0, None], response
assert [p["next_offset"] for p in pages] == [2, 4, None]
assert [t["name"] for p in pages for t in p["tools"]] == expected
todo = "- [x] cli.calculate\r\n- [ ] 文字統計\r\n- [ ] 計算機\r\n- [ ] cli.text_stats"
assert report(todo, 1)["task_offsets"] == [None, 0, 1, 0]
assert find(todo, 1, 1)[0] == ["calculate"]
assert find("- [X] cli.calculate\n- [x] cli.text_stats")[0] == []
assert report("（１）文字統計\n（２）計算機", 1)["task_offsets"] == [0, 1]
assert "task_offsets" not in report("１．２３\n２．３４")
assert "task_offsets" not in report("普通段落\n一、文字統計\n二、計算機")
checklist = """- [X] cli.table_join
- [ ] app:development.json
- [ ] app:development.table
- [ ] cli.data_codec
- [ ] cli.json_tools
- [ ] cli.calculate"""
for deferred in (False, True):
    responses = mcp(deferred, checklist)
    for page in responses:
        assert page["task_offsets"] == [None, 0, 1, 2, 0, None], page
    hits = ([t["name"] for page in responses for t in page["tools"]] if deferred else
            [t["mcp_name"] for t in responses[0]["matches"]])
    assert hits == expected, hits
print("多行清單、待辦狀態、分項位置、去重、分頁、外層篩選、一般及按需 MCP 權限通過")
