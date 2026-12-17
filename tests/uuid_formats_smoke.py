"""使用 Python UUID 和 Base64 函式庫交叉核對八種格式與 v7 排序。"""
import base64
import json
import subprocess
import sys
import uuid


def run(*args, stdin=""):
    output = subprocess.check_output(
        [sys.argv[1], "--uuid", *args, "--json"], input=stdin, text=True, timeout=15
    )
    return json.loads(output)["values"]


def formats(value):
    return {
        "standard": str(value),
        "upper": str(value).upper(),
        "compact": value.hex,
        "urn": value.urn,
        "braced": "{" + str(value).upper() + "}",
        "decimal": "dec:" + str(value.int),
        "guid_le": "guid-le:" + value.bytes_le.hex(),
        "base64url": base64.urlsafe_b64encode(value.bytes).decode().rstrip("="),
    }


data = [formats(uuid.uuid4()) for _ in range(98)]
data.extend(formats(uuid.UUID(int=n)) for n in (0, 2**128 - 1))
for key in data[0]:
    batch = run("v7", "100", key)
    standard = run("convert", "standard", stdin="\n".join(batch))
    assert len(standard) == 100 and standard == sorted(standard)
    assert [formats(uuid.UUID(v))[key] for v in standard] == batch
    for target in data[0]:
        actual = run("convert", target, stdin="\r\n".join(r[key] for r in data))
        assert actual == [r[target] for r in data]
print("八種格式 6400 筆對照與 800 筆 v7 次序通過")


def mcp(deferred, tool, **args):
    call = dict(name=tool, arguments=args)
    if deferred:
        call = dict(name="agenticos.call", arguments=call)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    command = [sys.argv[1], "--mcp", "--allow", "uuid_generate,uuid_convert,uuid_filter,uuid_inspect"]
    if deferred:
        command.append("--defer-tools")
    reply = subprocess.check_output(command, input=wire, text=True, timeout=15)
    return json.loads(reply.splitlines()[-1])["result"]


for deferred in (False, True):
    for style, other in [("braced", "decimal"), ("decimal", "braced")]:
        ids = mcp(deferred, "uuid_generate", version="v7", format=style, count="20")["structuredContent"]["values"]
        parsed = [uuid.UUID(int=int(s[4:])) if style == "decimal" else uuid.UUID(s) for s in ids]
        assert len(parsed) == 20 and all(value.version == 7 for value in parsed)
        converted = mcp(deferred, "uuid_convert", format=other, text="\n".join(ids))["structuredContent"]["values"]
        assert converted == [formats(value)[other] for value in parsed]
        filtered = mcp(deferred, "uuid_filter", mode="duplicates", format=style,
                       text="\n".join(ids + converted))["structuredContent"]
        assert filtered["values"] == ids and filtered["lines"] == [[n, n+20] for n in range(1, 21)]
    for invalid in ("dec:-1", "dec:+1", "dec:" + str(2**128), "dec:" + "0"*40, "dec:1.0"):
        assert mcp(deferred, "uuid_inspect", text=invalid)["isError"]
print("直接及按需 MCP 產生、跨格式去重、反向轉換和溢位檢查通過")
