#!/usr/bin/env python3
"""使用公開 APK 驗證直接編譯、畫面、輸入、ABI 選擇與錯誤處理。"""
import argparse
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import socket
import select
import time
import struct
import subprocess
import tempfile
from zipfile import ZipFile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("cli", type=Path)
parser.add_argument("samples", type=Path)
parser.add_argument("--download", action="store_true", help="取得缺少的公開測試檔並核對雜湊")
modes = parser.add_mutually_exclusive_group()
modes.add_argument("--arm64-variants", action="store_true", help="單獨測試 ARM64 分割套件，不改變固定樣本的比較基準")
modes.add_argument("--matrix", action="store_true", help="加測完整清單，輸出各檔案的實測狀態")
parser.add_argument("--decode-qr", action="store_true", help="使用 Pillow 與 zxing-cpp 解碼桌面畫格")
args = parser.parse_args()
cli = args.cli.resolve()
args.samples.mkdir(exist_ok=True, parents=True)
tmp = tempfile.TemporaryDirectory()
env = dict(os.environ, HOME=tmp.name)
for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"):
    env.pop(key, None)


def request(*argv, ok=True):
    result = subprocess.run([cli, "--android", *argv, "--json"], env=env,
                            capture_output=True, timeout=60)
    assert result.returncode >= 0, (argv, result.returncode, result.stderr)
    reply = json.loads(result.stdout)
    assert (result.returncode == 0) == ("error" not in reply), reply
    if ok is not None:
        assert (result.returncode == 0) == ok, reply
    return reply


def sample(row):
    name, digest, url = row
    path = args.samples / name
    if not path.exists() and args.download:
        with tempfile.NamedTemporaryFile(dir=args.samples) as temp:
            subprocess.run(["curl", "--proto", "=https", "--proto-redir", "=https",
                            "--fail", "--silent", "--show-error", "--location",
                            "--max-time", "240", "--max-filesize", "400000000",
                            "-o", temp.name, url], check=True)
            assert checksum(Path(temp.name)) == digest, name
            os.link(temp.name, path)
    assert path.is_file() and checksum(path) == digest, path
    return path


