#!/usr/bin/env python3
"""在獨立的 Mac Debug 桌面匯入或開啟網頁型應用程式，輸出實際版次與畫面。"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from uuid import UUID

LIMIT = 64 * 1024 * 1024


def read_package(path, executable):
    if path.suffix.lower() != ".aosapp" or not path.is_file():
        raise ValueError("請指定本機 .aosapp 套件檔。")
    result = subprocess.run([executable, "--app-info", path.absolute()], timeout=20, capture_output=True)
    if result.returncode:
        raise ValueError("套件檢查失敗，請核對套件格式與版本。")
    summary = json.loads(result.stdout)
    with path.open("rb") as file:
        raw = file.read(LIMIT + 1)
    if len(raw) > LIMIT:
        raise ValueError("套件超過 64 MiB。")
    if summary["sha256"] != hashlib.sha256(raw).hexdigest():
        raise ValueError("套件在檢查期間已變更。")
    package = json.loads(raw.decode("utf-8"))
    if not isinstance(package.get("view"), dict) or package["view"].get("type") != "web":
        raise ValueError("預覽只支援網頁型套件。")
    package.setdefault("revision", 1)
    package["view"].setdefault("script", "")
    return package, summary["sha256"]


def installed(root, report, app_id, expected):
    if report.get("launcher") != "linux-arm64-desktop" or report.get("environments") != 1:
        raise ValueError("未連接到獨立的 ARM64 桌面。")
    profile = str(UUID(report["selected"])).upper()
    guest = root / "Environments" / profile / "linux-root"
    library = guest / "var/lib/agenticos/apple-app-library/desktop.json"
    if root.resolve() not in library.resolve().parents:
        raise ValueError("套件庫不在測試環境內。")
    app = json.loads(library.read_bytes())["Apps"].get(app_id)
    if not app or app.get("Installed") is not True:
        raise ValueError("指定的應用程式未安裝。")
    manifest = app["Manifest"]
    if manifest["id"] != app_id or (manifest.get("view") or {}).get("type") != "web":
        raise ValueError("指定的應用程式沒有可預覽的網頁。")
    if expected is not None and manifest != expected:
        raise ValueError(f"客體實際使用的 v{manifest['revision']} 與指定套件不符，請檢查版次及欄位相容性。")
    return manifest


def preview(args, root):
    contents = args.app.resolve() / "Contents"
    with (contents / "Info.plist").open("rb") as file:
        if plistlib.load(file)["CFBundleIdentifier"] != "dev.agenticos.apple.local-desktop-smoke":
            raise ValueError("請使用獨立識別碼 local-desktop-smoke 的 Mac Debug App。")
    executable = contents / "MacOS/AgenticOS"
    app_id, expected, digest = args.id, None, None
    if args.package:
        expected, digest = read_package(args.package, executable)
        app_id = expected.get("id")
    if not isinstance(app_id, str) or not re.fullmatch(r"[a-z][a-z0-9_.-]{0,47}", app_id):
        raise ValueError("應用程式識別碼不正確。")
    if args.play and app_id != "games.mahjong":
        raise ValueError("完整牌局測試只適用於全民打麻將。")
    phase = "mahjong-a" if args.play else "app-preview-a"
    names = ["mahjong-auto", "mahjong-details", "mahjong-next", "mahjong-peak"] if args.play else ["app-preview"]
    home = root / "home"
    (home / "Library/Application Support").mkdir(parents=True)
    env = dict(os.environ, HOME=str(home), CFFIXED_USER_HOME=str(home),
               AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE=phase,
               AGENTICOS_SMOKE_APP_ID=app_id)
    env.pop("AGENTICOS_SMOKE_PACKAGE_PATH", None)
    env.pop("AGENTICOS_SMOKE_PACKAGE_SHA256", None)
    if args.package:
        env.update(AGENTICOS_SMOKE_PACKAGE_PATH=str(args.package.absolute()), AGENTICOS_SMOKE_PACKAGE_SHA256=digest)
    run = subprocess.run([executable, "-appResolution", args.resolution],
                         env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=150)
    report_path = root / (phase + ".json")
    if not report_path.exists():
        raise RuntimeError(f"Mac App 未產生測試報告，結束碼為 {run.returncode}。請確認 Debug 組建支援預覽。")
    report = json.loads(report_path.read_bytes())
    if run.returncode or not report.get("success"):
        raise RuntimeError(report.get("error") or f"Mac App 結束碼為 {run.returncode}。")
    manifest = installed(root, report, app_id, expected)
    images = []
    for name in names:
        image = root / (name + ".png")
        with image.open("rb") as stream:
            if stream.read(8) != b"\x89PNG\r\n\x1a\n":
                raise ValueError("未取得有效的 PNG 畫面。")
        images.append(image)
    # 等待客體確認套件內容後才輸出，避免誤用同名舊版的預覽。
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    for image in images:
        shutil.copyfile(image, output / image.name)
    result = dict(success=True, id=app_id, revision=manifest["revision"], system=report["version"],
                  source="package" if expected else "bundled", images=[str(output / i.name) for i in images])
    if digest:
        result["sha256"] = digest
    (output / "report.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", required=True, type=Path, help="隔離組建的 AgenticOS.app")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--package", type=Path, help="匯入及啟動指定的 .aosapp")
    source.add_argument("--id", help="直接啟動發行版裡的網頁應用程式")
    parser.add_argument("--output", required=True, type=Path, help="存放 PNG 與 JSON 的新目錄")
    parser.add_argument("--resolution", default="720p", choices=["720p", "1080p", "1440p", "2160p"])
    parser.add_argument("--play", action="store_true", help="驗證麻將教學、代打、詳解、續局及巔峰模式")
    args = parser.parse_args()
    try:
        if args.output.exists():
            raise ValueError("輸出目錄已存在，請指定新目錄。")
        with tempfile.TemporaryDirectory(prefix="agenticos-preview-") as folder:
            result = preview(args, Path(folder).resolve())
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(json.dumps(dict(success=False, error=str(error)), ensure_ascii=False), file=sys.stderr)
        return 1
    print(json.dumps(result, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
