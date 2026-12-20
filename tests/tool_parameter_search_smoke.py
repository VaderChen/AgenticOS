"""驗證參數與列舉值篩選、工具別名、MCP 分頁及按需呼叫。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def search(query, limit=3, offset=0):
    output = subprocess.check_output([binary, "--find-tools", query, "--json", "--limit",
                                      str(limit), "--offset", str(offset)], timeout=15)
    page = json.loads(output)
    return [m["tool"]["name"] for m in page["matches"]], page["next_offset"]


assert search("檔案大小", 2)[0] == ["host_file_stat", "host_filtered_search"]
for query, expected in [
    ("檔名篩選", "host_filtered_search"),
    ("搜尋深度", "host_filtered_search"),
    ("指定子資料夾搜尋文字", "host_filtered_text_search"),
    ("按類別找檔案", "host_filtered_search"),
    ("search text by file category", "host_filtered_text_search"),
    ("種類でファイル検索", "host_filtered_search"),
    ("분류별 내용 검색", "host_filtered_text_search"),
]:
    first, _ = search(query, 1)
    assert first == [expected], (query, first)

for q in ["cli:param:*=sort app:development.json", "param:*=sort param:*=reverse cli.json_tools",
          "PARAM:*=sort param:text JSON 鍵名排序", "cli:param:mode=sort app:development.json", "param:mode=sort cli.json_tools",
          "CLI:PARAM:mode=sort param:text JSON 鍵名排序"]:
    assert search(q) == (["json_tools"], None), (q, search(q))
for q in ["param:*", "param:*=", "param:*=Sort cli.json_tools", "param:*=sor cli.json_tools",
          "param:*=sort param:*=missing cli.json_tools", "param:*=text cli.json_tools", "param:", "param:=sort", "param:mode=", "param:mode=unknown cli.json_tools",
          "param:text=anything cli.json_tools", "desktop:param:mode=sort cli.json_tools",
          "param:mode=sort param:missing app:development.json"]:
    assert search(q) == ([], None), q

assert search("param:*=true param:*=32 param:base cli.calculate_integer") == (["calculate_integer"], None)
assert search("param:base=true cli.calculate_integer") == ([], None)

# inputs: 允許多帶欄位，依各工具宣告取子集合，絕不擴充實際呼叫的參數。
pool = "cli:inputs:text,pointer,mode=sort app:development.json"
eligible = ["json_tools", "json_pointer", "json_keys"]
assert search(pool, 16) == (eligible, None), search(pool, 16)
assert search(pool, 1) == (eligible[:1], 1)
assert search(pool, 2, 1) == (eligible[1:], None)
assert search(pool + " param:pointer") == (eligible[1:], None)
assert search(pool + " exclude:json_keys") == (eligible[:2], None)
assert search("ＣＬＩ：ＩＮＰＵＴＳ：ｍｏｄｅ＝ｓｏｒｔ，ｔｅｘｔ　ａｐｐ：development.json") == (eligible[:1], None)
assert search("inputs:text,mode=Sort,pointer app:development.json") == (eligible[1:], None)
assert search("inputs:text,mode,extra args:text,mode=sort cli.json_tools") == (eligible[:1], None)
assert search("inputs:text,mode=sort first:cli.json_tools|cli.json_keys|cli.text_stats") == (["json_tools","text_stats"], None)
assert search("inputs:text,mode=sort cli.current_identity") == ([],None)
assert search("inputs:text=anything,mode=sort cli.json_tools") == ([],None)
assert search("inputs:text,extra cli.json_tools") == ([],None)
for bad in ["", "()", "text,,mode", "text,mode=", "text,text,mode", "text,mode,*=sort",
            "text,mode inputs:text,mode", "text,mode," + ",".join("x"+str(n) for n in range(63))]:
    assert search("inputs:" + bad + " cli.json_tools") == ([], None), bad
local = subprocess.check_output([binary, "--local-tool", "desktop.list_tools",
    json.dumps({"query":"brief:"+pool, "offset":"0"})], timeout=15)
assert json.loads(local)["mcp_names"] == eligible
assert json.loads(local)["params"] == [["mode","text"],["pointer","text"],["pointer","text"]]

# args: 要求完整欄位集合，名稱不受順序影響，列舉值仍區分大小寫。
for q in ["args:text,mode=sort cli.json_tools", "cli:ARGS:mode,text param:*=sort app:development.json",
          "param:mode=sort args:text,mode cli.json_tools", "args:mode,text JSON 鍵名排序"]:
    assert search(q, 1)[0] == ["json_tools"], q
for signature in ["text", "text,extra", "text,text", "mode,text,extra", "mode,text,text",
                  "mode=Sort,text", "mode=,text", "text,*=sort", "text,,mode", "mode,text,",
                  "()", "", "mode,text args:mode,text"]:
    assert search("args:" + signature + " cli.json_tools") == ([], None), signature
assert search("args:() cli.current_identity") == (["current_identity"], None)
assert search("args:() param:path") == ([], None)
first_no_args, next_no_args = search("cli:args:()", 1)
assert next_no_args == 1 and first_no_args + search("cli:args:()", 1, 1)[0] == search("cli:args:()", 2)[0]
local = subprocess.check_output([binary, "--local-tool", "desktop.list_tools",
                                 json.dumps({"query":"cli:args:text,mode=sort app:development.json","offset":"0"})], timeout=15)
assert json.loads(local)["mcp_names"] == ["json_tools"]

regex = "cli:param:mode=regex param:path"
assert search("cli:param:*=regex param:path", 2) == search(regex, 2)
first, cursor = search(regex, 1)
assert cursor == 1 and len(first) == 1
second, _ = search(regex, 1, cursor)
assert first + second == search(regex, 2)[0] and first != second
local = subprocess.check_output([binary, "--local-tool", "desktop.list_tools",
                                 json.dumps({"query": "cli:param:*=regex param:path param:filter", "offset": "0"})], timeout=15)
assert json.loads(local)["mcp_names"] == ["host_filtered_text_search"]

messages = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
            dict(method="notifications/initialized")]
for i, (q, offset) in enumerate([("param:text app:development.json", 0),
                                 ("param:text app:development.json", 1),
                                 ("param:pointer cli.json_pointer", 0),
                                 ("cli:param:*=sort", 0)], 2):
    messages.append(dict(id=i, method="tools/call", params=dict(name="agenticos.search",
                         arguments=dict(query=q, offset=offset))))
messages.append(dict(id=6, method="tools/call", params=dict(name="agenticos.call",
                     arguments=dict(name="json_tools", arguments=dict(mode="sort", text='{"b":2,"a":1}')))))
messages.append(dict(id=7, method="tools/call", params=dict(name="agenticos.search",
                     arguments=dict(query="cli:param:*=utf8"))))
for i, query in enumerate(["args:text,pointer", "args:mode=sort,text", "args:text", "args:()"], 8):
    messages.append(dict(id=i, method="tools/call", params=dict(name="agenticos.search",
                         arguments=dict(query=query))))
for i in range(2):
    messages.append(dict(id=12+i, method="tools/call", params=dict(name="agenticos.search",
                         arguments=dict(query="ids:"+pool, offset=i))))
wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
output = subprocess.check_output([binary, "--mcp", "--defer-tools", "--page-size", "1",
                                  "--allow", "json_keys,json_pointer,json_tools,data_checksums,data_codec",
                                  "--deny", "json_pointer,data_checksums"],
                                 input=wire, text=True, timeout=20)
results = {r["id"]: r["result"]["structuredContent"] for r in map(json.loads, output.splitlines()) if r["id"] > 1}
for i, name in [(2, "json_tools"), (3, "json_keys"), (5, "json_tools"), (7, "data_codec")]:
    page = results[i]
    assert [t["name"] for t in page["tools"]] == [name], page
    assert page["next_offset"] == (1 if i == 2 else None)
assert results[4]["tools"] == []
assert [tool["name"] for tool in results[8]["tools"]] == ["json_keys"]
assert results[8]["next_offset"] is None
assert [tool["name"] for tool in results[9]["tools"]] == ["json_tools"]
assert results[10]["tools"] == results[11]["tools"] == []
assert results[12]["tools"] == ["cli.json_tools"] and results[12]["next_offset"] == 1
assert results[13]["tools"] == ["cli.json_keys"] and results[13]["next_offset"] is None
assert list(json.loads(results[6]["text"])) == ["a", "b"]
print("可用欄位子集合、完整參數比對、參數與選項、四語別名、分頁、MCP 權限及排序呼叫通過")
