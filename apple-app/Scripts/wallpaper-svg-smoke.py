#!/usr/bin/env python3
"""在兩份臨時環境中驗證 Mac 桌面的 SVG 共享、暫停與玻璃合成。"""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


def check(executable, source, root, glass):
    phase = "wallpaper-glass-a" if glass else "wallpaper-video-a"
    profile = root / "Environments" / source.name
    profile.parent.mkdir()
    subprocess.run(["cp", "-cR", source, profile], check=True)
    home = profile / "linux-root/home/agenticos"
    state = home / ".local/state/agenticos"
    if not state.resolve().is_relative_to(profile):
        raise ValueError("測試目錄必須位於臨時環境內。")
    state.mkdir(parents=True, exist_ok=True)

    def write(path, text):
        path.unlink(missing_ok=True)
        path.write_text(text, encoding="utf-8")
        path.chmod(0o600)

    begin = 12 if glass else 0
    write(home / "loop.SVG", f"""<svg xmlns="http://www.w3.org/2000/svg" width="640" height="360">
      <rect width="100%" height="100%" fill="red">
        <animate attributeName="fill" values="red;blue" calcMode="discrete"
                 begin="{begin}s" dur="0.8s" repeatCount="indefinite"/>
      </rect>
    </svg>""")
    write(state / "wallpaper", "v1\tvideo-fill\t26384b\n/home/agenticos/loop.SVG")
    write(state / "wallpaper-motion", "on\n")
    write(state / "theme", f"v1\tclassic\tclassic\t{7 if glass else 0}\n")
    log = profile / "desktop.log"
    log.unlink(missing_ok=True)
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE=phase)
    subprocess.run([executable, "-appResolution", "720p"], env=env, check=True, timeout=60)
    report = json.loads((root / f"{phase}.json").read_text())
    if not report["success"]:
        raise RuntimeError(report)
    diagnostics = log.read_text()
    frames = re.search(r"mac_metal_wallpaper_shared frames=(\d+)", diagnostics)
    native = re.search(r"mac_metal_wallpaper_native frames=(\d+)", diagnostics)
    effects = re.search(r"mac_metal_wallpaper uploads=0 pixels=0 effects=\d+ glass=(\d+)", diagnostics)
    starts = diagnostics.count("apple_wallpaper_socket_open")
    if not frames or int(frames[1]) < 2 or not effects or (int(effects[1]) > 0) != glass:
        raise RuntimeError(f"{phase} 未使用預期的共享與合成路徑。")
    if not native or int(native[1]) < 2:
        raise RuntimeError(f"{phase} 未使用原尺寸桌布合成。")
    if starts != (1 if glass else 2):
        raise RuntimeError(f"{phase} 播放器啟動次數不符，實際為 {starts}。")
    print("十二秒靜止後透過玻璃播放" if glass else "遮住時暫停與恢復",
          f"通過，Metal 共享 {frames[1]} 格，原尺寸合成 {native[1]} 次，像素上傳 0。")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--environment", type=Path, required=True, help="已安裝的 ARM64 測試環境目錄")
    args = parser.parse_args()
    source = args.environment.resolve()
    if not (source / "manifest.json").is_file():
        parser.error("找不到測試環境的 manifest.json。")
    for glass in (False, True):
        with tempfile.TemporaryDirectory(prefix="agenticos-svg-") as folder:
            check(args.app.resolve() / "Contents/MacOS/AgenticOS", source, Path(folder).resolve(), glass)


if __name__ == "__main__":
    main()
