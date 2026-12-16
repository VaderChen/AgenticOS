"""以 Python 標準函式庫交叉驗證三種 Base85、轉換管線和 MCP。"""
import base64
import json
import subprocess
import sys


def run(*args, data=b""):
    return subprocess.check_output([sys.argv[1], *args], input=data, timeout=20)


sample = bytes(8) + bytes(range(256)) + b"\xff\xff\xff\xff"
limit = 1 << 20
cases = []
for fmt, encode, invalid in [
    ("ascii85", base64.a85encode, [b"!z", b"uuuuu", b"<~z", b"~>", b"z" * (limit // 4 + 1)]),
    ("base85", base64.b85encode, [b"~~~~~", b"z", b"00 00", b"\x00"]),
]:
    for raw in [b"", bytes(limit), b"\xff" * limit, *(sample[:n] for n in range(1, 9)),
                *(sample + bytes(n) for n in range(4))]:
        encoded = encode(raw)
        assert run("--codec", "raw", fmt, data=raw) == encoded
        if len(encoded) <= limit:
            assert run("--codec", fmt, "raw", data=encoded) == raw
    for data in invalid + [b"!", b"\xff"]:
        result = subprocess.run([sys.argv[1], "--codec", fmt, "raw"], input=data, capture_output=True)
        assert result.returncode and not result.stdout, (fmt, data[:10])
    found = json.loads(run("--find-tools", fmt, "--limit", "1", "--json"))
    assert found["matches"][0]["tool"]["name"] == "data_codec"
    cases.extend([("hex", fmt, sample.hex(), encode(sample).decode()),
                  (fmt, "hex", encode(sample).decode(), sample.hex().upper())])

# ZeroMQ RFC 32。支援 Python 3.13 之前尚未提供 z85encode 的環境。
binary = bytes.fromhex("864FD26FB559F75B")
assert run("--codec", "raw", "z85", data=binary) == b"HelloWorld"
assert run("--codec", "z85", "raw", data=b"HelloWorld") == binary
assert run("--codec", "z85", "raw", data=b"00000") == bytes(4)
for raw in [b"", sample, bytes(range(256)) * 2048]:
    encoded = run("--codec", "raw", "z85", data=raw)
    if hasattr(base64, "z85encode"):
        assert encoded == base64.z85encode(raw)
    assert run("--codec", "z85", "raw", data=encoded) == raw
for source,target,data in [("z85","raw",b"1234"), ("z85","raw",b"#####"),
                           ("z85","raw",b"abc d"), ("raw","z85",b"abc")]:
    result = subprocess.run([sys.argv[1], "--codec", source, target], input=data, capture_output=True)
    assert result.returncode and not result.stdout
cases.extend([("hex","z85",binary.hex(),"HelloWorld"), ("z85","hex","HelloWorld",binary.hex().upper())])
assert json.loads(run("--find-tools","Z85","--limit","1","--json"))["matches"][0]["tool"]["name"] == "data_codec"
assert run("--transform", json.dumps([{"op":"codec","from":"z85","to":"hex"}]), data=b"HelloWorld") == binary.hex().upper().encode()

wrapped = base64.a85encode(sample, adobe=True, wrapcol=19)
steps = [{"op": "codec", "from": "ascii85", "to": "base85"}]
assert run("--transform", json.dumps(steps), data=wrapped) == base64.b85encode(sample)

for deferred in (False, True):
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    for source, target, text, _ in cases:
        call = dict(name="data_codec", arguments={"from": source, "to": target, "text": text})
        params = dict(name="agenticos.call", arguments=call) if deferred else call
        requests.append(dict(id=len(requests), method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    args = ["--mcp", "--allow", "data_codec"] + (["--defer-tools"] if deferred else [])
    replies = {r["id"]: r["result"] for r in map(json.loads, run(*args, data=wire.encode()).splitlines())}
    for rid, (_, _, _, value) in enumerate(cases, 2):
        assert replies[rid]["structuredContent"] == dict(text=value, bytes=len(value))
print("三種 Base85、尾組、上限、錯誤輸入、搜尋、轉換管線及兩種 MCP 通過")
