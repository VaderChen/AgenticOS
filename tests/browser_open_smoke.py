"""隔離 Linux 桌面通道，核對 CLI、直接與延遲 MCP 的網址和受理狀態。"""
import json
import os
import select
import socket
import struct
import subprocess
import sys
import time

cli = sys.argv[1]
url = "https://en.wikipedia.org/wiki/Web_browser"


def check(mode, text, expected=None, status=0, *, batch=False, packet=None, summary=None):
    data = None
    name = "desktop_browser_status" if packet is not None else "desktop_browser_open"
    wait = isinstance(packet, list)
    perf = text == "performance" and wait
    if wait:
        name = "desktop_browser_performance" if perf else "desktop_browser_wait"
    if batch:
        name = "desktop_browser_open_tabs"
    if mode in ("direct", "deferred"):
        args = ["--mcp", "--allow", name]
        params = {"name": name, "arguments": {} if packet is not None else {"urls" if batch else "url": text}}
        if mode == "deferred":
            args.append("--defer-tools")
            params = {"name": "agenticos.call", "arguments": params}
        messages = [
            {"method": "initialize", "id": 1, "params": {"protocolVersion": "2025-11-25"}},
            {"method": "notifications/initialized"},
            {"method": "tools/call", "id": 2, "params": params},
        ]
        data = "".join(json.dumps(dict(msg, jsonrpc="2.0")) + "\n" for msg in messages)
    elif perf:
        args = ["--browser-performance", "--json"]
    elif packet is not None:
        args = ["--browser-status", "--json"] + (["--wait"] if wait else [])
    elif batch:
        args = ["--browser-open", "--tabs"]
        data = text
    elif mode == "stdin":
        args = ["--browser-open", "--stdin"]
        data = text
    else:
        args = ["--browser-open", text]
    with subprocess.Popen([cli, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True) as proc:
        if data:
            proc.stdin.write(data)
        proc.stdin.close()
        proc.stdin = None
        if batch and expected:
            for i, target in enumerate(expected):
                assert select.select([listener], [], [], 5)[0], (mode, proc.poll())
                with listener.accept()[0] as peer:
                    peer.settimeout(3)
                    assert peer.makefile("rb").read() == b"u" + target.encode()
                    peer.sendall(bytes([status if i == len(expected) - 1 else 0]))
        elif wait:
            start = time.monotonic()
            for reply in packet:
                assert select.select([listener], [], [], 5)[0], (mode, proc.poll())
                with listener.accept()[0] as peer:
                    peer.settimeout(3)
                    assert peer.makefile("rb").read() == (b"uperf" if perf else b"ustatus")
                    peer.sendall(reply)
            if text == "timeout":
                count = 1
                while proc.poll() is None:
                    assert time.monotonic() - start < 8
                    if select.select([listener], [], [], 0.1)[0]:
                        with listener.accept()[0] as peer:
                            peer.settimeout(3)
                            assert peer.makefile("rb").read() == b"ustatus"
                            peer.sendall(packet[0])
                        count += 1
                assert 4.9 <= time.monotonic() - start < 8 and 2 <= count <= 18
        elif expected or packet is not None:
            assert select.select([listener], [], [], 5)[0], (mode, proc.poll())
            with listener.accept()[0] as peer:
                peer.settimeout(3)
                assert peer.makefile("rb").read() == (b"ustatus" if packet is not None else b"u" + expected.encode())
                peer.sendall(packet if packet is not None else bytes([status]))
        out, err = proc.communicate(timeout=8)
        assert "private-test" not in out + err
        assert not select.select([listener], [], [], 0)[0]
        ok = summary is not None if packet is not None else expected is not None and status == 0
        result = summary if packet is not None else {"accepted": True}
        if batch and expected:
            ok = True
            result = dict(accepted=status == 0, accepted_count=len(expected) - bool(status),
                          requested=len(text.splitlines()))
        if mode in ("direct", "deferred"):
            reply = json.loads(out.splitlines()[-1])
            if ok:
                assert reply["result"]["structuredContent"] == result, reply
            else:
                assert "error" in reply or reply["result"].get("isError"), reply
        else:
            assert (proc.returncode == 0) == ok, (mode, err)
            if ok:
                assert json.loads(out) == result


with socket.socket(socket.AF_UNIX) as listener:
    listener.bind(f"\0agenticos-open-v1-{os.getuid()}")
    listener.listen()
    def sample(session, stamp, batches=3, visible=1):
        return struct.pack(">BB8Q", 0, 1, 0, session, stamp, visible, batches, 16, 2**40, 2)

    first = sample(1, 500)
    for mode in ["cli", "direct", "deferred"]:
        check(mode, "performance", packet=[first, sample(1, 1502, visible=0)],
              summary=dict(app="Chrome", elapsed_ms=1002, visible_start=True, visible_end=False,
                           update_batches=0, rectangles=0, updated_pixels=0, redraw_notifications=0))
    for end in [sample(2, 1500), sample(1, 1500, 2), sample(1, 500), first[:-1], bytes([4])]:
        check("cli", "performance", packet=[first, end])
    check("cli", "performance", packet=[first + b"x"])

    starting = bytes([0, 1, 0, 1, 1, 0, 0, 0, 0])
    streaming = bytes([0, 1, 0, 2, 1, 5, 0, 3, 32])
    check("cli", "timeout", packet=[starting],
          summary=dict(app="Chrome", state="starting", url_channel=True, width=None, height=None))
    for mode in ["cli", "direct", "deferred"]:
        check(mode, "", packet=[starting, starting, streaming],
              summary=dict(app="Chrome", state="streaming", url_channel=True, width=1280, height=800))
        check(mode, "", packet=[starting, bytes([4])])
        check(mode, "", packet=[starting, bytes([0, 1, 0, 4, 0, 0, 0, 0, 0])],
              summary=dict(app="Chrome", state="failed", url_channel=False, width=None, height=None))
        check(mode, "", packet=[starting, bytes([0, 1, 2, 1, 0, 0, 0, 0, 0])],
              summary=dict(app="Spotify", state="starting", url_channel=False, width=None, height=None))
        check(mode, "", packet=[bytes([0, 1, 0, 0, 0, 0, 0, 0, 0])],
              summary=dict(app=None, state="closed", url_channel=False, width=None, height=None))
        check(mode, "", packet=bytes([0, 1, 0, 2, 1, 5, 0, 3, 32]),
              summary=dict(app="Chrome", state="streaming", url_channel=True, width=1280, height=800))
        check(mode, "", packet=bytes([4]))
    check("cli", "", packet=bytes([0, 1, 2, 1, 0, 0, 0, 0, 0]),
          summary=dict(app="Spotify", state="starting", url_channel=False, width=None, height=None))
    check("cli", "", packet=bytes([0, 1, 0, 2, 1, 0, 0, 0, 0]))
    check("cli", "", packet=bytes([0, 1, 1, 2, 1, 5, 0, 3, 32]))
    check("cli", "https://example.org/書", "https://example.org/%E6%9B%B8")
    check("stdin", url + "\r\n", url)
    check("direct", url, url)
    check("deferred", url, url)
    for status in [3, 4]:
        check("direct", url, url, status)
    for bad in ["file:///tmp/foo", "https:foo", "https:///a", "https://u:private-test@a/",
                "javascript:alert(1)", url + "\n" + url, url + "書" * 500, url + "a" * 4096]:
        check("stdin", bad)
    check("deferred", "file:///tmp/private-test")
    check("direct", url + "?x=private-test", url + "?x=private-test")
    group = [url, "https://example.org/?q=private-test", url]
    for mode in ("cli", "direct", "deferred"):
        check(mode, "\r\n".join(group) + "\r\n", group, batch=True)
        check(mode, "\n".join(group), group[:2], 4, batch=True)
        check(mode, url + "\nfile:///tmp/private-test", batch=True)
        check(mode, "\n".join([url] * 17), batch=True)
        check(mode, "\n".join([url] * 16), [url] * 16, batch=True)
    check("cli", "\n".join([url + "x" * 1200] * 16), batch=True)
print("Chrome 多分頁順序、整批驗證與中途拒絕通過。")
print("Chrome 網址 CLI、MCP、延遲呼叫、拒絕無效網址與桌面拒絕回覆通過。")
