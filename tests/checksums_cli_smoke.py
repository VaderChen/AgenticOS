"""比對多區塊讀取、標準輸入、編碼和 MCP 的校驗結果。"""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zlib

binary = sys.argv[1]


def run(*args, data=b"", ok=True):
    result = subprocess.run([binary, "--checksums", "--json", *args], input=data,
                            capture_output=True, timeout=30)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    return json.loads(result.stdout) if result.stdout else None


def reference(data):
    return dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest(),
                crc32=f"{zlib.crc32(data):08x}", matches=None)


with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "二進位.bin"
    data = bytes(range(256)) * 32768 + b"\r\n\0"
    path.write_bytes(data)
    expected = reference(data)
    assert run(str(path)) == expected == run("-", data=data)
    assert run("--check", expected["sha256"].upper(), str(path)) == dict(expected, matches=True)
    assert run("--check", "00000000", str(path), ok=False) == dict(expected, matches=False)
    assert run("--from", "utf8", str(path), ok=False) is None
    assert run(folder, ok=False) is None
    assert run("--check", "", ok=False) is None

sample = bytes(range(256))
expected = reference(sample)
assert run("--from", "hex", data=sample.hex().encode()) == expected
args = {"text": sample.hex(), "from": "hex", "expected": expected["crc32"]}
calls = [
    dict(id=1, method="initialize", params={"protocolVersion":"2025-11-25"}),
    dict(method="notifications/initialized"),
    dict(id=2, method="tools/call", params={"name":"data_checksums","arguments":args}),
]
lines = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in calls)
out = subprocess.check_output([binary, "--mcp", "--allow", "data_checksums"],
                              input=lines, text=True, timeout=10)
result = json.loads(out.splitlines()[-1])["result"]
assert not result["isError"] and result["structuredContent"] == dict(expected, matches=True)
print("8 MiB 跨區塊檔案、標準輸入、失敗狀態、CLI 和 MCP 校驗通過")
