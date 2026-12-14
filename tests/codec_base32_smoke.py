"""以 Python 標準函式庫比對二進位資料、MCP 轉換和校驗結果。"""
import base64
import hashlib
import json
import subprocess
import sys

binary = sys.argv[1]


def invoke(*args, data=b""):
    return subprocess.check_output([binary, *args], input=data, timeout=30)


def check_mcp(fmt, encoded, raw):
    checksum = hashlib.sha256(raw).hexdigest()
    requests = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
    ]
    for i, (name, options) in enumerate([
        ("data_codec", {"to": "hex"}),
        ("data_checksums", {"expected": checksum}),
    ], 2):
        arguments = {"from": fmt, "text": encoded.decode("ascii"), **options}
        requests.append(dict(id=i, method="tools/call", params=dict(name=name, arguments=arguments)))
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **r)) + "\n" for r in requests)
    replies = invoke("--mcp", "--allow", "data_codec,data_checksums", data=payload.encode())
    calls = {r["id"]: r["result"] for r in map(json.loads, replies.splitlines()) if "id" in r}
    assert not calls[2]["isError"] and not calls[3]["isError"], calls
    assert calls[2]["structuredContent"]["text"] == raw.hex().upper()
    result = calls[3]["structuredContent"]
    assert result["sha256"] == checksum and result["matches"] and result["bytes"] == len(raw)


sample = bytes(range(256))
for fmt, encode in [("base32", base64.b32encode), ("base32hex", base64.b32hexencode)]:
    for size in [0, 1, 2, 3, 4, 5, 256, 4097, 655355]:
        raw = (sample * ((size + 255) // 256))[:size]
        encoded = encode(raw)
        assert invoke("--codec", "raw", fmt, data=raw) == encoded, (fmt, size)
        assert invoke("--codec", fmt, "raw", data=encoded.lower()) == raw, (fmt, size)
    check_mcp(fmt, encode(sample), sample)
    assert invoke("--codec", "raw", fmt, data=sample * 4096) == encode(sample * 4096)
    print(fmt, "二進位對照、1 MiB 邊界、MCP 編解碼與校驗碼通過")
