"""以 Python 的 Unicode 純量值與 UTF-16 編碼交叉檢查 CLI、Agent 轉換及 MCP。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def run(*args, text):
    return subprocess.check_output([binary, *args], input=text.encode(), timeout=20).decode()


for term, name in [("字元檢視器", "unicode_character"), ("文字轉碼位", "data_codec"),
                   ("Unicode 碼位轉換", "data_codec"), ("Unicode escape", "data_codec"),
                   ("UTF16LE", "data_codec"), ("UTF16BE", "data_codec")]:
    matches = json.loads(run("--find-tools", term, "--limit", "1", "--json", text=""))["matches"]
    assert matches[0]["tool"]["name"] == name, matches

sample = "\0中\r\n🧩👩‍💻e\u0301é\ufeff\ud7ff\ue000\U0010ffff"
points = " ".join(f"U+{ord(ch):04X}" for ch in sample)
raw = sample.encode("utf-16-be")
escaped = "".join("\\u" + raw[i:i+2].hex().upper() for i in range(0, len(raw), 2))
values = {"utf8": sample, "codepoints": points, "unicode-escape": escaped}
for order in ("le", "be"):
    binary_format = "utf16" + order
    encoding = "utf-16-" + order
    values[binary_format + "-hex"] = sample.encode(encoding).hex().upper()
    for content in ("", sample, "\ufeff報表\r\n🧩", "🧩" * 262144):
        data = content.encode(encoding)
        encoded = subprocess.check_output([binary, "--codec", "utf8", binary_format],
                                          input=content.encode(), timeout=20)
        assert encoded == data
        decoded = subprocess.check_output([binary, "--codec", binary_format, "utf8"],
                                          input=data, timeout=20)
        assert decoded == content.encode()
    for damaged in [b"1", "\ud800".encode(encoding, "surrogatepass"), b"a" * 1048577]:
        result = subprocess.run([binary, "--codec", binary_format, "utf8"],
                                input=damaged, capture_output=True, timeout=20)
        assert result.returncode and not result.stdout
for source, text in values.items():
    for target, want in values.items():
        assert run("--codec", source, target, text=text) == want
pipeline = [{"op": "codec", "from": "codepoints", "to": "utf16le-hex"},
            {"op": "codec", "from": "utf16le-hex", "to": "utf16be-hex"},
            {"op": "codec", "from": "utf16be-hex", "to": "unicode-escape"},
            {"op": "codec", "from": "unicode-escape", "to": "utf8"}]
assert run("--transform", json.dumps(pipeline), text=points) == sample
assert run("--codec", "utf8", "unicode-escape", text="🧩" * 262144) == r"\uD83E\uDDE9" * 262144

for options in (["--parallel-queries", "--allow", "data_codec"],
                ["--parallel-queries", "--allow", "data_codec", "--defer-tools"],
                ["--desktop-agent"]):
    args = ["--mcp", *options]
    deferred = "--defer-tools" in options
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    expected = {}
    for source, text in values.items():
        for target, want in values.items():
            call = dict(name="data_codec", arguments={"from": source, "to": target, "text": text})
            params = dict(name="agenticos.call", arguments=call) if deferred else call
            rid = len(requests)
            requests.append(dict(id=rid, method="tools/call", params=params))
            expected[rid] = dict(text=want, bytes=len(want.encode()))
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    for reply in map(json.loads, run(*args, text=payload).splitlines()):
        if reply.get("id") != 1:
            assert reply["result"]["structuredContent"] == expected.pop(reply["id"]), reply
    assert not expected
print("碼位、UTF-16 大小端及跳脫碼的工具搜尋、1 MiB、CLI、Agent、桌面、直接和按需 MCP 通過")
