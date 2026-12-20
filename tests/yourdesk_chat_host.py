"""以一次性配對金鑰啟動隔離的 YourDesk 對話面板，只比對合成圖片。"""
from contextlib import ExitStack
import hashlib
import json
import shlex
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

peer, chat, fonts, key = sys.argv[1:5]
worker = os.environ.get("AOS_TEST_IMAGE_WORKER")
secret = Path(key).read_bytes()
Path(key).unlink()
if len(secret) != 24 or os.geteuid() == 0:
    raise SystemExit("需要一次性配對金鑰及非管理員測試帳號")
live = os.environ.get("AOS_TEST_LIVE_PREVIEW") == "1"
if live and not os.environ.get("AOS_TEST_SESSION"):
    raise SystemExit("持續畫面驗證需要對話測試程序")
with tempfile.TemporaryDirectory() as home, ExitStack() as stack:
    drafts = Path(home, "conversation-drafts")
    env = dict(HOME=home, AGENTICOS_CONVERSATION_DRAFT_DIR=str(drafts))
    host, panel = socket.socketpair()
    preview = Path(home, "ready.frames")
    if live:
        env["AGENTICOS_WEBVIEW_RENDER_NODE"] = os.environ["AGENTICOS_WEBVIEW_RENDER_NODE"]
        env["AOS_TEST_PREVIEW"] = str(preview)
    def launch(args, **kwargs):
        child = stack.enter_context(subprocess.Popen(args, env=env, **kwargs))
        stack.callback(child.kill)
        return child
    with host, panel:
        panel.sendall(secret + b"\x00")
        # 測試命名空間的 ID 必須與傳入的臨時房間一致，避免占用正式桌面的 ID。
        uid = os.environ.get("AOS_TEST_YOURDESK_ID")
        if uid and subprocess.check_output([peer, "--device-id"], env=env, text=True).strip() != uid:
            raise SystemExit("測試裝置 ID 不符")
        proc = launch([peer, "--host-uid" if uid else "--host"], stdin=host, stdout=host)
        host.close()
        chat_proc = launch([chat, fonts], stdin=panel, stdout=subprocess.PIPE, text=True)
        # 面板有內建逾時。收到完整指令便開始推論，不必先斷開遠端。
        event = chat_proc.stdout.readline().rstrip()
        command = chat_proc.stdout.readline().rstrip()
        assert event and command
        print(event, flush=True)
        if not live:
            assert chat_proc.wait(timeout=18) == 0
            proc.kill()
            proc.wait()
    files = list(drafts.glob("images-*/*.png"))
    assert len(files) == 1 and files[0].stat().st_mode & 0o777 == 0o600
    source = files[0]
    if os.environ.get("AOS_TEST_FILE_PASTE") == "1":
        assert source.name[16:] == "-遠端 原圖.png", "檔案貼上未保留完整檔名"
        print("按需讀取的原圖保留中文與空格")
    action, path, flag, size, prompt = shlex.split(command)
    assert action in ("圖生圖：", "/edit-image:") and path == str(source)
    assert (flag, size, prompt) == ("--size", "512x512", "水彩")
    data = source.read_bytes()
    assert data.startswith(b"\x89PNG\r\n\x1a\n")
    print("Linux PNG", len(data), hashlib.sha256(data).hexdigest())
    session = os.environ.get("AOS_TEST_SESSION")
    if session:
        assert worker
        # 測試程序共用一般帳號。等 Session 開好原圖才撤銷路徑讀權，
        # 確認真正的生圖程序只能沿用本次對話交付的檔案。
        guard = Path(home, "check-input")
        guard.write_text(f"""#!{Path("/proc/self/exe").resolve(strict=True)} -I
import os, sys
source = {str(source)!r}
worker = {str(Path(worker).resolve(strict=True))!r}
fd = int(os.environ["AGENTICOS_IMAGE_INPUT_FD"])
assert fd >= 3 and os.path.samestat(os.fstat(fd), os.stat(source, follow_symlinks=False))
os.fchmod(fd, 0)
try:
    open(source, "rb").close()
except PermissionError:
    pass
else:
    raise RuntimeError("測試原圖仍可由路徑讀取")
assert os.pread(fd, 8, 0) == bytes.fromhex("89504e470d0a1a0a")
os.execv(worker, [worker, *sys.argv[1:]])
""")
        guard.chmod(0o700)
        subprocess.run([session, "--ignored", "--exact", "session::tests::yourdesk_image_history",
                        "--nocapture"], check=True, timeout=120,
                       env=dict(HOME=home, AOS_TEST_IMAGE_HOME=home, AOS_TEST_IMAGE_PROMPT=command,
                                AOS_TEST_IMAGE_BINARY=str(guard)))
        assert source.stat().st_mode & 0o777 == 0
        print("原圖路徑拒絕讀取時，生圖程序仍能使用本次對話交付的原圖")
        history = json.loads(subprocess.check_output(
            [worker, "--conversation-history", "--current", "--json", "--data-dir", home],
            env=dict(HOME=home), timeout=5))
        assert history["thread_id"] == "macrtc"
        question, reply = history["messages"]
        assert question["role"] == "user" and question["content"] == command
        assert reply["role"] == "assistant" and "512 × 512" in reply["content"]
        assert 0 < question["timestamp_ms"] <= reply["timestamp_ms"]
        print("對話歷史 CLI 已確認問題、回覆及時間")
        if live:
            assert chat_proc.poll() is None and proc.poll() is None
            # 僅在 Session 與歷史紀錄核對成功後，交付真正的桌面通訊內容。
            Path(home, "reopen.frames").replace(preview)
            assert chat_proc.wait(timeout=8) == 0
            print(chat_proc.stdout.read(), end="")
    elif worker:
        # 刪除一次性測試圖的目錄項，防止降回直接以路徑開啟而誤判通過。
        with source.open("rb") as original:
            source.unlink()
            job = dict(source=path, prompt=prompt, size=size, model="z-image-turbo", seed=43)
            response = subprocess.check_output(
                [worker, "--session-image-worker"],
                env=dict(HOME=home, AGENTICOS_IMAGE_INPUT_FD=str(original.fileno())),
                input=json.dumps(job), pass_fds=(original.fileno(),), text=True, timeout=35)
        image = json.loads(response)
        assert not image.get("error"), image.get("code", image.get("error"))
        output = Path(image["path"]).resolve(strict=True)
        assert output.is_relative_to(home) and output.stat().st_size > 100
        with output.open("rb") as png:
            assert png.read(24) == b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR" + bytes.fromhex("0000020000000200")
        print("原圖改圖成功", image["backend"], size)
