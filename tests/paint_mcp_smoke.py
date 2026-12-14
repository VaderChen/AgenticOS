"""小畫家、檔案 CLI 與 MCP 以相同座標轉換影像，並驗證新檔保護。"""
import base64
import json
import os
from pathlib import Path
from struct import pack, unpack_from
import subprocess
import sys
import tempfile
import zlib

binary = sys.argv[1]


def chunk(name, data):
    return pack(">I", len(data)) + name + data + pack(">I", zlib.crc32(name + data))


def png(w, h, rotated=False):
    header = pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    orientation = b"II" + pack("<HIHHHIHI", 42, 8, 1, 274, 3, 1, 6, 0) + bytes(2)
    pixels = b"".join(b"\0" + b"".join(bytes([30*(x+y*w+1)%256, 0, 0, 255])
                                       for x in range(w)) for y in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            (chunk(b"eXIf", orientation) if rotated else b"") +
            chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


def run(*args, data=b"", ok=True):
    p = subprocess.run([binary, *args], input=data, capture_output=True, timeout=45)
    assert (p.returncode == 0) == ok, (args[:2], p.stderr[:300], p.stdout[:150])
    return p.stdout


def canvas(path):
    payload = run("--paint-file", "open", path).splitlines()[1]
    bitmap = run("--paint-file", "to-bitmap", str(len(payload)), data=payload)
    w, h = unpack_from("<ii", bitmap, 4)
    stride = (3*w+3)//4*4
    return (w, h, [bitmap[40+(h-1-y)*stride+3*x+2] for y in range(h) for x in range(w)])


def export(dest, options, ok=True):
    args = dict(path=str(source), output=str(dest), request=json.dumps(options))
    messages = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name="host_image_export", arguments=args)),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
    reply = json.loads(run("--mcp", "--allow", "host_image_export", data=data.encode()).splitlines()[-1])
    assert reply["result"]["isError"] != ok, reply
    if ok:
        return reply["result"]["structuredContent"]


with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    if os.geteuid() == 0:
        os.chown(folder, 1000, 1000)
    source = folder / "圖 片.png"
    source.write_bytes(png(3, 2))
    source.chmod(0o644)
    tools = json.loads(run("--find-tools", "app:studio.paint", "--json"))["matches"]
    assert [v["tool"]["name"] for v in tools][:2] == ["host_image_info", "host_image_export"]
    dest = folder / "轉向.png"
    report = export(dest, dict(rotate=90, flip="horizontal"))
    assert report == dict(format="png", width=2, height=3), report
    assert dest.stat().st_uid == (os.geteuid() or 1000)
    if os.geteuid():
        assert canvas(dest) == (2, 3, [30, 120, 60, 150, 90, 180])
    before = dest.read_bytes()
    export(dest, {}, False)
    assert dest.read_bytes() == before
    for bad in [dict(crop=[4294967295, 0, 2, 2]), dict(crop=[0, 0, 0, 2]),
                dict(rotate=45), dict(fit=[0, 3]), dict(flip="left"), dict(extra=True)]:
        export(folder/"bad.png", bad, False)
        assert not (folder/"bad.png").exists()
    out = folder/"剪裁.webp"
    request = json.dumps(dict(crop=[1, 0, 2, 1], rotate=270))
    args = json.dumps(dict(path=str(source), output=str(out), request=request))
    assert json.loads(run("--local-tool", "host_image_export", args)) == dict(format="webp", width=1, height=2)
    if os.geteuid():
        assert canvas(out) == (1, 2, [90, 60])
        legacy = json.loads(run("--files", "image-export", source, folder/"舊.jpg", "2x2"))
        assert legacy == dict(format="jpeg", width=2, height=1)
        portrait = folder/"直向.png"
        portrait.write_bytes(png(3, 2, True))
        assert canvas(portrait) == (2, 3, [120, 30, 150, 60, 180, 90])
        transformed = folder/"直向裁切.png"
        run("--files", "image-transform", portrait, transformed, '{"crop":[0,1,2,1]}')
        assert canvas(transformed) == (2, 1, [150, 60])
        payload = base64.b64encode(png(2, 960))
        assert run("--paint-file", "save", folder/"直向儲存.png", str(len(payload)), data=payload).startswith(b"S")
    assert export(folder/"縮圖.jpg", dict(fit=[1, 1])) == dict(format="jpeg", width=1, height=1)
    assert source.read_bytes() == png(3, 2)
    print("小畫家、圖片匯出和權限通過", os.geteuid())
