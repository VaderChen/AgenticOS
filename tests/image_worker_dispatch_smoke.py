"""在無共用模型池的 Linux CUDA 站台，核對降權生圖程序的資源調度時機。"""
import fcntl
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile


def start(home, **job):
    reader, writer = os.pipe()
    try:
        proc = subprocess.Popen(
            [sys.argv[1], "--session-image-worker"], pass_fds=(reader,),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            env=dict(HOME=str(home), AGENTICOS_IMAGE_PERMIT_FD=str(reader)))
    except BaseException:
        os.close(writer)
        raise
    finally:
        os.close(reader)
    try:
        proc.stdin.write(json.dumps(job).encode())
        proc.stdin.close()
        assert select.select([proc.stdout], [], [], 8)[0], "未收到生圖程序回應"
        return proc, writer
    except BaseException:
        os.close(writer)
        proc.kill()
        proc.wait()
        raise


def rejected(home, message, **job):
    proc, writer = start(home, **job)
    try:
        assert proc.stdout.peek(1)[:1] == b"{", "無效要求不應通知父程序釋放顯存"
        assert proc.wait(timeout=5) == 0
        assert message in json.load(proc.stdout)["error"]
    finally:
        os.close(writer)
        proc.kill()
        proc.wait()


if os.geteuid() == 0 or Path("/run/agenticos-local-ai/render.sock").exists():
    raise SystemExit("需使用普通帳號及無共用模型池的 CUDA 站台")
with tempfile.TemporaryDirectory() as folder:
    home = Path(folder)
    broken = home / "broken.png"
    broken.write_bytes(b"invalid")
    rejected(home, "圖片描述", prompt="")
    rejected(home, "無法讀取原圖", prompt="測試", source=str(broken))
    rejected(home, "無法讀取原圖", prompt="測試", source=str(home / "missing.png"))
    render = home / "Pictures/AgenticOS"
    proc, writer = start(home, prompt="測試")
    try:
        assert proc.stdout.read(1) == b"\x1e"
        with (render / ".render.lock").open("rb") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                pass
            else:
                raise AssertionError("生圖程序未持有鎖")
            rejected(home, "另一張圖片正在生成", prompt="測試")
        os.write(writer, b"\0")
        assert proc.wait(timeout=5) == 0
        assert "調度確認" in json.load(proc.stdout)["error"]
        assert [f.name for f in render.iterdir()] == [".render.lock"]
    finally:
        os.close(writer)
        proc.kill()
        proc.wait()
    print("無效要求、損壞及遺失原圖、並行生圖不要求卸載；拒絕後無圖片殘留")
