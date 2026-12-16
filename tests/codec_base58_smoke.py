"""用 Python 任意精度整數獨立核對 Base58btc、管線和 MCP。"""
import json
import subprocess
import sys

binary = sys.argv[1]
alphabet = b"123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"


def encode(data):
    number = int.from_bytes(data, "big")
    out = bytearray()
    while number:
        number, remainder = divmod(number, 58)
        out.append(alphabet[remainder])
    return b"1" * (len(data) - len(data.lstrip(b"\0"))) + out[::-1]


def run(*args, data=b""):
    return subprocess.check_output([binary, *args], input=data, timeout=15)


for raw in [b"", b"Hello World!", b"\0\0\1", bytes(range(256)), bytes(4096), b"\xff"*4096]:
    text = encode(raw)
    assert run("--codec", "raw", "base58", data=raw) == text
    assert run("--codec", "base58", "raw", data=text) == raw
for source, target, text in [
    ("raw", "base58", bytes(4097)), ("base58", "raw", b"1"*4097),
    ("base58", "raw", b"z"*5594), ("base58", "raw", b"1"*5595),
    *(("base58", "raw", bytes([x])) for x in b"0OIl \n\xff"),
]:
    result = subprocess.run([binary, "--codec", source, target], input=text, capture_output=True, timeout=15)
    assert result.returncode and not result.stdout

steps = [{"op": "codec", "from": "base58", "to": "hex"}, {"op": "codec", "from": "hex", "to": "utf8"}]
assert run("--transform", json.dumps(steps), data=b"2NEpo7TZRRrLZSi2U") == b"Hello World!"
assert json.loads(run("--find-tools", "Base58", "--limit", "1", "--json"))["matches"][0]["tool"]["name"] == "data_codec"
for mode in [[], ["--defer-tools"]]:
    msgs = [
        dict(id=1, method="initialize", params={"protocolVersion":"2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params={"name":"data_codec","arguments":{"text":"112","from":"base58","to":"hex"}}),
    ]
    if mode:
        msgs[-1]['params'] = dict(name='agenticos.call', arguments=msgs[-1]['params'])
    request = b"".join(json.dumps({"jsonrpc":"2.0", **msg}).encode()+b"\n" for msg in msgs)
    reply = json.loads(run("--mcp", "--allow", "data_codec", *mode, data=request).splitlines()[-1])
    assert reply["result"]["structuredContent"] == {"text":"000001","bytes":6}, reply
print("Base58btc 邊界、管線、工具搜尋與 MCP 通過")
