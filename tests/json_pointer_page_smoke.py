"""以 CLI、直接及按需 MCP 讀取相同的長 JSON 欄位。"""
import json
import subprocess
import sys

binary = sys.argv[1]
name = "json_pointer_page"
path = "/a~1b/~0"
value = '[9007199254740993123456, 1.2300, "' + '描述🌊'.join(['文'] * 450) + '"]'
text = '{"a/b":{"~":' + value + '},"extra":"未選取"}'


def cli(number, source=text, fail=False):
    run = subprocess.run([binary, "--json-tools", "page", path, str(number), "-"],
                         input=source, text=True, capture_output=True, timeout=10)
    assert (run.returncode != 0) == fail, run.stderr
    if not fail:
        return json.loads(run.stdout)


def mcp(deferred, pages):
    args = [binary, "--mcp", "--allow", name]
    if deferred:
        args.append("--defer-tools")
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for number in range(1, pages+2):
        call = dict(name=name, arguments=dict(text=text, pointer=path, page=str(number)))
        if deferred:
            call = dict(name="agenticos.call", arguments=call)
        messages.append(dict(id=number+1, method="tools/call", params=call))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    output = subprocess.check_output(args, input=wire, text=True, timeout=20)
    replies = [json.loads(line)["result"] for line in output.splitlines()][1:]
    assert replies[-1]["isError"]
    return [reply["structuredContent"] for reply in replies[:-1]]


first = cli(1)
pages = first["pages"]
assert pages >= 3
chunks = [first] + [cli(n) for n in range(2, pages+1)]
assert "".join(row["chunk"] for row in chunks) == value
assert [row["next_page"] for row in chunks] == [*range(2, pages+1), None]
assert mcp(False, pages) == mcp(True, pages) == chunks
cli(0, fail=True)
cli(1, '{"a/b":{"~":1,"~":2}}', fail=True)
print("JSON 欄位跨頁、原始數字、跳脫路徑、重複鍵、直接及按需 MCP 通過")
