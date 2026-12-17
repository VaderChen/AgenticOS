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
    for line in [expected["sha256"]+"  不存在 a", expected["sha256"]+" *不存在 b",
                 "SHA256 (目錄/檔案) = "+expected["sha256"]]:
        assert run("--check", line, str(path)) == dict(expected, matches=True)
    for line in [expected["sha256"]+"  a\n"+expected["sha256"]+"  b",
                 "SHA256 (a) = "+expected["crc32"], expected["sha256"]+" a"]:
        assert run("--check", line, str(path), ok=False) is None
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
args["expected"] = expected["sha256"] + " *不存在.bin"
lines = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in calls)
out = subprocess.check_output([binary, "--mcp", "--allow", "data_checksums"],
                              input=lines, text=True, timeout=10)
assert json.loads(out.splitlines()[-1])["result"]["structuredContent"] == dict(expected, matches=True)
print("8 MiB 跨區塊檔案、標準輸入、失敗狀態、CLI 和 MCP 校驗通過")

with tempfile.TemporaryDirectory() as folder:
    name = "報表 (12 月).bin"
    path = Path(folder) / name
    path.write_bytes(sample)
    listing = Path(folder) / "SHA256SUMS"
    zero = "0" * 64
    other = zero + "  其他/不存在.bin"
    entry = f"sha-256 (目錄/{name}) = {expected['sha256'].upper()}"
    manifest = f"{other}\r\n\r\n{entry}\r\n"
    listing.write_text(manifest)
    check = ["--manifest", str(listing)]
    assert run(*check, str(path)) == dict(expected, matches=True)
    assert run(*check, "--check", zero, str(path), ok=False) is None
    assert run(*check, "-", data=sample, ok=False) is None
    listing.write_text(f"{zero} *{name}\n")
    assert run(*check, str(path), ok=False) == dict(expected, matches=False)
    for invalid in [other, "", manifest + entry, manifest + f"{zero}  {name}",
                    manifest + "bad", entry.replace(".bin", ".BIN"), manifest + " " * 1048576]:
        listing.write_text(invalid)
        assert run(*check, str(path), ok=False) is None

    def verify(label, listing_text):
        tool = "data_verify_checksum_entry"
        calls[-1]["params"] = dict(name=tool, arguments={
            "text": sample.hex(), "from": "hex", "manifest": listing_text, "filename": label})
        lines = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in calls)
        out = subprocess.check_output([binary, "--mcp", "--allow", tool],
                                      input=lines, text=True, timeout=10)
        return json.loads(out.splitlines()[-1])["result"]

    assert verify(name, manifest)["structuredContent"] == dict(expected, matches=True)
    assert verify(name, f"{zero} *{name}")["structuredContent"] == dict(expected, matches=False)
    for label, bad in [(name, other), (name, manifest + entry), (name, manifest + "bad"),
                       ("目錄/"+name, manifest), ("", manifest)]:
        assert verify(label, bad)["isError"]
    for query in ["按檔名核對校驗碼", "verify checksum by filename"]:
        tools = json.loads(subprocess.check_output([binary, "--find-tools", query, "--limit", "1", "--json"]))
        assert tools["matches"][0]["tool"]["name"] == "data_verify_checksum_entry", tools
print("清單按檔名核對、目錄隔離、同名拒絕、工具搜尋與 MCP 資料比對通過")
