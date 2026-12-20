"""在 Linux 站台直接驗證桌面執行檔內嵌的本機對話，使用獨立 WebView。"""
import base64
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys

assert os.geteuid() != 0
binary = Path(sys.argv[1]).read_bytes()
start = binary.index(b'<!doctype html><html><head><meta charset=utf-8><style>')
html, script, _ = binary[start:].split(b'\0', 2)
assert b'agenticos-editor-open' in script and b'id="latest"' in html
env = {"PATH": "/usr/local/bin:/usr/bin:/bin", "LC_ALL": "C.UTF-8"}
if os.environ.get("AGENTICOS_WEBVIEW_RENDER_NODE"):
    env["AGENTICOS_WEBVIEW_RENDER_NODE"] = os.environ["AGENTICOS_WEBVIEW_RENDER_NODE"]
channel, child = socket.socketpair()
channel.settimeout(10)
process = subprocess.Popen(["/usr/local/libexec/agenticos-webview-launch"],
                           stdin=child, stdout=child, env=env, start_new_session=True)
child.close()


def send(kind, x=0, y=0, body=b''):
    channel.sendall(struct.pack('=4I', kind, x, y, len(body)) + body)


def read(size):
    data = bytearray()
    while len(data) < size:
        part = channel.recv(size - len(data))
        assert part
        data.extend(part)
    return data


def receive():
    kind, x, y, length = struct.unpack('=4I', read(16))
    assert length <= 760 * 480 * 4
    return kind, x, y, read(length)


try:
    kind, features, _, _ = receive()
    assert kind == 22 and features & 96 == 96
    assert features & 128
    send(23, features & 226)
    send(21, body=b'zh-TW')
    send(2, body=script+b"""
;addEventListener("mousemove",()=>requestAnimationFrame(()=>{
 const button=document.querySelector(".assistant .copyMessage");
 if(button){
  send("hover "+getComputedStyle(button).opacity+" "+button.querySelector("time")?.dateTime);
  const el=document.querySelector(".assistant strong:last-of-type"),r=el.getBoundingClientRect();
  send("drag "+[r.left+1,r.top+r.height/2,r.right-1].map(Math.round).join(" "));
 }
}),{once:true});
""")
    send(1, 760, 480, html)
    content = "## 基本設定 👋\n\n|項目|內容|\n|---|---|\n|語系|繁體中文|\n\n"
    content += "1. 說明文字\n" * 50
    updates = [
        (0, 0, [dict(role='user', content='請介紹自己', copy=True),
                dict(role='assistant', content=content, stream=True)]),
        (1, 0, [dict(role='assistant', content='\n**新增內容**', append=True, stream=True)]),
        (1, 0, [dict(role='assistant', content=' ✅', append=True, copy=True, timestamp_ms=1700000000000)]),
        (2, -240, []),
        (2, 0, []),
        (2, 0, [dict(role='assistant', content='第二張圖')]),
    ]
    sent = 0
    bottom = None
    frames = 0
    colors = {b'thumb 7 1': bytes([38, 148, 211]), b'thumb 7 2': bytes([200, 111, 42])}
    requested = set()
    first_visible = False
    hovering = False
    for _ in range(160):
        kind, x, y, body = receive()
        if kind in (16, 17):
            assert (x, y, len(body)) == (760, 480, 760 * 480 * 4)
            frames += 1
            send(20)
            def visible(color):
                return max(body.count(color), body.count(color[::-1])) > 8000

            if requested and not first_visible and visible(colors[b'thumb 7 1']):
                first_visible = True
                send(34)
            elif len(requested) == 2 and all(visible(color) for color in colors.values()):
                print("桌面 WebView 繁中串流、捲動與分批附件通過，兩張縮圖各傳一次", frames, "幀")
                break
            continue
        assert kind == 26, kind
        if body in (b'init', b'sync'):
            first, dy, messages = updates[sent]
            sent += 1
            reply = dict(serial=sent, first=first, dy=dy, lang='zh-TW',
                         font=17, top=0, messages=messages)
            if sent >= 5:
                reply["assets"] = dict(revision=7, open="預覽", edit="編輯圖片", outputs="產出檔案",
                                       items=[dict(row=1, file="範例.md", more=sent-4, image="已完成", generation=1)])
                if sent == 6:
                    reply["assets"]["items"].append(dict(row=2, image="第二張圖", generation=1))
            send(27, x, body=json.dumps(reply).encode())
            continue
        if body.startswith(b'thumb '):
            key = bytes(body)
            assert key not in requested and key in colors, key
            requested.add(key)
            send(27, x, body=base64.b64encode(colors[key] * 128 * 128))
            continue
        if body.startswith(b'hover '):
            assert body == b'hover 1 2023-11-14T22:13:20.000Z', body
            send(27, x, body=b'ok')
            continue
        if body.startswith(b'drag '):
            left, middle, right = map(int, body.split()[1:])
            assert 0 <= left < right < 760 and 0 < middle < 480, body
            send(27, x, body=b'ok')
            send(29,left,middle)
            send(30,right,middle)
            send(31,right,middle)
            continue
        if body.startswith(b'selection '):
            assert body.decode() == "selection 新增內容", body
            print("WebView 滑鼠拖曳選取繁體中文通過")
            send(27, x, body=b'ok')
            send(34)
            continue
        assert body.startswith(b'rects '), body[:40]
        send(27, x, body=b'ok')
        values = list(map(int, body.split()[1:]))
        if not sent or values[0] != sent:
            continue
        if sent >= 5:
            continue
        assert values[3] == 1
        if sent == 3:
            bottom = values[-1]
            assert bottom < 480 and values[4] == -1
            if not hovering:
                hovering = True
                send(35, values[-4]+15, bottom-18)
            continue
        if sent == 4:
            assert values[-1] == 480 and values[4] > 0 and frames
        send(34)
    else:
        raise AssertionError("未收到完整的對話更新")
finally:
    channel.close()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.terminate()
        process.wait(timeout=5)
