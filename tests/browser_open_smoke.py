"""隔離 Linux 桌面通道，核對 CLI、直接與延遲 MCP 的網址和受理狀態。"""
import copy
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


def check(mode, text, expected=None, status=0, *, batch=False, packet=None, summary=None, legacy=False, v3=False):
    data = None
    name = "desktop_browser_status" if packet is not None else "desktop_browser_open"
    wait = isinstance(packet, list)
    gpu = text == "gpu" and wait
    web = text == "webview" and wait
    perf = text == "performance" and wait
    if wait:
        name = "desktop_browser_performance" if perf else "desktop_browser_wait"
    if gpu:
        name = "desktop_gpu_clients"
    if web:
        name = "desktop_webview_performance"
    if text == "render":
        name = "desktop_render_performance"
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
    elif text == "render":
        args = ["--render-performance", "--json"]
    elif gpu:
        args = ["--gpu-clients", "--json"]
    elif web:
        args = ["--webview-performance", "--json"]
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
            for index, reply in enumerate(packet):
                if web or (text == "render" and index in (0, 3)):
                    request = b"uwebperf" if legacy and index % 2 else b"uwebperf2"
                elif gpu:
                    request = (b"ugpu6", b"ugpu5", b"ugpu4", b"ugpu3")[packet[:index].count(bytes([4]))]
                else:
                    request = b"uperf2" if perf or text == "render" else b"ustatus"
                if request in (b"uwebperf2", b"uperf2"):
                    if v3:
                        request = request[:-1] + b"3"
                    else:
                        assert select.select([listener], [], [], 5)[0], (mode, proc.poll())
                        with listener.accept()[0] as peer:
                            peer.settimeout(3)
                            assert peer.makefile("rb").read() == request[:-1] + b"3"
                            peer.sendall(bytes([4]))
                assert select.select([listener], [], [], 5)[0], (mode, proc.poll())
                with listener.accept()[0] as peer:
                    peer.settimeout(3)
                    assert peer.makefile("rb").read() == request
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
    gpu = bytes([0,4,11,2,0,2,0,128,0x10,2,3,129,0x10,0xde])
    gpu += struct.pack(">HQQHQQHQQHQQ", 6, 2**34, 2**33, 0, 0, 0, 0, 0, 0, 1, 0, 0)
    for mode in ["cli", "direct", "deferred"]:
        legacy = dict(browser_app="Chrome",clients={
            "browser":dict(attached=True,partial=False,nodes=["AMD renderD128"],rss_processes=6,rss_bytes=2**34,rss_anon_bytes=2**33),
            "browser_display":dict(attached=True,partial=True,nodes=[],rss_processes=0,rss_bytes=None,rss_anon_bytes=None),
            "webview":dict(attached=False,partial=False,nodes=[],rss_processes=0,rss_bytes=None,rss_anon_bytes=None),
            "chat":dict(attached=True,partial=False,nodes=["NVIDIA renderD129"],rss_processes=1,rss_bytes=0,rss_anon_bytes=0)})
        check(mode, "gpu", packet=[bytes([4])]*3+[gpu], summary=legacy)
        counters = struct.pack(">HQBHQB",2,2**38,0,0,0,1)
        current = bytes([0,5])+gpu[2:]+counters
        for item in legacy["clients"].values():
            item["engine_times"] = []
        legacy["clients"]["browser"]["engine_times"] = [
            dict(node="renderD128",engine_time_ns=2**38,reporting_clients=2,partial=False)]
        legacy["clients"]["chat"]["engine_times"] = [
            dict(node="renderD129",engine_time_ns=None,reporting_clients=0,partial=True)]
        check(mode, "gpu", packet=[bytes([4])]*2+[bytes([0,2]),current], summary=legacy)
        legacy["clients"]["chat"]["engine_times"][0].update(engine_time_ns=0,reporting_clients=1,partial=False)
        check(mode, "gpu", packet=[current[:-11]+struct.pack(">HQB",1,0,0)], summary=legacy)
        recent = bytes([0,6])+gpu[2:]+struct.pack(">HQBHQHQBHQ",2,2**38,0,1250,2500000000,1,0,0,0,0)
        legacy["clients"]["browser"]["engine_times"][0].update(engine_ms_per_second=2000.0,interval_ms=1250)
        legacy["clients"]["chat"]["engine_times"][0].update(engine_ms_per_second=None,interval_ms=None)
        check(mode,"gpu",packet=[bytes([4]),recent],summary=legacy)
        resident = copy.deepcopy(legacy)
        for item in resident["clients"].values():
            item["buffer_memory"] = []
        resident["clients"]["browser"]["buffer_memory"] = [
            dict(node="renderD128",resident_bytes=300,vram_bytes=100,gtt_bytes=200,
                 reporting_clients=2,vram_clients=1,gtt_clients=2,partial=False)]
        resident["clients"]["chat"]["buffer_memory"] = [
            dict(node="renderD129",resident_bytes=None,vram_bytes=None,gtt_bytes=None,
                 reporting_clients=0,vram_clients=0,gtt_clients=0,partial=True)]
        split = len(gpu)+21
        v7 = bytes([0,7])+recent[2:split]+struct.pack(">HQHQHQB",2,300,1,100,2,200,0)
        v7 += recent[split:]+struct.pack(">HQHQHQB",0,0,0,0,0,0,1)
        check(mode,"gpu",packet=[v7],summary=resident)
        legacy["clients"]["chat"]["engine_times"][0].update(engine_ms_per_second=0.0,interval_ms=1000)
        check(mode,"gpu",packet=[recent[:-10]+struct.pack(">HQ",1000,0)],summary=legacy)
        legacy["clients"]["chat"]["engine_times"][0]["partial"]=True
        check(mode,"gpu",packet=[recent[:-11]+struct.pack(">BHQ",1,1000,0)],summary=legacy)
    for bad in (v7[:-1], v7+b"x", v7[:-1]+bytes([2]), v7[:-31]+struct.pack(">HQHQHQB",1,100,1,50,1,60,0),
                v7[:-31]+struct.pack(">HQHQHQB",0,1,0,0,0,0,0), v7[:-31]+struct.pack(">HQHQHQB",1,0,2,0,0,0,0)):
        check("cli","gpu",packet=[bad])
    for bad in (recent[:-1],recent+b"x",recent[:-10]+struct.pack(">HQ",5001,0),recent[:-10]+struct.pack(">HQ",1000,1)):
        check("cli","gpu",packet=[bad])
    for bad in (current[:-1],current+b"x",current[:-1]+bytes([2]),current[:-11]+struct.pack(">HQB",0,45,0)):
        check("cli","gpu",packet=[bad])
    for bad in [gpu[:-18]+struct.pack(">HQQ",0,1,0),gpu[:-8]+struct.pack(">Q",1),gpu[:-1],gpu+b"x",bytes([1]),gpu[:6]+bytes([4])+gpu[7:]]:
        check("cli","gpu",packet=[bad])
    print("GPU 節點 CLI、直接和延遲 MCP 與異常封包通過",flush=True)
    def web_sample(pid, tick, count, visible=1):
        return struct.pack(">BB16Q", 0, 2, pid, tick, 2, visible, 1, 8192,
                           count, 1, 2, 3, count, 0, 2**40 + count * 100,
                           2**41 + count * 4096, count, count * 100)

    begin = web_sample(10, 200, 5)
    finish = web_sample(10, 1207, 8)
    old_result = dict(elapsed_ms=1007, attached_end=2, visible_end=1, dma_active_end=1,
                      decode_buffer_bytes_end=8192, dma_imports=3, dma_rejections=0, raw_frames=0,
                      rle_frames=0, delta_frames=3, unchanged_cpu_frames=0, cpu_payload_bytes=300)
    web_result = dict(old_result, cpu_full_frame_bytes=12288, cpu_saved_bytes=11988,
                      row_delta_frames=3, row_delta_bytes=300)
    for mode in ["cli", "direct", "deferred"]:
        check(mode, "webview", packet=[begin, finish], summary=web_result)
    def v1(sample):
        return bytes([0, 1]) + sample[2:106]
    check("cli", "webview", packet=[bytes([4]), v1(begin), bytes([4]), v1(finish)],
          legacy=True, summary=old_result)
    check("cli", "webview", packet=[bytes([4]), bytes([4])], legacy=True)
    for bad in [finish[:-8] + struct.pack(">Q", 801), finish[:-8] + bytes(8),
                finish[:-16] + struct.pack(">QQ", 9, 800)]:
        check("cli", "webview", packet=[begin, bad])
    for bad in [web_sample(11,1207,8), web_sample(10,1207,4), web_sample(10,200,8)]:
        check("cli", "webview", packet=[begin, bad])
    for bad in [begin[:-1], begin+b"x", v1(begin), web_sample(10,200,5,3)]:
        check("cli", "webview", packet=[bad])
    print("WebView 取樣 CLI、直接與延遲 MCP、計數倒退及無效回覆檢查通過", flush=True)

    def sample(session, stamp, batches=3, visible=1):
        return struct.pack(">BB11Q", 0, 2, 0, session, stamp, visible, batches, 16, 2**40, 2, 4096, 0, 2048*visible)

    first = sample(1, 500)
    for mode in ["cli", "direct", "deferred"]:
        check(mode, "performance", packet=[first, sample(1, 1502, visible=0)],
              summary=dict(app="Chrome", elapsed_ms=1002, visible_start=True, visible_end=False,
                           update_batches=0, rectangles=0, updated_pixels=0, redraw_notifications=0,
                           frame_buffer_bytes_start=4096, frame_buffer_bytes_end=4096,
                           previous_frame_bytes_start=0, previous_frame_bytes_end=0,
                           scratch_bytes_start=2048, scratch_bytes_end=0))
    for end in [sample(2, 1500), sample(1, 1500, 2), sample(1, 500), first[:-1], bytes([4])]:
        check("cli", "performance", packet=[first, end])
    check("cli", "performance", packet=[first + b"x"])
    check("cli", "performance", packet=[first[:-8]+struct.pack(">Q", 2**50)])

    browser_result = dict(app="Chrome", elapsed_ms=1002, visible_start=True, visible_end=False,
                          update_batches=5, rectangles=0, updated_pixels=0, redraw_notifications=0,
                          frame_buffer_bytes_start=4096, frame_buffer_bytes_end=4096,
                          previous_frame_bytes_start=0, previous_frame_bytes_end=0,
                          scratch_bytes_start=2048, scratch_bytes_end=0)
    for mode in ["cli", "direct", "deferred"]:
        check(mode, "render", packet=[begin, first, sample(1, 1502, 8, 0), finish],
              summary=dict(webview=web_result, browser_state="sampled", browser=browser_result))
    for a, b, state in [(first, sample(2, 1502), "changed"), (first, bytes([4]), "changed"),
                        (bytes([4]), bytes([4]), "unavailable")]:
        check("cli", "render", packet=[begin, a, b, finish],
              summary=dict(webview=web_result, browser_state=state, browser=None))
    check("cli", "render", packet=[begin, first, sample(1, 1502, 1), finish])
    check("cli", "render", packet=[begin, first, sample(1, 1502), web_sample(11, 1207, 8)])
    def canvas(packet, hidden, reclaimed):
        return bytes([0, 3]) + packet[2:] + struct.pack(">QQ", hidden, reclaimed)

    # 取樣中還原 WebView，並將瀏覽器隱藏。起訖容量不是累計計數。
    web_v3 = dict(web_result, hidden_canvas_bytes_start=16384, hidden_canvas_bytes_end=0,
                  reclaimed_canvas_bytes_start=12288, reclaimed_canvas_bytes_end=0,
                  retained_canvas_bytes_start=4096, retained_canvas_bytes_end=0,
                  reclaimed_canvas_bps_start=7500, reclaimed_canvas_bps_end=None)
    browser_v3 = dict(browser_result, hidden_canvas_bytes_start=0, hidden_canvas_bytes_end=16384,
                      reclaimed_canvas_bytes_start=0, reclaimed_canvas_bytes_end=12288,
                      retained_canvas_bytes_start=0, retained_canvas_bytes_end=4096,
                      reclaimed_canvas_bps_start=None, reclaimed_canvas_bps_end=7500)
    web_start, web_end = canvas(begin, 16384, 12288), canvas(finish, 0, 0)
    hidden = sample(1, 1502, 8, 0)
    browser_start, browser_end = canvas(first, 0, 0), canvas(hidden, 16384, 12288)
    for mode in ["cli", "direct", "deferred"]:
        check(mode, "render", packet=[web_start, browser_start, browser_end, web_end], v3=True,
              summary=dict(webview=web_v3, browser_state="sampled", browser=browser_v3))
    check("cli", "webview", packet=[web_start, web_end], v3=True, summary=web_v3)
    # 整張單色畫布可以完全歸還，畫面仍可取樣。
    blank = canvas(hidden[:-24] + bytes(24), 16384, 16384)
    check("cli", "performance", packet=[browser_start, blank], v3=True,
          summary=dict(browser_v3, frame_buffer_bytes_end=0, reclaimed_canvas_bytes_end=16384,
                       retained_canvas_bytes_end=0, reclaimed_canvas_bps_end=10000))
    check("cli", "webview", packet=[canvas(begin, 12288, 8192), web_end], v3=True,
          summary=dict(web_v3, hidden_canvas_bytes_start=12288, reclaimed_canvas_bytes_start=8192,
                       reclaimed_canvas_bps_start=6667))
    for bad in (web_start[:-1], web_start + b"x", canvas(begin, 4096, 8192),
                canvas(begin, 65536, 4096), canvas(begin, 4096, 4000)):
        check("cli", "webview", packet=[bad], v3=True)
    for bad in (browser_end[:-1], canvas(first, 4096, 0), canvas(hidden, 4096, 4096),
                canvas(hidden, 2**60, 2**60 - 4096)):
        check("cli", "performance", packet=[bad], v3=True)
    print("背景畫布回收、還原、全頁歸還、舊協定及異常容量通過", flush=True)
    print("同步取樣、瀏覽器切換、缺少畫面及計數倒退通過", flush=True)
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
