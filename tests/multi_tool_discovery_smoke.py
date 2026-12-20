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


def mcp(deferred, request=query + " | cli.calculate", extra=()):
    allow = "json_tools,json_keys,table_query,table_join,data_codec,calculate"
    if extra:
        allow += "," + ",".join(extra)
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


# 排除條件在去重、挑選首選和分頁前套用，不能讓拒絕的工具重新出現。
filtered = "exclude:json_tools multi:app:development.json | app:development.table exclude:*join | cli.data_codec | cli.json_tools | cli.calculate"
for deferred in (False, True):
    responses = mcp(deferred, filtered)
    for page in responses:
        assert page["task_offsets"] == [0, 1, 2, None, None], page
    if deferred:
        assert [p["next_offset"] for p in responses] == [2, None, None]
        assert [t["name"] for p in responses for t in p["tools"]] == ["json_keys", "table_query", "data_codec"]
    else:
        assert [t["mcp_name"] for t in responses[0]["matches"]] == ["json_keys", "table_query", "data_codec"]
        assert responses[1]["mcp_names"] == ["data_codec"]
# 共用範圍不得被多行清單吞掉，完成項、越界項與重複項均保留原始位置。
scoped = "- [x] cli.json_pointer\r\n- [ ] list keys\r\n- cli.table_join\r\n- cli.json_tools\r\n- cli.json_keys"
for mode in ("", "multi:", "first:"):
    request = "cli:app:development.json " + mode + "\n" + scoped
    assert report(request, 1)["task_offsets"] == [None, 0, None, 1, 0], request
    assert find(request, 1, 1)[0] == ["json_tools"]
    for deferred in (False, True):
        for page in mcp(deferred, "brief:" + request):
            assert page["task_offsets"] == [None, 0, None, 1, 0], page
    for page in mcp(True, "app:development.json exclude:json_tools " + mode + "\n" + scoped):
        assert page["task_offsets"] == [None, 0, None, None, 0], page
    done = "cli:name:json_* " + mode + "\n- [x] cli.json_keys\n- [X] cli.json_tools"
    assert report(done)["task_offsets"] == [None, None]
    assert find(done) == ([], None)
for mode in ("multi:", "first:"):
    for malformed in ("- [x] cli.json_keys\n- [ ]", "- cli.json_keys\n"*7):
        assert find("app:development.json " + mode + "\n" + malformed) == ([], None)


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

# 一般 MCP 的摘要也要保留原有調用名稱。第二頁繼續使用相同查詢。
preview, continuation = mcp(False, "brief:" + query + " | cli.calculate")
assert preview["task_offsets"] == found["task_offsets"]
assert preview["matches"] == [
    {"id": "cli." + t["mcp_name"], "mcp_name": t["mcp_name"], "params": sorted(t["tool"]["parameters"]["required"])}
    for t in found["matches"]]
assert continuation["mcp_names"] == expected[2:]
assert continuation["tools"] == [item["id"] for item in preview["matches"][2:]]
assert continuation["params"] == [item["params"] for item in preview["matches"][2:]]
assert "params" not in listed
print("一般 MCP 摘要、權限、分項位置與續頁通過")

# 同一工具涵蓋多項需求時，不為了補滿頁面而帶出次選。
first = query.replace("multi:", "first:")
assert find(first) == (full[:3], None)
for offset in range(4):
    page = report("brief:" + first, 1, offset)
    assert page["task_offsets"] == [0, 1, 2, 0]
    assert [x["id"] for x in page["matches"]] == ["cli." + n for n in full[:3][offset:offset+1]]
    assert page["next_offset"] == (offset + 1 if offset < 2 else None)
assert find("app:development.json FIRST:rank | list keys")[0] == ["json_rank", "json_keys"]
assert find("cli:first:desktop.find_tools | cli.text_stats")[0] == ["text_stats"]
assert find("exclude:json_tools first:app:development.json | cli.json_tools")[0] == ["json_pointer"]
for invalid in ["first:a|multi:b", "multi:a|first:b", "first:a|param:path first:b",
                "first:a||b", "first:a|b|c|d|e|f|g", "first:|a"]:
    assert find(invalid) == ([], None), invalid
for invalid in ["- [x] cli.calculate\n- [ ]", "- cli.calculate\n"*7, "- cli.calculate\n- first:cli.text_stats"]:
    assert find("first:\n"+invalid) == ([], None), invalid