def checksum(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def run(path, *events):
    reply = request("--direct", path, *map(str, events))
    assert reply["executed"] and reply["engine"] == "direct"
    assert reply["calls"] >= reply["compiled_methods"] >= 2
    return reply["frames"]


def desktop(path, scenario, *options):
    # 和 linux/sharing/remote-viewer.c 相同的雙向 socket，確認 BGR 像素和完整畫格標記。
    def receive(n):
        data = bytearray()
        while len(data) < n:
            part = client.recv(n - len(data))
            assert part, "桌面通道提前結束"
            data.extend(part)
        return data

    def packet():
        return struct.unpack("<5I", receive(20))

    def frame():
        assert packet() == (2, 0, 0, 960, 540)
        pixels = receive(960 * 540 * 4)
        assert packet()[0] == 4
        client.settimeout(10)
        return pixels

    client, worker = socket.socketpair()
    client.settimeout(35)
    started = time.monotonic()
    proc = subprocess.Popen([cli, "--android-worker", path, *options], stdin=worker, env=env)
    worker.close()
    try:
        assert packet() == (1, 0, 0, 960, 540)
        # 首次畫格與建立工作階段共用 30 秒，後續輸入維持原本的逾時。
        client.settimeout(max(1, 35 - (time.monotonic() - started)))
        def motion(x, y, pressed):
            client.sendall(struct.pack("<5I", 1, x, y, pressed, 0))

        scenario(frame, motion, client)
        client.close()
        assert proc.wait(timeout=5) == 0
    finally:
        client.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def check_audio_channel(frame, motion, client):
    frame()
    motion(480, 270, 1)
    motion(480, 270, 0)
    buf = client.makefile("rb")
    try:
        blocks = 0
        nonzero = False
        for _ in range(160):
            msg = struct.unpack("<5I", buf.read(20))
            if msg[0] == 2:
                assert msg == (2, 0, 0, 960, 540)
                assert len(buf.read(960*540*4)) == 960*540*4
                assert struct.unpack("<5I", buf.read(20))[0] == 4
            else:
                assert msg == (8, 48000, 2, 480, 2)
                data = buf.read(480*4)
                assert len(data) == 480*4
                nonzero |= any(data)
                blocks += 1
                if nonzero and blocks >= 8:
                    print("桌面通道取得非靜音 PCM，區塊數", blocks)
                    return
        raise AssertionError("未取得非靜音雙聲道音訊")
    finally:
        buf.close()


def permission_screen(frame, motion, client):
    # Compose 在同一張畫布繪製標題、重試按鈕與說明。確認三列都有可見文字。
    for attempt in range(3):
        if attempt:
            motion(480, 268, 1)
            motion(480, 268, 0)
        data = frame()
        for y, minimum in [(205, 400), (254, 80), (307, 600)]:
            band = data[960 * 4 * y:960 * 4 * (y + 30):4]
            assert sum(v > 90 for v in band) > minimum, (attempt, y)


def chance_setup(frame, motion, client):
    first = frame()
    # Compose 同時畫出 Dice 底線和兩列骰子。檢查色塊內部，避開字型邊緣。
    selected, background, die = bytes([146, 93, 71]), bytes([254, 243, 242]), bytes([164, 80, 102])
    assert pixel(first, 240, 94) == selected and pixel(first, 720, 94) == background
    for position in [(61, 204), (203, 207), (400, 200), (89, 395)]:
        assert pixel(first, *position) == die, position


def colors(frame, motion, client):
    assert len(set(frame()[::4])) > 1
    for bgr in (b"\x00\x00\xff", b"\x00\xff\x00"):
        for x, button in [(820, 1), (510, 1), (100, 0)]:
            motion(x, 200, button)
        data = frame()
        assert data[:3] == bgr and data[-4:-1] == bgr


def pixel(image, x, y):
    i = (y * 960 + x) * 4
    return image[i:i+3]


def drag(frame, motion, client):
    gray, white = b"\x88" * 3, b"\xff" * 3
    first = frame()
    assert pixel(first, 480, 270) == gray and pixel(first, 600, 330) == white
    motion(480, 270, 1)
    motion(600, 330, 1)
    moved = frame()
    assert pixel(moved, 480, 270) == white and pixel(moved, 600, 330) == gray
    motion(600, 330, 0)
    assert pixel(frame(), 600, 330) == gray


def adjust_light(frame, motion, client):
    # 讀實際桌面畫格，允許排程器在兩次 MOVE 之間送出未改色的畫格。
    def wait_for(check):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            image = frame()
            b, g, r = pixel(image, 480, 270)
            if check(r, g, b):
                assert pixel(image, 240, 135) == pixel(image, 480, 270)
                return r, g, b
        raise AssertionError((r, g, b))

    initial, _, _ = wait_for(lambda r, g, b: 0 < r < 100 and g == b == 0)
    for y in (420, 270, 100):
        motion(480, y, 1)
    motion(480, 100, 0)
    bright, _, _ = wait_for(lambda r, g, b: r > initial + 100 and g == b == 0)
    for x in (810, 480, 150):
        motion(x, 270, 1)
    motion(150, 270, 0)
    wait_for(lambda r, g, b: r == bright and g > 120 and b == 0)
    deadline = time.monotonic() + 5
    while select.select([client], [], [], 0.3)[0]:
        assert time.monotonic() < deadline, "放開後持續產生桌面畫格"
        frame()


def wait_pixels(frame, expected):
    # 事件與畫格不同步，略過與預期不符的中間畫格，仍對等待次數設限。
    deadline = time.monotonic() + 10
    for _ in range(30):
        image = frame()
        actual = {point: bytes(pixel(image, *point)) for point in expected}
        if actual == expected:
            return
        if time.monotonic() > deadline:
            break
    raise AssertionError((expected, actual))


def dial(frame, motion, client):
    outside, dark, lit = (bytes([v]) * 3 for v in (35, 17, 154))
    start, top, right = (383, 205), (480, 151), (586, 214)
    wait_pixels(frame, {start: dark, top: outside, right: outside})
    for src, dst, expected in (
        (start, top, {start: lit, top: dark, right: outside}),
        (top, right, {start: lit, top: lit, right: dark}),
    ):
        motion(*src, 1)
        motion(*dst, 1)
        motion(*dst, 0)
        wait_pixels(frame, expected)


def modes(frame, motion, client):
    light, dark = bytes([247, 246, 245]), bytes([13, 11, 10])
    left, right = (140, 190), (640, 190)
    wait_pixels(frame, {left: light, right: dark})
    for x, first, second in ((708, dark, light), (235, light, dark)):
        motion(x, 200, 1)
        motion(x, 200, 0)
        wait_pixels(frame, {left: first, right: second})


def chess_settings(frame, motion, client, controls):
    _, _, menu_button, pause_button = controls

    def tap_at(x, y):
        motion(x, y, 1)
        motion(x, y, 0)
        return frame()

    def tap(y):
        return tap_at(480, y)

    def key(symbol):
        client.sendall(struct.pack("<5I", 2, symbol, 1, 0, 0))
        return frame()

    initial = frame()
    menu = tap_at(*menu_button)
    assert pixel(menu, 32, 20) == bytes([103, 70, 48])
    assert tap(122) != menu
    tap(54)
    tap(160)
    tap(90)
    key(ord("2"))
    saved = tap(337)
    assert saved != menu
    clocks = key(0xff1b)
    for _, center_y in controls[:2]:
        top = center_y - 15
        section = slice(top * 960 * 4, (top + 30) * 960 * 4)
        assert clocks[section] != initial[section]
        assert min(clocks[section][::4]) < 80 and max(clocks[section][::4]) > 235
    assert tap_at(*pause_button) != clocks
    assert tap(450) == clocks


def chess_timer(frame, motion, client, controls):
    # 忽略換手當下的顏色變化，檢查後續自動重繪時只有計時中的數字改變。
    def timers(image):
        return tuple(image[(y-15)*960*4:(y+15)*960*4] for _, y in controls[:2])

    initial = timers(frame())
    assert initial[0] == initial[1]
    for (x, y), running in zip(controls[:2], (1, 0)):
        motion(x, y, 1)
        motion(x, y, 0)
        start = time.monotonic()
        previous = None
        while time.monotonic() - start < 3:
            current = timers(frame())
            if time.monotonic() - start < 0.25:
                continue
            if previous is not None:
                assert current[1-running] == previous[1-running], "未計時的一側仍在改變"
                if current[running] != previous[running]:
                    break
            previous = current
        else:
            raise AssertionError("棋鐘沒有自動倒數")


def edit_board(frame, motion, client):
    first = frame()
    motion(480, 270, 1)
    motion(520, 270, 1)
    assert not select.select([client], [], [], 0.60)[0], "拖曳沒有取消長按"
    motion(520, 270, 0)
    assert frame() == first
    start = time.monotonic()
    motion(480, 270, 1)
    dialog = frame()
    assert time.monotonic() - start >= 0.47, "長按過早觸發"
    assert pixel(dialog, 300, 270) == b"\xbb\x58\x22"
    motion(480, 270, 0)
    motion(480, 135, 1)
    motion(480, 135, 0)
    assert frame() != dialog
    for key in [0xff08] * len("Long-press to edit") + list(map(ord, "AgenticOS")):
        client.sendall(struct.pack("<5I", 2, key, 1, 0, 0))
        frame()
    motion(480, 270, 1)
    motion(480, 270, 0)
    edited = frame()
    assert edited != first and pixel(edited, 0, 0) == bytes(3)
    assert edited[::4].count(255) > 2000, "文字沒有畫出"


def qr_pixels(frame, motion, client):
    # 只讀取桌面實際傳出的 BGRX 畫格。另以獨立解碼器驗證內容。
    def check(image, expected):
        left = b"".join(image[y*3840:y*3840+1920] for y in range(540))
        assert left[::4].count(0) > 10000 and left[::4].count(255) > 10000
        if args.decode_qr:
            from PIL import Image
            import zxingcpp
            result = zxingcpp.read_barcode(Image.frombytes("RGB", (960, 540), image, "raw", "BGRX"))
            assert result and result.bytes == expected.encode("utf-8"), result
        return left

    initial = check(frame(), "https://github.com/mrwm/QRshare")
    motion(700, 130, 1)
    motion(700, 130, 0)
    frame()
    for ch in "A中":
        sym = ord(ch) if ord(ch) < 128 else 0x01000000 | ord(ch)
        client.sendall(struct.pack("<5I", 2, sym, 1, 0, 0))
        changed = frame()
    assert check(changed, "A中") != initial


def action(frame, resource):
    (x, y, w, h), = [v["bounds"] for v in frame["views"]
                     if v["id"] == resource and v["clickable"] and v["enabled"]]
    assert w > 0 and h > 0 and x >= 0 and y >= 0 and x + w <= 960 and y + h <= 540
    return x + w // 2, y + h // 2


def note_edits(path):
    # 檢查儲存後的清單及從游標重新開啟的文字，單看提示會漏掉寫入零筆的錯誤。
    # 新增按鈕依 FrameLayout 的 END | BOTTOM 疊在清單右下方。
    new_x, new_y = 908, 488
    # ScrollView 的內容使用量測後高度。先從空白編輯頁讀取兩個輸入框的實際範圍。
    editor = run(path, "--tap", new_x, new_y)[-1]
    fields = [v["bounds"] for v in editor["views"] if v["type"].endswith("/EditText;")]
    assert len(fields) == 2 and all(w > 0 and h > 0 for x, y, w, h in fields)
    title, body = [(x + w // 2, y + h // 2) for x, y, w, h in fields]
    assert 0 <= title[1] < body[1] < 540
    # 工具列中央以權重分配剩餘寬度，新增與編輯時可見的操作也不同。
    # 依樣本資源 btn_editor_save / btn_editor_delete 實際邊界點擊。
    save, delete = 0x7F030005, 0x7F030003
    create = ("--tap", new_x, new_y, "--tap", *title, "--text", "測試標題",
              "--tap", *body, "--text", "中文筆記 123", "--tap", *action(editor, save),
              "--tap", 480, 405)
    opened = run(path, *create)[-1]
    frames = run(path, *create, "--tap", *body, "--text", " 修改",
                 "--tap", *action(opened, save), "--tap", 480, 405,
                 "--tap", *action(opened, delete), "--tap", 480, 337)

    def labels(i):
        return [v["text"] for v in frames[i]["views"] if v["text"]]

    assert "No notes yet" in labels(0)
    assert any(v["clickable"] and v["type"].endswith("/ImageButton;") and
               x > 800 and y > 400 and x <= new_x < x+w and y <= new_y < y+h
               for v in frames[0]["views"] for x, y, w, h in [v["bounds"]])
    assert "8 chars · 2 words" in labels(5)
    for i, text in [(6, "中文筆記 123"), (10, "中文筆記 123 修改")]:
        assert "測試標題" in labels(i) and text in labels(i)
        assert any(v["clickable"] and v["long_clickable"] for v in frames[i]["views"])
        assert [v["text"] for v in frames[i+1]["views"] if v["type"].endswith("/EditText;")] == [
            "測試標題", text]
    assert "Delete Note" in labels(12)
    assert "No notes yet" in labels(13) and "測試標題" not in labels(13)
    assert not any(v["type"].endswith("/ListView;") for v in frames[13]["views"])


def repack(path, transform):
    files = io.BytesIO()
    with ZipFile(path) as src, ZipFile(files, "w") as dest:
        for item in src.namelist():
            if not item.startswith("META-INF/"):
                dest.writestr(item, transform(item, src.read(item)))
    return files.getvalue()


def probe(row, arm64=False):
    path = sample(row)
    info = request("--check", path)
    if arm64:
        pkg, code = path.stem.rsplit("_", 1)
        pkg = pkg.removesuffix("_arm64")
        assert info["manifest"]["package"] == pkg and str(info["manifest"]["version_code"]) == code
        assert info["split_apks"] and "arm64-v8a" in info["libraries_by_abi"]
        assert info["selected_native_abi"] == "arm64-v8a", info
    result = request("--direct", path, ok=None)
    print(json.dumps(dict(file=path.name, package=info["manifest"]["package"],
                          version=info["manifest"].get("version_code"),
                          selected=info["selected_native_abi"], abis=info["libraries_by_abi"],
                          splits=info["split_apks"], dex=info["dex_files"],
                          dialog_title=(result.get("frames") or [{}])[0].get("dialog_title"),
                          loaded_libraries=result.get("loaded_libraries"),
                          registered_natives=result.get("registered_natives"),
                          link_error=result.get("link_error"), calls=result.get("calls"),
                          error=result.get("error")), ensure_ascii=False), flush=True)


if args.arm64_variants:
    if request("--status")["host_abi"] != "arm64-v8a":
        parser.error("補充樣本僅供 ARM64 主機實測")
    for line in Path(__file__).with_name("android_arm64_samples.tsv").read_text().splitlines():
        probe(line.split("\t"), arm64=True)
    raise SystemExit(0)

catalog = [line.split("\t") for line in Path(__file__).with_name("android_samples.tsv").read_text().splitlines()]
files = {name: sample((name, digest, url)) for name, digest, url in catalog[:6]}
pixels, red, gen, calc, hello, test = files.values()
status = request("--status")
assert status["runtime"] == "direct" and status["preference"] == "auto"
assert status["native_priority"][0] == status["host_abi"]
details = request("--check", pixels)
assert details["executed"] is False and not details["signature_verified"]
assert details["manifest"]["launcher_activity"] == "tk.al54.dev.badpixels.MainActivity"
assert details["selected_native_abi"] is None
frames = run(pixels, "--swipe", 810, 300, 120, 300, "--swipe", 810, 300, 120, 300)
assert [f["center"] for f in frames[1:]] == [[255, 0, 0], [0, 255, 0]]
assert run(red)[0]["center"] == [255, 0, 0]
# RelativeLayout 依 layout_below 排列操作，檢查順序再點擊資源對應的按鈕。
initial = run(gen)[0]
generate = action(initial, 0x7F06000F)
about = action(initial, 0x7F060010)
assert generate[1] < about[1]
click = run(gen, "--tap", *generate)
assert re.search(r"\d{3}\.\d{3}\.\d{3}-\d{2}", click[1]["notice"])
assert click[0]["rgba_crc32"] != click[1]["rgba_crc32"]
entries = run(calc, "--tap", 100, 388, "--text", "2+3*4\n", "--text", "sqrt(81)+0.25\n")
assert "14.0" in str(entries[2]) and "9.25" in str(entries[3])
assert run(hello, "--tap", 480, 450)[1]["notice"] == "Replace with your own action"
assert run(test)[0]["notice"] == "this is a test ! 42"
desktop(pixels, colors)
operator = sample(next(row for row in catalog if row[0].startswith("com.byarchitect.operator_")))
retry = run(operator, "--tap", 14, 14, "--tap", 480, 268, "--tap", 480, 268)
assert len(retry) == 4 and all(f["activity"] == "Lcom/byarchitect/operator/MainActivity;" for f in retry)
assert any(v["touch"] for v in retry[0]["views"])
assert retry[1]["canvas_draws"] > 0 and all(f["canvas_draws"] > retry[1]["canvas_draws"] for f in retry[2:])
assert all(f["work_units"] > retry[1]["work_units"] for f in retry[2:])
desktop(operator, permission_screen)
chance = sample(next(row for row in catalog if row[0].startswith("com.github.jameshnsears.chance_")))
desktop(chance, chance_setup)
bouncy = sample(next(row for row in catalog if row[0].startswith("io.github.ebraminio.bouncy_")))
moving = run(bouncy, "--swipe", 480, 270, 600, 330)
assert [f["center"] for f in moving] == [[136] * 3, [255] * 3]
assert all(f["canvas_draws"] == 1 for f in moving)
desktop(bouncy, drag)
gloomy = sample(next(row for row in catalog if row[0].startswith("io.github.mority.gloomy_")))
light = run(gloomy, "--swipe", 480, 420, 480, 100, "--swipe", 800, 270, 150, 270,
            "--swipe", 150, 270, 800, 270, "--swipe", 480, 100, 480, 420)
assert light[0]["center"] == light[4]["center"] == [49, 0, 0]
assert light[1]["center"] == light[3]["center"] == [189, 0, 0]
assert light[2]["center"] == [189, 158, 0]
desktop(gloomy, adjust_light)
sheep = sample(next(row for row in catalog if row[0].startswith("com.mendhak.sheepyhorn_")))
# 混音器每次只取 10 ms，較快的主機可能仍在音檔開頭的靜音段。
# 每次點擊後檢查播放立即啟動，並在短時間內確認實際產生非靜音 PCM。
probe_frames = 8
play = ["--tap", 480, 270] + ["--next-frame"] * (probe_frames - 1)
desktop(sheep, check_audio_channel, "--stream-pcm")
horn = run(sheep, *(play * 2))
assert len(horn) == 1 + 2 * probe_frames
assert horn[0]["canvas_draws"] > 0 and horn[0]["center"] == [254, 222, 88]
silent = horn[0]["audio"]
assert silent["sources"] == 1 and silent["playing"] == silent["peak"] == 0
for first in (1, 1 + probe_frames):
    samples = [frame["audio"] for frame in horn[first:first + probe_frames]]
    assert all(a["playing"] == 1 and a["output_hz"] == 48000 for a in samples), samples
    assert any(a["peak"] > 0 and a["pcm_crc32"] != silent["pcm_crc32"] for a in samples), samples
decibel = sample(next(row for row in catalog if row[0].startswith("com.rr.numio.decibel_")))
knob = run(decibel, "--swipe", 383, 205, 480, 151, "--swipe", 480, 151, 586, 214)
assert len({f["rgba_crc32"] for f in knob}) == 3
desktop(decibel, dial)
cpr = sample(next(row for row in catalog if row[0].startswith("dev.alcini.cprbeat_")))
selected = run(cpr, "--tap", 708, 200, "--tap", 235, 200)
assert selected[0]["center"] == [255, 194, 51]
assert selected[0]["rgba_crc32"] == selected[2]["rgba_crc32"] != selected[1]["rgba_crc32"]
desktop(cpr, modes)
chess = sample(next(row for row in catalog if row[0].startswith("com.chessclock.android_")))
# 棋鐘的兩個計時按鈕各自疊有數字，設定和暫停分別貼齊左右兩側。
chess_home = run(chess)[0]
controls = tuple(action(chess_home, resource) for resource in
                 (0x7F080002, 0x7F080005, 0x7F080008, 0x7F080009))
first, second, menu, pause = controls
assert first[1] < menu[1] == pause[1] < second[1]
assert menu[0] < first[0] == second[0] < pause[0]
clock = run(chess, "--tap", *first, "--tap", *second)
assert [v["text"] for v in clock[0]["views"] if v["text"]] == ["10:00", "10:00"]
assert clock[0]["audio"]["sources"] == 1 and not clock[0]["audio"]["playing"]
assert len({f["rgba_crc32"] for f in clock}) == 3
desktop(chess, lambda *args: chess_timer(*args, controls))
desktop(chess, lambda *args: chess_settings(*args, controls))
# 以應用自己讀回並格式化的時間驗證跨 Activity 的設定、依賴和對話框。
settings = run(chess, "--tap", *menu, "--tap", 480, 122, "--tap", 480, 54,
               "--tap", 480, 160, "--tap", 480, 90, "--text", "2", "--tap", 480, 337,
               "--back", "--tap", *menu, "--tap", 480, 520, "--back", "--back",
               "--tap", *pause, "--tap", 480, 270, "--tap", *pause, "--tap", 480, 450)
assert len(settings) == 17


def labels(index):
    return [v["text"] for v in settings[index]["views"] if v["text"]]


def field(index, title):
    return next(v for v in settings[index]["views"] if v["text"].startswith(title))


assert settings[1]["activity"] == "Lcom/chessclock/android/Prefs;"
assert not field(1, "Different Game Time")["checked"]
assert not field(1, "Game Time (Player 2)")["enabled"]
assert field(2, "Different Game Time")["checked"] and field(2, "Game Time (Player 2)")["enabled"]
assert "Seconds" in labels(3) and field(4, "Game Time Units")["text"].endswith("Seconds")
assert labels(5)[1] == "10" and labels(6)[1] == "102"
assert labels(7) == labels(9) == labels(11) and "102" in labels(9)[2]
assert "Simple Chess Clock 2.12.0" in labels(10)
assert labels(13) == labels(15) == ["Reset both clocks?", "Yes", "No"]
for index in (8, 12, 14, 16):
    assert settings[index]["activity"] == settings[0]["activity"]
    assert labels(index) == ["1:42", "0:10"]
sign = sample(next(row for row in catalog if row[0].startswith("com.veszelovszki.signboard_")))
board = run(sign, "--long-press", 480, 270, "--tap", 480, 45, "--tap", 480, 135,
            "--text", " AgenticOS", "--tap", 480, 270, "--long-press", 480, 270)
assert any(v["long_clickable"] for v in board[0]["views"])
assert board[0]["canvas_draws"] == board[-2]["canvas_draws"] == 1
assert board[0]["rgba_crc32"] != board[-2]["rgba_crc32"]
assert any(v["checked"] for v in board[-1]["views"])
for widget in ("EditText", "ListView"):
    assert any(v["type"] == f"Landroid/widget/{widget};" and
               v["text"] == "Long-press to edit AgenticOS" for v in board[-1]["views"])
desktop(sign, edit_board)
riddle = sample(next(row for row in catalog if row[0].startswith("com.trianguloy.numericriddlegenerator_")))
dialogs = run(riddle, "--tap", 480, 331, "--tap", 480, 455, "--tap", 110, 50)
assert any(v["text"] == "Readme" for v in dialogs[0]["views"])
assert any(v["text"] == "Demo riddle" for v in dialogs[1]["views"])
assert dialogs[0]["rgba_crc32"] != dialogs[1]["rgba_crc32"]
assert [next(v["text"] for v in frame["views"] if v["type"].endswith("/NumberPicker;"))
        for frame in dialogs[2:]] == ["0", "1"]
notes = sample(next(row for row in catalog if row[0].startswith("org.jpi59.ethicnotes_")))
note_edits(notes)
qr = sample(next(row for row in catalog if row[0].startswith("com.wchung.qrshare_")))
desktop(qr, qr_pixels)
editor = sample(next(row for row in catalog if row[0].startswith("com.page.bizzle_")))
typed = run(editor, "--tap", 480, 270, "--text", "AgenticOS 繁體輸入")
assert typed[2]["views"][-1]["text"] == "AgenticOS 繁體輸入"
assert typed[1]["rgba_crc32"] != typed[2]["rgba_crc32"]

showcase = sample(next(row for row in catalog if row[0].startswith("com.trianguloy.isUserAMonkey_")))
shown = run(showcase, "--tap", 480, 450, "--tap", 230, 450)
assert any(v["text"] == "OK" and v["clickable"] for v in shown[0]["views"])
assert any("ActivityManager.isUserAMonkey" in v["text"] for v in shown[1]["views"])
assert any(v["text"] == "false" for v in shown[2]["views"])
assert len({f["rgba_crc32"] for f in shown}) == 3

heading = sample(next(row for row in catalog if row[0].startswith("org.debian.eugen.headingcalculator_")))
# 點擊自訂 XML 控制項，輸入 TAS 100、WD 90、WS 20，再核對回呼與實際計算結果。
keys = [(840, 370), (120, 440), (120, 505), (120, 505), (840, 440),
        (600, 300), (120, 505), (840, 505), (360, 440), (120, 505)]
wind = run(heading, *(item for x, y in keys for item in ("--tap", x, y)))
display = [v["text"] for v in wind[-1]["views"] if v["text"] and v["bounds"][1] < 270]
assert dict(zip(display[::2], display[1::2])) == {
    "TC": "0", "TAS": "100", "WD": "90", "WS": "20",
    "TH": str(round(math.degrees(math.asin(20 / 100)))), "GS": str(math.floor(math.sqrt(100**2 - 20**2)))}
assert wind[0]["rgba_crc32"] != wind[-1]["rgba_crc32"]

base = Path(tmp.name)
xapk = base / "bundle.XAPK"
for package, ok in [("tk.al54.dev.badpixels", True), ("other", False)]:
    with ZipFile(xapk, "w") as z:
        z.writestr("manifest.json", json.dumps({"package_name": package, "split_apks": [
            {"file": "arbitrary.apk", "id": "base"}]}))
        z.write(pixels, "arbitrary.apk")
    reply = request("--direct", xapk, ok=ok)
    if ok:
        assert reply["frames"][0]["rgba_crc32"] == frames[0]["rgba_crc32"]
bad = base / "broken.apk"
bad.write_bytes(repack(pixels, lambda name, data: data[:100] if name == "classes.dex" else data))
assert "DEX" in request("--direct", bad, ok=False)["error"]
bad.write_bytes(repack(pixels, lambda name, data: data))
with ZipFile(bad, "a") as z:
    z.writestr(f"lib/{status['host_abi']}/libfake.so", b"?" * 80)
assert request("--check", bad)["native_abi_matches"] is False
assert "原生庫" in request("--direct", bad, ok=False)["error"]
print("通過 20 個 APK 的指定操作，另驗證 Chance 首畫面與關閉。測試涵蓋 Compose 權限提示與重試、筆記新增與修改、回讀及刪除、QR Code 圖像及中英輸入、圓環連續拖曳、模式切換與復原、點擊播放非靜音音效、雙向滑動亮度與色彩、棋鐘自動倒數、換手、跨頁設定與重設對話框、自訂繪圖、拖曳、長按、反色與歷史紀錄、自訂控制項、向量圖、系統資源、對話框、繁中輸入、計算與手勢回呼、桌面像素與關閉、XAPK、損毀 DEX 及偽造 ABI")
if args.matrix:
    for row in catalog:
        probe(row)
