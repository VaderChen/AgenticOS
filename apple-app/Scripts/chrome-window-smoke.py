"""以已建置的 Mac App 和可信的 Linux 根檔案包驗證 ARM64 Chrome 畫面、點擊與鍵盤。

根檔案包應包含 /opt/google/chrome、/usr/bin/{Xtigervnc,xkbcomp,sh}、XKB 資料及相依函式庫。
"""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time


def prepare(root):
    for directory in ("home/browser", "var/tmp", "tmp/.X11-unix", "run", "dev/shm", "root", "var/lib/xkb"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    for name in ("bin", "lib"):
        if not (root / name).exists():
            (root / name).symlink_to("usr/" + name)
    (root / "tmp").chmod(0o1777)
    (root / "tmp/.X11-unix").chmod(0o1777)
    fields = (b"", b"102", b"MIT-MAGIC-COOKIE-1", os.urandom(16))
    with (root / "tmp/test.xauth").open("xb") as cookie:
        os.fchmod(cookie.fileno(), 0o600)
        cookie.write(b"\xff\xff" + b"".join(struct.pack(">H", len(x)) + x for x in fields))
    (root / "tmp/page.html").write_text("""<!doctype html><meta charset=utf-8>
<body style="background:#ee3322">AgenticOS
<script>
document.onclick = () => { document.body.style.background = '#06db7a'; };
document.onkeydown = e => {
    if (e.key.toLowerCase() === 'a') document.body.style.background = '#7c49e6';
};
</script>""")


def run(guest, probe):
    server = ["/usr/bin/Xtigervnc", ":102", "-geometry", "960x520", "-depth", "24", "-s", "0",
              "-nolisten", "tcp", "-auth", "/tmp/test.xauth", "-rfbport", "-1",
              "-rfbunixpath", "/tmp/test.rfb", "-rfbunixmode", "0600", "-SecurityTypes", "None"]
    browser = ["/opt/google/chrome/chrome", "--ozone-platform=x11", "--disable-gpu",
               "--disable-software-rasterizer", "--disable-background-networking", "--disable-extensions",
               "--disable-component-update", "--disable-default-apps", "--disable-sync", "--no-first-run",
               "--no-default-browser-check", "--user-data-dir=/home/browser/Test", "--window-position=0,0",
               "--window-size=960,520", "--app=file:///tmp/page.html"]
    env = ["HOME=/home/browser", "LANG=C", "TMPDIR=/tmp", "PATH=/usr/bin:/bin", "DISPLAY=:102",
           "XAUTHORITY=/tmp/test.xauth", "LD_LIBRARY_PATH=/lib/aarch64-linux-gnu:/usr/lib/aarch64-linux-gnu:"
           "/opt/google/chrome:" + guest.mesa.install(guest) + "/lib"]
    guest.load(guest.host_path(server[0]), server, env, server[0])

    def launch(binary, command):
        pid = next(guest.identifiers)
        child = guest.new_process(pid, guest.pid)
        guest.processes[pid] = child
        child.load(binary, command, env, command[0])
        return child

    original = guest.poll_app_library
    client = chrome = None
    start = time.monotonic()

    def step(services):
        nonlocal client, chrome
        if time.monotonic() - start > 240:
            raise TimeoutError("未收到預期的 Chrome 畫面")
        if client is None and any("test.rfb" in str(k) for k in guest.unix_names):
            client = launch(probe, ["/tmp/probe"])
            chrome = launch(guest.host_path(browser[0]), browser)
        for child in (client, chrome):
            if child and (child.status is not None or child.stopped):
                if child is not client or child.status != 0 or child.stopped:
                    raise RuntimeError(f"客體程序 {child.pid} 結束 {child.status} {child.stopped}")
                guest.status = 0
        return original(services)

    guest.poll_app_library = step
    try:
        if guest.run() or client is None or client.status != 0:
            raise RuntimeError("未完成 Chrome 視窗測試")
    finally:
        guest.poll_app_library = original
    print(f"AOS_CHROME_WINDOW_PASS {time.monotonic() - start:.2f}s")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.app.resolve() / "Contents/Resources/Arm64Userland"))
    from linuxarm64 import LinuxProcess, unpack_embedded

    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        root.mkdir()
        unpack_embedded(args.archive, root)
        prepare(root)
        probe = profile / "probe"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2", "-Wall",
                        "-Wextra", "-Werror", Path(__file__).with_suffix(".c"),
                        Path(__file__).resolve().parents[2] / "linux/browser/tiles.c", "-o", probe], check=True)
        reader, writer = os.pipe()
        try:
            guest = LinuxProcess(root, profile, width=64, height=64, control=reader)
            try:
                run(guest, probe)
            finally:
                guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    main()
