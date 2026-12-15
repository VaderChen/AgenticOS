"""以系統 hexdump 比對位移、ASCII、總長和二進位往返。"""
import json
import os
import subprocess
import sys


def run(*args, data=b""):
    return subprocess.check_output([sys.argv[1], *args], input=data, timeout=20)


def reference(raw):
    return subprocess.check_output(["hexdump", "-Cv"], input=raw, env=dict(os.environ, LC_ALL="C"))


sample = bytes(range(256)) * 2 + b"|A  |"
for size in [0, 1, 7, 8, 9, 15, 16, 17, 32, 256, len(sample)]:
    raw = sample[:size]
    dump = run("--codec", "raw", "hexdump", data=raw)
    assert dump == (reference(raw) if raw else b""), size
    assert run("--codec", "hexdump", "raw", data=dump) == raw
    assert run("--codec", "hexdump", "raw", data=dump.replace(b"\n", b"\r\n")) == raw

full = bytes(range(256)) * 4096
assert run("--codec", "raw", "hexdump", data=full) == reference(full)
for bad in [dump[79:], dump[:-9], dump.replace(b"00000010", b"*"),
            dump.replace(b"|.", b"|A"), dump.replace(b"00 01", b"00 0z"),
            dump.replace(b"00000205", b"00000204"), dump[0:79] + b"*\n" + dump[158:]]:
    failed = subprocess.run([sys.argv[1], "--codec", "hexdump", "raw"], input=bad, capture_output=True)
    assert failed.returncode and not failed.stdout, bad[:80]

steps = [{"op": "codec", "from": "hexdump", "to": "base64"},
         {"op": "codec", "from": "base64", "to": "hex"}]
assert run("--transform", json.dumps(steps), data=dump) == sample.hex().upper().encode()
for query in ["十六進位傾印", "hex dump", "バイナリダンプ", "16진수 덤프"]:
    found = json.loads(run("--find-tools", query, "--limit", "1", "--json"))
    assert found["matches"][0]["tool"]["name"] == "data_codec", found

for deferred in (False, True):
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    for source, target, text in [("hex", "hexdump", sample.hex()), ("hexdump", "hex", dump.decode())]:
        call = dict(name="data_codec", arguments={"from": source, "to": target, "text": text})
        params = dict(name="agenticos.call", arguments=call) if deferred else call
        requests.append(dict(id=len(requests), method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    args = ["--mcp", "--allow", "data_codec"] + (["--defer-tools"] if deferred else [])
    replies = {r["id"]: r["result"] for r in map(json.loads, run(*args, data=wire.encode()).splitlines())}
    for rid, value in [(2, dump.decode()), (3, sample.hex().upper())]:
        assert replies[rid]["structuredContent"] == dict(text=value, bytes=len(value))
print("系統比對、二進位往返、1 MiB、錯誤輸入、四語搜尋、轉換管線與兩種 MCP 通過")