for request, offsets in [(first+" | cli.calculate", [0,1,2,0,None]),
                         ("first:\n"+checklist, [None,0,1,2,0,None])]:
    for prefix in ["", "brief:"]:
        found, listed = mcp(False, prefix+request)
        pages = mcp(True, prefix+request)
        for page in (found, listed, *pages):
            assert page["task_offsets"] == offsets, page
        assert [m["mcp_name"] for m in found["matches"]] == expected[:3]
        assert listed["mcp_names"] == ["data_codec"]
        assert [p["next_offset"] for p in pages] == [2,None,None]
        assert [t["name"] for page in pages for t in page["tools"]] == expected[:3]
print("逐項首選、共用候選、權限與跨頁位置通過")

# 依平台提供的 Office 工具核對跨 App 分項。無工具的主機不可改推文字統計或檔案讀取。
sheet = find("cli.spreadsheet_read")[0]
word = find("cli.office_read")[0]
for query in ["試算表統計", "Excel summary", "spreadsheet_read", "엑셀 통계", "スプレッドシートの集計"]:
    assert find(query)[0] == sheet, query
for query in ["簡報預覽", "PowerPoint slide count", "office_read", "Word 字數統計", "워드 글자 수"]:
    assert find(query)[0] == word, query
assert find("word count",1)[0] == ["text_stats"]
assert find("exclude:json_keys json_keys")[0] == []
assert find("app:development.json json_keys_typo")[0] == []
for mode in ["first:", "multi:"]:
    request = mode + "json_keys|JSON_POINTER|table_join|table_join_missing|data_codec|json_keys"
    for deferred in [False, True]:
        responses = mcp(deferred, request)
        for response in responses:
            assert response["task_offsets"] == [0,None,1,None,2,0], response
    assert report(mode+"試算表統計|簡報預覽|json_keys|office_read")["task_offsets"] == [
        0 if sheet else None, len(sheet) if word else None, len(sheet)+len(word), len(sheet) if word else None]
print("複合工具名稱精確比對、跨平台 Office 查詢和受限 MCP 清單通過")


# 同一份查詢在一般與按需 MCP 中都只能使用明確允許的工具。
request = "brief:first:試算表統計 | Word 字數統計 | json_keys | 簡報預覽"
for deferred in [False, True]:
    for page in mcp(deferred, request):
        assert page["task_offsets"] == [None, None, 0, None], page
    if sheet and word:
        pages = mcp(deferred, request, ["spreadsheet_read", "office_read"])
        for page in pages:
            assert page["task_offsets"] == [0, 1, 2, 1], page
        names = ([tool["name"] for page in pages for tool in page["tools"]] if deferred else
                 [tool["mcp_name"] for tool in pages[0]["matches"]])
        assert names == ["spreadsheet_read", "office_read", "json_keys"], names
print("跨應用程式工作清單與 Office 授權範圍核對通過")

# 工具探索接受輸入法產生的全形文字，分頁回傳仍需保留使用者原文。
def wide(text):
    return "".join(chr(ord(c)+0xfee0) if "!" <= c <= "~" else "　" if c == " " else c for c in text)


for narrow in ["brief:first:cli.json_keys|計算機", "app:development.json param:mode=sort",
               "cli:name:json_*,table_join exclude:json_tools", "cli:args:()", "- cli:args:()\n- cli.text_stats",
               "first:文字統計 | cli.text_stats | cli.missing_tool", "RAID 60"]:
    reference = report(narrow, 3)
    assert reference["matches"], narrow
    assert report(wide(narrow), 3) == reference, narrow
assert report("１．ｃｌｉ．ｊｓｏｎ＿ｋｅｙｓ\n２．計算機")["task_offsets"] == [0, 1]
assert report(wide("- [x] cli.calculate\n- [ ] cli.json_keys"))["task_offsets"] == [None, 0]
assert not find("ｍｕｌｔｉ：計算機｜｜文字統計")[0]
for deferred in (False, True):
    for request in ("brief:" + filtered, "first:cli.json_keys|cli.calculate|cli.json_pointer|cli.data_codec"):
        ref = mcp(deferred, request)
        actual = mcp(deferred, wide(request))
        for page in ref:
            if "query" in page:
                assert page["query"] == request
                page["query"] = wide(request)
        assert actual == ref, (request, actual)
print("全形查詢、參數、清單、授權與原文分頁通過")

preview = report("schema:cli.json_tools", 1)["matches"][0]
assert preview["inputSchema"] == report("cli.json_tools", 1)["matches"][0]["tool"]["parameters"]
assert "tool" not in preview and "description" not in preview
preview, more = mcp(False, "schema:first:cli.json_tools|cli.table_query|cli.calculate|cli.data_codec")
assert preview["task_offsets"] == [0,1,None,2]
assert more["tools"] == ["cli.data_codec"]
assert more["inputSchemas"] == [report("schema:cli.data_codec",1)["matches"][0]["inputSchema"]]
print("CLI 和桌面工具參數預覽、跨頁對齊及拒絕清單通過")
