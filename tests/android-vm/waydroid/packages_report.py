#!/usr/bin/env python3
"""核對每次安裝、啟動、程序及前景，保留原始畫面。功能仍須目視檢查。"""

import base64
import csv
import json
from pathlib import Path
import re
import sys


def report(directory):
    text = (directory / "console.log").read_text()
    records = json.loads((directory / "packages.json").read_text())
    rows = []
    for app in records:
        key, name = app["key"], app["package"]
        _, start, remaining = text.partition(f"BEGIN={key} PACKAGE={name}\n")
        body, end, _ = remaining.partition(f"END={key}\n")
        shot = re.search(rf"SHOT={key}\nSCREEN_START\n(.*?)SCREEN_END", body, re.S)
        screenshot = ""
        if shot:
            png = base64.b64decode("".join(shot[1].split()), validate=True)
            if not png.startswith(b"\x89PNG\r\n\x1a\n") or not png.endswith(b"IEND\xaeB`\x82"):
                raise ValueError(f"截圖損壞 {key}")
            path = directory / f"{key}.png"
            if not path.exists():
                with path.open("xb") as fp:
                    fp.write(png)
            elif png != path.read_bytes():
                raise ValueError(f"截圖不符 {key}")
            screenshot = path.name
        installed = f"INSTALLED={key}\n" in body and "package:" in body and (
            len(re.findall("^package:", body, re.M)) == app["count"])
        focus = next(iter(re.findall(r"mCurrentFocus=.*? u\d+ ([^/ }]+)/", body)), "")
        status = re.search(r"^Status: (.+)$", body, re.M)
        # 媒體提供者等背景程序也可能出現 ANR，只把目標套件的事件歸到該次測試。
        target = re.escape(name) + r"(?=[:, >]|$)"
        crashed = re.search(r"(?:(?:am_crash|am_anr)\s*:\s*\[\d+,\d+,|AndroidRuntime: Process: |>>> )"
                            + target + r".*", body, re.M)
        fault = re.search(r"Failure \[.*?\]|^Error: .*|INSTALL_[A-Z_]+", body, re.M)
        if crashed:
            fault = crashed
        if not (start and end):
            outcome = "未完成"
        elif f"PREINSTALLED={key}" in body:
            outcome = "已有同名套件，跳過"
        elif not installed:
            outcome = "安裝失敗"
        elif crashed:
            outcome = "崩潰或無回應"
        elif "Error: 無可用的啟動器入口" in body:
            outcome = "無啟動入口"
        elif focus == name and screenshot:
            outcome = "在前景" if status and status[1] == "ok" else "啟動逾時後在前景"
        elif not status or status[1] != "ok":
            outcome = "未完成啟動"
        elif focus == "com.android.permissioncontroller":
            outcome = "權限提示"
        elif focus != name:
            outcome = "其他視窗在前景"
        else:
            outcome = "缺少截圖"
        rows.append([key, name, app["code"], app["count"], "是" if installed else "否",
                     outcome, focus, screenshot, fault[0][:240] if fault else ""])
        print(key, name, outcome, rows[-1][-1][:80])
    with (directory / "report.tsv").open("w", newline="") as fp:
        writer = csv.writer(fp, delimiter="\t", lineterminator="\n")
        writer.writerow(["編號", "套件", "版本碼", "分包數", "已安裝", "觀察", "前景套件", "截圖", "異常摘要"])
        writer.writerows(rows)
    for mark in ("BOOT=1 ", "Service media.camera: not found\nCAMERA_DONE",
                 "Service media.camera: not found\nCAMERA_RECHECK_DONE",
                 "RUN_DONE", "reboot: Power down", "QEMU_EXIT=0"):
        if mark not in text:
            raise ValueError(f"缺少測試紀錄 {mark}")
    if len(re.findall(r"^END=app\d+$", text, re.M)) != len(rows) or any(r[5] == "未完成" for r in rows):
        raise ValueError("有未完成的套件測試")
    print(f"已測 {len(rows)} 份，安裝 {sum(r[4]=='是' for r in rows)} 份。開機、無相機與關機檢查通過。")


if __name__ == "__main__":
    report(Path(sys.argv[1]))
