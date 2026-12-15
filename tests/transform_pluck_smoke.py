"""由實際工具輸出擷取單欄清單，驗證 CLI、直接和按需 MCP。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def mcp(deferred, params):
    messages = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),dict(id=2,method="tools/list"),
                dict(id=3,method="tools/call",params=params)]
    out = subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"] +
        (["--defer-tools"] if deferred else []), text=True,timeout=15,
        input="".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in messages))
    replies = {r["id"]:r["result"] for r in map(json.loads,out.splitlines())}
    if deferred:
        schema = next(t for t in replies[2]["tools"] if t["name"]=="agenticos.call")["inputSchema"]
        ops = schema["properties"]["steps"]["items"]["properties"]["op"]["enum"]
        assert {"pluck","text_lines"} <= set(ops)
    assert not replies[3]["isError"], replies[3]
    return replies[3]["structuredContent"]["text"]


def run(text, step, expected=None):
    result = subprocess.run([binary, "--transform", json.dumps([step])],
                            input=text, text=True, capture_output=True, timeout=10)
    if expected is None:
        assert result.returncode and not result.stdout, result
    else:
        assert result.returncode == 0 and result.stdout == expected, result


pluck = dict(op="pluck", pointer="")
lines = dict(pluck, lines=True)
run('[]', lines, "")
run('["",null,false,"007",1e999,9007199254740993]', lines,
    "\nnull\nfalse\n007\n1e999\n9007199254740993\n")
run('[{"a/b":[1,2]},{"a/b":1e999}]', dict(pluck, pointer="/a~1b"), "[[1,2],1e999]")
run('{"rows":["甲"]}\n\n{"rows":["乙"]}', dict(lines, rows_pointer="/rows", **{"from":"jsonl"}), "甲\n乙\n")
for text in ['["ok",{}]', '[[]]', r'["\n"]', r'["\r"]']:
    run(text, lines)
for text in ['[{}]', '[{"a":1,"a":2}]']:
    run(text, dict(lines, pointer="/a"))
run('[0]', dict(lines, unknown=True))
run('['+'0,'*131070+'0]', lines, "0\n"*131071)

raw = "id=X10 id=X2 id=X10"
pattern = "id=(?P<key>X[0-9]+)"
steps = [dict(op="regex_records",pattern=pattern),dict(lines,pointer="/key"),
         dict(op="text_lines",mode="unique"),dict(op="text_lines",mode="asc")]
target = "X2\nX10\n"
assert mcp(False,dict(name="data_pipeline",arguments=dict(text=raw,steps=json.dumps(steps)))) == target
call = dict(name="regex_test",arguments=dict(request=json.dumps(dict(text=raw,pattern=pattern,records=True))),
            steps=[dict(steps[1],rows_pointer="/records"),*steps[2:]])
assert mcp(True,dict(name="agenticos.call",arguments=call)) == target
print("單欄陣列、逐行清單、巢狀 JSONL 與 MCP 取值、去重、排序通過")
