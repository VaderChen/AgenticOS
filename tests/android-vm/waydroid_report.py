#!/usr/bin/env python3
"""離線核對 Waydroid 虛擬機測試留下的序列埠日誌，保留原始 PNG 供目視比對。"""

import argparse
import base64
from pathlib import Path
import re


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def report(directory, sdk=False, online=False):
    text = (directory / "console.log").read_text(encoding="utf-8")
    checks = [
        "BOOT=1 CPU=arm64-v8a",
        "package:/system/product/priv-app/GmsCore/GmsCore.apk",
        "com.google.android.gms.persistent",
        "Service media.camera: not found\nCAMERA_DONE",
        "Activity: org.example.client/.Main",
        "Activity: com.google.android.apps.maps/com.google.android.maps.MapsActivity",
        "RUN_DONE", "reboot: Power down", "QEMU_EXIT=0",
    ]
    for value in checks:
        check(value in text, f"缺少測試紀錄 {value}")
    check(text.count("\nSuccess\n") == 2, "兩份 APK 都必須安裝成功")
    check(text.count("\nStatus: ok\n") == 2, "兩個 Activity 都必須啟動成功")
    check(re.search(r"Client AppBindRecord.*:com\.google\.android\.apps\.maps/", text),
          "地圖未出現在 Play 服務的連線清單")
    check(not re.search(r"AndroidRuntime: Process: (?:com\.google\.android\.(gms|apps\.maps)|org\.example\.client)", text),
          "應用程式或 Play 服務中斷")
    after = text.partition("SHOT=search\n")[2]
    returned = after.partition("SHOT=result\n")[2] if online else after
    check(re.search(r"mCurrentFocus=.*com\.google\.android\.apps\.maps/", returned),
          "返回後地圖未取得焦點")
    crashes = set(re.findall(r"AndroidRuntime: Process: com.android.systemui, PID: (\d+)", text))
    if sdk or online:
        check(not crashes, "SystemUI 在啟動期間重啟")
        processes = re.findall(r"^\S+\s+(\d+)\s+.*\scom\.android\.systemui$", text, re.M)
        check(len(processes) >= 2 and len(set(processes)) == 1, "無法確認 SystemUI 持續執行")
        check("CAMERA: ignore\n" in text, "測試機 shell 仍能要求使用相機")
        check("Service media.camera: not found\nCAMERA_RECHECK_DONE" in after,
              "操作地圖後未確認相機已移除")
        for result in (r"availability=0", r"broker=com\.google\.android\.gms\.common\.internal\.IGmsServiceBroker",
                       r"settings=ok gps=(?:true|false) network=(?:true|false)"):
            check(re.search(r"I GMSProbe: " + result + "$", text, re.M), f"缺少 SDK 回應 {result}")
        print("Play 服務可用性、遠端介面、定位設定回應及 SystemUI 程序檢查通過")
    elif crashes:
        print(f"注意，SystemUI 曾重啟，日誌含 {len(crashes)} 個不同的崩潰程序")
    expected = ["client", "maps", "search"]
    if online:
        expected.extend(["result", "streets"])
        entry = text.partition("SHOT=maps\n")[2].partition("SHOT=search\n")[0]
        submitted = after.partition("\nSUBMITTED\n")[2]
        check("mInputShown=true" in entry and re.search(r"^QUERY=.+$", entry, re.M) and submitted,
              "缺少搜尋輸入或送出紀錄")
        check(re.search(r"mCurrentFocus=.*com\.google\.android\.apps\.maps/", submitted.partition("SHOT=result\n")[0]),
              "送出後地圖未取得焦點")
        check(re.search(r"NetworkAgentInfo.*ETHERNET.*&VALIDATED\b", submitted),
              "搜尋時未確認 Android 網路通過連線驗證")
        for scope in ("FINE", "COARSE"):
            check(f"ACCESS_{scope}_LOCATION: granted=false" in returned, "未能確認地圖未取得定位授權")
    shots = {}
    for name, block in re.findall(r"SHOT=(\w+)\nSCREEN_START\n(.*?)SCREEN_END", text, re.S):
        check(name in expected and name not in shots, "非預期或重複的畫面")
        png = base64.b64decode("".join(block.split()), validate=True)
        check(png.startswith(b"\x89PNG\r\n\x1a\n") and png.endswith(b"IEND\xaeB\x60\x82"), "截圖不完整")
        shots[name] = png
    check(list(shots) == expected and len(set(shots.values())) == len(expected),
          "各測試階段須依序取得不同的完整截圖")
    for key, png in shots.items():
        path = directory / ("binder.png" if key == "client" else f"{key}.png")
        if path.exists():
            check(path.read_bytes() == png, f"現有截圖不符 {path.name}")
        else:
            with path.open("xb") as out:
                out.write(png)
    print("無相機服務、安裝、啟動、地圖與 Play 服務連線、返回及關機紀錄通過")
    if online:
        print("已核對網路、鍵盤、送出搜尋與街道截圖，仍需確認圖資、地點及資訊卡")
    else:
        print("仍需目視核對測試程式、地圖首頁及搜尋文字")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--sdk", action="store_true", help="要求 SDK 回應、SystemUI 穩定與第二次相機檢查")
    parser.add_argument("--online", action="store_true", help="另要求網路驗證與送出搜尋後的截圖，包含 SDK 檢查")
    args = parser.parse_args()
    report(args.directory, args.sdk, args.online)
