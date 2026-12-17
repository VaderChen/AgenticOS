"""用獨立解碼器比對郵件本文、折行及任意二進位資料。"""
import json
from email.header import Header, decode_header, make_header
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
for query in ["郵件本文解碼", "quoted printable", "メール本文デコード", "메일 본문 디코딩",
              "解碼郵件主旨","decode email subject","メール件名デコード","메일 제목 디코딩"]:
    found = json.loads(run("--find-tools", query, "--limit", "1", "--json"))
    assert found["matches"][0]["tool"]["name"] == "data_codec", found

subject = "mime-subject"
title = "週會 🧩 _ 10:00"
encoded = run("--codec", "utf8", subject, data=title.encode()).decode()
for value in ["A", "x"*38+"🧩", title*40, "日本語 한국어", "A=B_C?"]:
    words = run("--codec", "utf8", subject, data=value.encode())
    assert max(map(len, words.split())) <= 75
    assert str(make_header(decode_header(words.decode()))) == value
    external = Header(value, "utf-8", maxlinelen=55).encode(linesep="\r\n")
    assert run("--codec", subject, "utf8", data=external.encode()) == value.encode()
mixed = b"Re: =?UTF-8?Q?=E4=BD=A0_?=\r\n =?utf-8?b?5aW9?= =?US-ASCII?Q?=5F?= !"
assert run("--codec", subject, "utf8", data=mixed).decode() == "Re: 你 好_ !"
assert run("--transform", json.dumps([dict(op="codec", **{"from":subject,"to":"utf8"})]), data=mixed).decode() == "Re: 你 好_ !"
for bad in [b"=?utf-8?B?QQ?=", b"=?utf-8?Q?=FF?=", b"=?ASCII?Q?abc?=", b"=?utf-8?B?Cg==?=",
            b"=?UTF-8?Q?=0D?=", b"=?utf-8?Q?=xx?=", b"=?utf-8?Q?"+b"a"*64+b"?=", b"A\nBcc: x",
            b"=?utf-8?Q?=E4?= =?utf-8?Q?=BD=A0?=", b"=?US-ASCII?Q?=C3=A9?="]:
    result = subprocess.run([sys.argv[1],"--codec",subject,"utf8"],input=bad,capture_output=True)
    assert result.returncode and not result.stdout,bad
for deferred in (False, True):
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                dict(method="notifications/initialized")]
    for source, target, text in [("hex", qp, sample.hex()), (qp, "hex", dump.decode()), ("utf8",subject,title), (subject,"utf8",encoded)]:
        call = dict(name="data_codec", arguments={"from": source, "to": target, "text": text})
        params = dict(name="agenticos.call", arguments=call) if deferred else call
        requests.append(dict(id=len(requests), method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    args = ["--mcp", "--allow", "data_codec"] + (["--defer-tools"] if deferred else [])
    replies = {r["id"]: r["result"] for r in map(json.loads, run(*args, data=wire.encode()).splitlines())}
    for rid, value in [(2, dump.decode()), (3, sample.hex().upper()), (4,encoded), (5,title)]:
        assert replies[rid]["structuredContent"] == dict(text=value, bytes=len(value.encode()))
print("郵件主旨、Python email 及 quopri 比對、二進位往返、1 MiB、錯誤輸入、四語搜尋、轉換管線與兩種 MCP 通過")
