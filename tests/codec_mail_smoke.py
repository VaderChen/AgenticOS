"""用獨立解碼器比對郵件本文、折行及任意二進位資料。"""
import json
import quopri
import subprocess
import sys


def run(*args, data=b""):
    return subprocess.check_output([sys.argv[1], *args], input=data, timeout=20)


qp = "quoted-printable"
sample = bytes(range(256)) * 2 + b"|A  |"
for raw in [b"", b"\r\n\n\r", b"=\t _", "你好".encode(), sample, b"a" * (1 << 20)]:
    body = run("--codec", "raw", qp, data=raw)
    assert all(len(line) <= 76 for line in body.split(b"\r\n"))
    assert quopri.decodestring(body) == raw
    if len(body) <= 1 << 20:
        assert run("--codec", qp, "raw", data=body) == raw
        assert run("--codec", qp, "raw", data=body.replace(b"\r\n", b"\n")) == raw

assert run("--codec", qp, "raw", data=b"=e4=BD=\r\n=A0=20 \t\r\nA_B=\nC") == "你 \r\nA_BC".encode()
for bad in [b"=", b"=0", b"=1g", b"=F=\n0", b"\x00", b"\r", b"\xff"]:
    failed = subprocess.run([sys.argv[1], "--codec", qp, "raw"], input=bad, capture_output=True)
    assert failed.returncode and not failed.stdout, bad

dump = run("--codec", "raw", qp, data=sample)
steps = [{"op": "codec", "from": qp, "to": "base64"},
         {"op": "codec", "from": "base64", "to": "hex"}]
assert run("--transform", json.dumps(steps), data=dump) == sample.hex().upper().encode()
for query in ["郵件本文解碼", "quoted printable", "メール本文デコード", "메일 본문 디코딩"]:
    found = json.loads(run("--find-tools", query, "--limit", "1", "--json"))
    assert found["matches"][0]["tool"]["name"] == "data_codec", found

for deferred in (False, True):
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    for source, target, text in [("hex", qp, sample.hex()), (qp, "hex", dump.decode())]:
        call = dict(name="data_codec", arguments={"from": source, "to": target, "text": text})
        params = dict(name="agenticos.call", arguments=call) if deferred else call
        requests.append(dict(id=len(requests), method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    args = ["--mcp", "--allow", "data_codec"] + (["--defer-tools"] if deferred else [])
    replies = {r["id"]: r["result"] for r in map(json.loads, run(*args, data=wire.encode()).splitlines())}
    for rid, value in [(2, dump.decode()), (3, sample.hex().upper())]:
        assert replies[rid]["structuredContent"] == dict(text=value, bytes=len(value))
print("Python quopri 比對、二進位往返、1 MiB、錯誤輸入、四語搜尋、轉換管線與兩種 MCP 通過")
