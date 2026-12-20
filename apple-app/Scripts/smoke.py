#!/usr/bin/env python3
"""以兩個獨立的 App 程序驗證工具往返與對話還原。"""

import argparse
import json
import os
from pathlib import Path
import subprocess
import time
import uuid


def wait_for_report(path, process=None):
    deadline = time.monotonic() + 150
    while time.monotonic() < deadline:
        if path.is_file():
            return json.loads(path.read_text(encoding="utf-8"))
        if process is not None and process.poll() is not None:
            raise RuntimeError(f"App 程序在回報前結束（{process.returncode}）。")
        time.sleep(0.25)
    raise TimeoutError(f"等候 App 回報逾時。{path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--base-url", required=True)
    parser.add_argument("--model", required=True)
    parser.add_argument("--stream", action="store_true", help="使用 Responses 串流，檢查預覽是否確實更新")
    options = parser.parse_args()
    app = options.app.resolve()
    smoke_id = str(uuid.uuid4()).upper()
    work = Path(__file__).resolve().parent.parent / ".build" / "smoke"
    work.mkdir(parents=True, exist_ok=True)
    settings = {
        "AGENTICOS_SMOKE_ID": smoke_id,
        "AGENTICOS_SMOKE_ROOT": str(work),
        "AGENTICOS_SMOKE_API": options.base_url,
        "AGENTICOS_SMOKE_MODEL": options.model,
        "AGENTICOS_SMOKE_STREAM": "1" if options.stream else "0",
        "AGENTICOS_SMOKE_KEY": os.environ.get("AGENTICOS_SMOKE_KEY", ""),
    }
    executable = app / "Contents" / "MacOS" / "AgenticOS"
    state = work / smoke_id

    def run(phase):
        env = dict(settings, AGENTICOS_SMOKE_PHASE=phase)
        report = state / f"{phase}.json"
        with (work / f"{smoke_id}-{phase}.log").open("w") as log:
            process = subprocess.Popen([executable], env=dict(os.environ, **env), stdout=log, stderr=log)
            try:
                return wait_for_report(report, process)
            finally:
                if process.poll() is None:
                    process.terminate()
                process.wait(timeout=10)

    send = run("send")
    if not send["success"]:
        raise RuntimeError(send.get("error") or "對話失敗。")
    if not send["cleared"] or (options.stream and not send["previews"]):
        raise RuntimeError("未顯示串流預覽或未在回覆結束時清理暫存。")
    entries = send["entries"]
    if len(entries) < 3 or entries[0]["kind"] != "user" or entries[-1]["kind"] != "assistant":
        raise RuntimeError("沒有收到完整的對話紀錄。")
    if not any(entry.get("tool") == "linux_uname" and entry["text"] == "Linux aarch64" for entry in entries):
        raise RuntimeError("缺少 Linux 客體的工具結果。")
    reply = entries[-1]["text"]
    if "linux" not in reply.lower() or not any(arch in reply.lower() for arch in ("aarch64", "arm64")):
        raise RuntimeError(f"模型回覆未採用 Linux 工具結果。{reply}")
    restore = run("restore")
    if not restore["success"] or restore["entries"] != entries:
        raise RuntimeError("重新啟動後的完整對話與原始紀錄不一致。")
    print(f"工具輸出　Linux aarch64\n模型回覆　{reply}\n重開驗證　{len(entries)} 筆完全一致\n報告所在　{state}")


if __name__ == "__main__":
    main()
