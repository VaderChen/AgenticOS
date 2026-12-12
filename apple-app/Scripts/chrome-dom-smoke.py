"""在一次性客體目錄中，使用已建置的 Mac App 與可信的 ARM64 Chrome 根檔案包驗證 JavaScript。"""
import argparse
import os
from pathlib import Path
import sys
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path, help="已建置的 AgenticOS.app")
    parser.add_argument("archive", type=Path, help="包含 Chrome 及其 Linux 相依函式庫的 tar.gz")
    parser.add_argument("--graphics", choices=("cpu", "angle"), default="cpu")
    args = parser.parse_args()
    modules = args.app.resolve() / "Contents/Resources/Arm64Userland"
    sys.path.insert(0, str(modules))
    from linuxarm64 import LinuxProcess, unpack_embedded

    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        root.mkdir()
        unpack_embedded(args.archive, root)
        for directory in ("home/browser", "var/tmp", "tmp", "run", "dev/shm", "root"):
            (root / directory).mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryFile() as output:
            reader, writer = os.pipe()
            try:
                guest = LinuxProcess(root, profile, width=64, height=64, control=reader, wire=output.fileno())
                try:
                    path = "/opt/google/chrome/chrome"
                    graphics = (["--use-gl=angle", "--use-angle=vulkan"] if args.graphics == "angle"
                                else ["--disable-gpu", "--disable-software-rasterizer"])
                    page = ("data:text/html,<title>AgenticOS</title><output></output>"
                            "<script>document.querySelector('output').textContent=6*7</script>")
                    command = [path, "--headless", *graphics, "--disable-background-networking",
                               "--disable-extensions", "--disable-component-update", "--disable-default-apps",
                               "--disable-sync",
                               "--no-first-run", "--dump-dom", "--user-data-dir=/home/browser/Test", page]
                    binary, command = guest.executable(path, command)
                    mesa = guest.mesa.install(guest)
                    if not mesa:
                        raise RuntimeError("缺少隨附的 Mesa 執行環境")
                    env = ["HOME=/home/browser", "LANG=C", "TMPDIR=/tmp", "PATH=/usr/bin:/bin",
                           "LD_LIBRARY_PATH=/lib/aarch64-linux-gnu:/usr/lib/aarch64-linux-gnu:"
                           "/opt/google/chrome:" + mesa + "/lib"]
                    start = time.monotonic()
                    guest.load(binary, command, env, path)
                    status = guest.run()
                finally:
                    guest.shutdown()
            finally:
                os.close(reader)
                os.close(writer)
            output.seek(0)
            html = output.read()
            if status or b"<output>42</output>" not in html or b"<script>" not in html:
                raise RuntimeError(f"Chrome 回傳 {status}，未取得正確的 JavaScript 計算結果")
            # DOM 正確不等於硬體加速或視窗合成通過。
            print(f"AOS_JS_DOM_PASS {time.monotonic() - start:.2f}s")


if __name__ == "__main__":
    main()
