"""以桌面檔案協定核對 MCP 文字編輯、權限與版本鎖。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def run(*args, data="", ok=True):
    p = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=20)
    assert (p.returncode == 0) == ok, (args[0:2], p.stderr)
    return p.stdout


def args(**request):
    return dict(path=str(path), request=json.dumps(request, ensure_ascii=False))


def local(name="document_read", ok=True, **request):
    reply = run("--local-tool", name, json.dumps(args(**request), ensure_ascii=False), ok=ok)
    if ok:
        return json.loads(reply)


def mcp(name, denied=False, **request):
    messages = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=args(**request))),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
    out = run("--mcp", "--allow", "document_read" if denied else name, data=data)
    reply = json.loads(out.splitlines()[-1])
    if denied:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    assert not reply["result"]["isError"], str(reply)[:300]
    return reply["result"]["structuredContent"]


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    uid = os.geteuid() or 1000
    if not os.geteuid():
        os.chown(root, uid, uid)
    path = root / "中文 文件.md"
    tools = json.loads(run("--find-tools", "app:studio.document-editor", "--json"))["matches"]
    assert [t["tool"]["name"] for t in tools][:3] == ["document_read", "document_create", "document_update"]
    prefix = "a"*4095
    text = prefix+"中🎵\n第二行\n"
    mcp("document_create", denied=True, text=text)
    assert not path.exists()
    created = mcp("document_create", text=text, bom=True, crlf=True)
    assert created["saved"] and path.stat().st_uid == uid
    local("document_create", text="覆蓋", ok=False)
    page = mcp("document_read")
    rev = page["revision"]
    assert page["text"] == prefix and page["next_offset"] == len(prefix)
    assert rev == created["revision"] and page["bom"] and page["crlf"]
    local(offset=4095, ok=False)
    tail = local(offset=4095, revision=rev)
    assert tail["next_offset"] is None and page["text"] + tail["text"] == text
    local("document_update", revision=rev, start=4096, end=4098, text="", ok=False)
    local("document_update", revision=rev, start=0, end=0, text="\0", ok=False)
    saved = mcp("document_update", revision=rev, start=4095, end=4102, text="修改")
    assert saved["revision"] != rev
    local(offset=4095, revision=rev, ok=False)
    local("document_update", revision=rev, start=0, end=0, text="過期", ok=False)
    expected = prefix+"修改\n第二行\n"
    assert path.read_bytes() == b"\xef\xbb\xbf"+expected.replace("\n", "\r\n").encode()
    header, _, _, content = run("--files", "--ui", "document-read", str(path)).split("\n", 3)
    assert header == "T\t"+saved["revision"]+"\t3" and content == expected
    path = root / "empty.txt"
    local("document_create", text="")
    empty = local()
    assert empty["text"] == "" and empty["bytes"] == 0
    local("document_update", revision=empty["revision"], start=0, end=0, text="一\n")
    assert path.read_bytes() == "一\n".encode()
    print("文件跨頁、中文、桌面格式、局部編輯、版本保護及權限通過", uid)
