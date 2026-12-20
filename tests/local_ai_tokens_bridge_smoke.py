"""在隔離 Linux 容器中驗證一般帳號的分詞背景工作和 MCP 權限。"""
import json
import os
import socket
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

binary = sys.argv[1]
uid = os.geteuid()
assert uid != 0
request = {"content": "提示詞"}
reply = {"model": "local", "count": 3}
job = {"job": "38c9e062-15a9-407a-9ae0-b39ad74bf785"}

def serve(server):
    for name, response in [("local_ai_tokens", job), ("tokens_result", job), ("tokens_result", reply)]:
        while True:
            conn, _ = server.accept()
            with conn:
                conn.settimeout(3)
                raw = conn.makefile("rb").read()
                if raw == b"k":
                    conn.sendall(b"\x00\x00")
                    continue
                assert raw.startswith(b"Pmcp\t"), raw
                msg = json.loads(raw[5:])
                assert msg["namespace"] == "provider" and msg["name"] == name, msg
                if name == "local_ai_tokens":
                    assert json.loads(msg["arguments"]["request"]) == request
                else:
                    assert msg["arguments"] == job
                conn.sendall(b"m\t" + json.dumps(response).encode())
                break

def mcp(allow):
    calls = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name="local_ai_tokens",
             arguments=dict(request=json.dumps(request)))),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **call))+"\n" for call in calls)
    args = ["--desktop-agent"] if allow else ["--allow", "text_stats"]
    out = subprocess.check_output([binary, "--mcp", *args], input=data, text=True, timeout=8)
    return json.loads(out.splitlines()[-1])

assert "error" in (denied := mcp(False)) or denied["result"]["isError"]
with socket.socket(socket.AF_UNIX) as server, ThreadPoolExecutor(max_workers=1) as pool:
    server.settimeout(4)
    server.bind(f"\0agenticos-open-v1-{uid}")
    server.listen()
    for request, reply in [
        (request, reply),
        ({"messages":[{"role":"user","content":"本週報告"}],"context_window":"auto","reserve_output":20},
         {"model":"local","count":28,"scope":"messages",
          "context":{"scope":"messages","window":128,"reserve_output":20,"required":48,
                     "remaining":80,"fits":True}}),
    ]:
        for cli in (True, False):
            task = pool.submit(serve, server)
            if cli:
                out = subprocess.check_output([binary, "--local-ai-tokens"], input=json.dumps(request),
                                              text=True, timeout=8)
                result = json.loads(out)
            else:
                data = mcp(True)
                assert "result" in data and not data["result"]["isError"], data
                result = data["result"]["structuredContent"]
            task.result()
            assert result == reply, result
print("一般帳號純文字與對話預算 CLI、桌面 Agent 背景工作、查詢及 MCP 拒絕通過")
