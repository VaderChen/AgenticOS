"""在隔離 Linux 容器內模擬同帳號桌面，驗證 CLI、MCP 的放映指令。"""
import json
import os
import socket
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

binary = sys.argv[1]
assert os.getuid() != 0 and os.environ.get("AOS_SHOW_SMOKE") == "1"
actions = "start current next previous first last pause resume black reveal loop once manual 3s 5s 10s 15s 30s 60s end white laser pointer pen undoink clearink pen-red pen-blue pen-green pen-yellow pen-white pen-black highlighter back forward shuffle ordered redoink bookmark unbookmark nextmark prevmark reverse".split()


def run(*args, data="", ok=True):
    result = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=8)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    return result.stdout


def mcp(action, deferred=False, error=False, jump=False):
    span = isinstance(action, tuple)
    name = "desktop_slide_range" if span else "desktop_slide_jump" if jump else "desktop_slide_show"
    args = ["--mcp", "--allow", name]
    call = dict(name=name, arguments=dict(first=action[0], last=action[1]) if span else dict(page=action) if jump else dict(action=action))
    if deferred:
        args.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    req = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
           dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in req)
    result = json.loads(run(*args, data=wire).splitlines()[-1])["result"]
    assert result["isError"] == error, result
    return result.get("structuredContent")


def accept(status):
    conn, _ = server.accept()
    with conn:
        conn.settimeout(3)
        request = conn.makefile("rb").read()
        conn.sendall(bytes([status]))
        return request


with socket.socket(socket.AF_UNIX) as server, ThreadPoolExecutor(1) as pool:
    server.bind("\0agenticos-open-v1-"+str(os.getuid()))
    server.listen()
    server.settimeout(5)
    run("--slide-show", "unknown", ok=False)
    for bad in ("0", "-1", "+1", "01", "1.5", "1000000", "2;exit"):
        run("--slide-show", "goto", bad, ok=False)
    for bad in [("0","1"),("2","1"),("1","002"),("1","1000000"),("1:2","3")]:
        run("--slide-show", "range", *bad, ok=False)
        mcp(bad, error=True)
    for i, pages in enumerate([("2","5"),("3","3"),("100000","999999")]):
        request = pool.submit(accept, 0)
        result = json.loads(run("--slide-show","range",*pages)) if not i else mcp(pages, deferred=i==2)
        expected = "range:" + ":".join(pages)
        assert result["action"] == expected and result["dispatched"]
        assert request.result() == b"hslides\t" + expected.encode()
    print("指定範圍放映的 CLI、直接與按需 MCP、非法頁碼拒絕通過")
    for page in ("1","42","999999"):
        request = pool.submit(accept, 0)
        result = json.loads(run("--slide-show","goto",page)) if page=="1" else mcp(page, page=="999999", jump=True)
        assert result == dict(action="goto:"+page, dispatched=True, execution_state="dispatched"), result
        assert request.result() == b"hslides\tgoto:"+page.encode()
    for i, action in enumerate(actions):
        request = pool.submit(accept, 0)
        result = json.loads(run("--slide-show", action)) if i % 3 == 0 else mcp(action, i % 3 == 2)
        assert result == dict(action=action, dispatched=True, execution_state="dispatched"), result
        assert request.result() == b"hslides\t"+action.encode()
    for mode in ("cli", "direct"):
        request = pool.submit(accept, 0)
        result = json.loads(run("--slide-show", "highlighter")) if mode == "cli" else mcp("highlighter", False)
        assert result == dict(action="highlighter", dispatched=True, execution_state="dispatched"), result
        assert request.result() == b"hslides\thighlighter"
    request = pool.submit(accept, 4)
    mcp("start", error=True)
    assert request.result() == b"hslides\tstart"
    print(f"{len(actions)} 種放映動作、CLI、直接及按需 MCP、桌面拒絕派送通過")
