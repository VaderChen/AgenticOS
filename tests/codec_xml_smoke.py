"""用獨立 XML 解析器檢查文字節點、屬性、CLI、Agent 與兩種 MCP 呼叫。"""
import json
import subprocess
import sys
import xml.etree.ElementTree as ET


def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data.encode(), timeout=20).decode()


sample = """<例 id="1">A&B '🧩'</例>\r\n\t&amp;]]>"""
encoded = run("--codec", "utf8", "xml-text", data=sample)
elem = ET.fromstring(f'<x a="{encoded}">{encoded}</x>')
assert elem.text == elem.get("a") == sample
assert run("--codec", "xml-text", "utf8", data=encoded) == sample
refs = "&amp;lt; &#x1F9E9;&#20013;&#x10ffff;"
want = "&lt; 🧩中\U0010ffff"
assert run("--codec", "xml-text", "utf8", data=refs) == want
assert run("--codec", "utf8", "xml-text", data="&" * 1048576) == "&amp;" * 1048576
steps = [{"op": "codec", "from": "xml-text", "to": "hex"},
         {"op": "codec", "from": "hex", "to": "utf8"}]
assert run("--transform", json.dumps(steps), data=encoded) == sample
for arg, raw in [("utf8", b"\0"), ("utf8", b"\xff"), ("xml-text", b"&#x1;"),
                 ("xml-text", b"&amp;&bogus;"), ("xml-text", b"&#x+1;")]:
    proc = subprocess.run([sys.argv[1], "--codec", arg, "xml-text"], input=raw,
                          capture_output=True, timeout=10)
    assert proc.returncode and not proc.stdout
for query in ["XML 實體解碼", "XML escape", "XML エスケープ", "XML 이스케이프"]:
    found = json.loads(run("--find-tools", query, "--limit", "1", "--json"))
    assert found["matches"][0]["tool"]["name"] == "data_codec", found
for deferred in (False, True):
    args = ["--mcp", "--allow", "data_codec"]
    if deferred:
        args.append("--defer-tools")
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    for source, target, text in [("utf8", "xml-text", sample), ("xml-text", "utf8", refs)]:
        call = dict(name="data_codec", arguments={"from": source, "to": target, "text": text})
        params = dict(name="agenticos.call", arguments=call) if deferred else call
        requests.append(dict(id=len(requests), method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    replies = {r["id"]: r["result"] for r in map(json.loads, run(*args, data=wire).splitlines())}
    for rid, value in [(2, encoded), (3, want)]:
        assert replies[rid]["structuredContent"] == dict(text=value, bytes=len(value.encode()))
print("XML 文字與屬性、數字參照、錯誤輸入、1 MiB、四語搜尋、轉換管線和兩種 MCP 通過")
