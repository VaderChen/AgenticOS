#!/usr/bin/env python3
"""以兩套安裝驗證 macOS 原生桌面、資料隔離與返回啟動選單。"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import time
from pathlib import Path
from uuid import uuid4


def run(app, root, phase):
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE=phase)
    report = root / f"{phase}.json"
    with (root / (phase + ".log")).open("w") as log:
        process = subprocess.Popen([app], env=env, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 24
            while time.monotonic() < deadline:
                if report.exists():
                    result = json.loads(report.read_text(encoding="utf-8"))
                    if not result["success"]:
                        raise RuntimeError(f"{phase} 失敗　{result}")
                    if process.wait(timeout=10) != 0:
                        raise RuntimeError(f"{phase} 的 App 未能正常結束。")
                    return result
                if process.poll() is not None and not report.exists():
                    raise RuntimeError(f"{phase} 的 App 程序提前退出　{process.returncode}")
                time.sleep(0.1)
            raise TimeoutError(f"等候 {phase} 回報逾時　{root}")
        finally:
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    arguments = parser.parse_args()
    executable = arguments.app.resolve() / "Contents" / "MacOS" / "AgenticOS"
    root = Path(__file__).resolve().parents[1] / ".build" / "native-smoke" / str(uuid4()).upper()
    root.mkdir(parents=True)
    try:
        first = run(executable, root, "write-a")
        second = run(executable, root, "write-b")
        restored_first = run(executable, root, "read-a")
        restored_second = run(executable, root, "read-b")
        menu = run(executable, root, "return-a")
        if first["environments"] != 2 or first["selected"] == second["selected"]:
            raise RuntimeError("未選中兩份獨立安裝。")
        if [(first["selected"], "arm64 profile a"), (second["selected"], "arm64 profile b")] != [
            (restored_first["selected"], restored_first["output"]),
            (restored_second["selected"], restored_second["output"]),
        ]:
            raise RuntimeError("重開後的資料或已選環境不符。")
        for report in (first, second, restored_first, restored_second):
            if report.get("launcher") != "linux-arm64-desktop":
                raise RuntimeError("App 未執行 Linux 發行套件。")
            profile = root / "Environments" / report["selected"]
            manifest = json.loads((profile / "manifest.json").read_text(encoding="utf-8"))
            executable = profile / "linux-root/opt/agenticos/agenticos-desktop"
            if hashlib.sha256(executable.read_bytes()).hexdigest() != manifest["desktopSHA256"]:
                raise RuntimeError("原始 ARM64 ELF 校驗值不符。")
            diagnostics = (profile / "desktop.log").read_text(encoding="utf-8")
            requested = re.search(r"^display_framebuffer width=(\d+) height=(\d+)$", diagnostics, re.M)
            actual = re.search(r"^fbdev mmap (\d+)x(\d+)$", diagnostics, re.M)
            if not requested or not actual or requested.groups() != actual.groups():
                raise RuntimeError("Linux framebuffer 與 App 取得的像素尺寸不符。")
            width, height = map(int, actual.groups())
            expected_bytes = (width * height * 4 + 4095) & ~4095
            if (profile / "framebuffer.bin").stat().st_size != expected_bytes:
                raise RuntimeError("Linux framebuffer 的檔案大小不符。")
        if menu["environments"] != 2 or menu.get("selected") is not None:
            raise RuntimeError("返回啟動選單後未列出兩套可啟動的安裝。")
        print("兩套 AgenticOS 都已安裝，原生桌面接受滑鼠點擊和鍵盤輸入。")
        print("重開後選擇環境 A 與 B，兩邊從相同檔名讀回各自內容。")
        print("從桌面返回啟動選單後，兩套安裝都可重新選擇。")
        print(f"Linux framebuffer 已核對為 {width}×{height}。")
    finally:
        print(f"Smoke 資料與畫面　{root}")


if __name__ == "__main__":
    main()
