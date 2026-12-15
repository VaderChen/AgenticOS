"""使用隔離容器內的桌面通道，不連線到郵件服務。"""
import json
import os
import socket
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

binary = sys.argv[1]
draft = dict(cc="team+copy@example.test", to="one+tag@example.test,two@example.test", subject="會議 #1 & 2", body="中文\n請確認 50% + ?")
args = dict(request=json.dumps(draft, ensure_ascii=False))


def call(name, arguments, allow=None):
    messages = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=arguments)),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
    out = subprocess.check_output([binary, "--mcp", "--allow", allow or name], input=data, text=True, timeout=15)
    reply = json.loads(out.splitlines()[-1])
    if allow:
        assert "error" in reply or reply["result"]["isError"]
        return
    return reply["result"]["structuredContent"]


tools = json.loads(subprocess.check_output([binary, "--find-tools", "app:office.mail", "--json"]))
expected = ["mail_draft_link", "mail_draft_parse"]
if sys.platform == "linux":
    expected.append("desktop_mail_compose")
assert [x["tool"]["name"] for x in tools["matches"]][:len(expected)] == expected
link = call("mail_draft_link", args)
assert "%0D%0A" in link["uri"] and "%2B" in link["uri"]
assert call("mail_draft_parse", link) == draft
call("desktop_mail_compose", args, allow="mail_draft_link,mail_draft_parse")
for bad in [dict(bcc="secret@example.test"), dict(to="x@example.test",cc="X@example.test"), dict(subject="\nBcc: other@example.test"), dict(op="send"), dict(to="x@example.test,,y@example.test")]:
    result = subprocess.run([binary, "--local-tool", "mail_draft_link", json.dumps(dict(request=json.dumps(bad)))],
                            capture_output=True, timeout=15)
    assert result.returncode
print("郵件連結轉換、欄位與授權檢查通過")

if "--mock-desktop" not in sys.argv:
    sys.exit(0)
uid = os.geteuid() or 1000
with socket.socket(socket.AF_UNIX) as server, ThreadPoolExecutor(1) as worker:
    server.settimeout(6)
    server.bind("\0agenticos-open-v1-"+str(uid))
    server.listen()
    for ack, state in [(b"\0", None), (b"\4", "rejected"), (b"", "outcome_unknown")]:
        future = worker.submit(call, "desktop_mail_compose", args)
        with server.accept()[0] as client:
            client.settimeout(5)
            raw = client.makefile("rb").read()
            assert raw == b"l"+link["uri"].encode()
            client.sendall(ack)
        result = future.result()
        assert result["sent"] is False and "中文" not in str(result)
        if state:
            assert result["execution_state"] == state, result
        else:
            assert result["desktop_acknowledged"] is True
    result = call("desktop_mail_compose", dict(request='{"op":"send"}'))
    assert result["dispatched"] is False
    server.settimeout(.1)
    try:
        server.accept()
        raise AssertionError("多餘的桌面操作")
    except socket.timeout:
        pass
assert call("desktop_mail_compose", args)["execution_state"] == "not_dispatched"
print("桌面確認、拒絕、回覆遺失、無桌面及不寄送檢查通過", uid)
