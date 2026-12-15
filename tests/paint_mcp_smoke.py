"""小畫家、檔案 CLI 與 MCP 以相同座標轉換影像，並驗證新檔保護。"""
import base64
import json
import hashlib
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


def png(w, h, rotated=False, alpha=255):
    header = pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    orientation = b"II" + pack("<HIHHHIHI", 42, 8, 1, 274, 3, 1, 6, 0) + bytes(2)
    pixels = b"".join(b"\0" + b"".join(bytes([30*(x+y*w+1)%256, 0, 0, alpha])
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
    # 內建清單還會掃描工作目錄的 apps，隔離外部套件。
    (folder / "apps").mkdir()
    bundled = subprocess.check_output([os.path.abspath(binary), "--bundled-apps-json"], cwd=folder, timeout=45)
    app = next(v for v in json.loads(bundled) if v["id"] == "studio.paint")
    view = json.loads(app["package"])["view"]
    assert 'id="aspect"' in view["html"] and 'function drawOverview(' in view["script"]
    assert 'id="tone"' in view["html"] and 'function readTone(' in view["script"]
    digest = hashlib.sha256(json.dumps(view, separators=(",", ":"), ensure_ascii=False).encode()).hexdigest()
    if (Path(__file__).resolve().parent.parent/"apps/bundled-view-updates.tsv").exists():
        rows = (Path(__file__).resolve().parent.parent/"apps/bundled-view-updates.tsv").read_text().splitlines()
        assert {r.split()[-1] for r in rows if r.startswith("studio.paint\t")} == {digest}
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
    for effect, strength, rgb in [("grayscale", 100, (9, 9, 9)), ("sepia", 100, (12, 10, 8)),
                                   ("invert", 50, (128, 128, 128)), ("invert", 0, (30, 0, 0))]:
        target = folder / f"{effect}-{strength}.png"
        request = dict(crop=[0, 0, 1, 1], filter=effect)
        if strength != 100:
            request["strength"] = strength
        assert export(target, request) == dict(format="png", width=1, height=1)
        # 單像素 PNG 第一列的濾波參照值均為 0。
        data = target.read_bytes()
        assert data[25] == 6
        offset, compressed = 8, bytearray()
        while offset < len(data):
            length = unpack_from(">I", data, offset)[0]
            if data[offset+4:offset+8] == b"IDAT":
                compressed.extend(data[offset+8:offset+8+length])
            offset += length + 12
        assert zlib.decompress(compressed)[1:] == bytes([*rgb, 255])
    for index, (opts, rgb) in enumerate([
            (dict(brightness=100), [255,255,255]), (dict(brightness=-100), [0,0,0]),
            (dict(contrast=-100), [128,128,128]), (dict(saturation=-100), [9,9,9]),
            (dict(contrast=-50,brightness=10,saturation=100), [116,86,86]),
            (dict(contrast=-50,brightness=10,saturation=100,filter="invert"), [139,169,169])]):
        target = folder / f"tone-{index}.png"
        export(target, dict(crop=[0,0,1,1], **opts))
        data = target.read_bytes()
        assert zlib.decompress(data[data.index(b"IDAT")+4:])[1:] == bytes([*rgb,255])
    for index, (ratio, anchor, expected) in enumerate([
            ([1, 1], None, [30, 60, 120, 150]),
            ([2, 2], [100, 50], [60, 90, 150, 180]),
            ([1, 2], [50, 0], [60, 150]),
            ([4294967295, 4294967295], [0, 0], [30, 60, 120, 150])]):
        path = folder / f"ratio{index}.png"
        options = dict(aspect=ratio)
        if anchor is not None:
            options["anchor"] = anchor
        assert export(path, options) == dict(format="png", width=len(expected)//2, height=2)
        if os.geteuid():
            assert canvas(path)[2] == expected
    for bad in [dict(brightness=-101),dict(contrast=101),dict(saturation=1.5),dict(aspect=[0, 1]),dict(aspect=[16, 9]),dict(aspect=[1, 1], anchor=[101, 0]),
                dict(aspect=[1, 1], crop=[0, 0, 1, 1]),dict(anchor=[100, 50]),dict(filter="invalid"), dict(strength=50), dict(filter="invert", strength=101),
                dict(filter="sepia", strength=-1), dict(filter="grayscale", strength=0.5), dict(crop=[4294967295, 0, 2, 2]), dict(crop=[0, 0, 0, 2]),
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
        square = folder / "直向靠下.png"
        run("--files", "image-transform", portrait, square, '{"aspect":[1,1],"anchor":[50,100],"rotate":90}')
        assert canvas(square) == (2, 2, [180, 150, 90, 60])
        translucent = folder / "透明.png"
        translucent.write_bytes(png(1, 1, alpha=93))
        filtered = folder / "保留透明.png"
        run("--files", "image-transform", translucent, filtered, '{"filter":"invert","brightness":10,"contrast":-50,"saturation":100}')
        data = filtered.read_bytes()
        chunk_start = data.index(b"IDAT")
        assert zlib.decompress(data[chunk_start+4:])[1:] == bytes([139, 169, 169, 93])
        payload = base64.b64encode(png(2, 960))
        assert run("--paint-file", "save", folder/"直向儲存.png", str(len(payload)), data=payload).startswith(b"S")
    assert export(folder/"縮圖.jpg", dict(fit=[1, 1])) == dict(format="jpeg", width=1, height=1)
    assert source.read_bytes() == png(3, 2)
    print("小畫家、圖片匯出和權限通過", os.geteuid())
