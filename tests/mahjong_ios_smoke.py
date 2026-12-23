"""在獨立的 iOS 模擬器用 AXe 操作 WKWebView。使用方法見麻將 README。"""
import argparse
import json
import os
import plistlib
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

BUNDLE = "dev.agenticos.test.MahjongTouch"


def run(*args):
    return subprocess.check_output(args, text=True).strip()


def sim(*args):
    return run("xcrun", "simctl", *args)


def build(app, html):
    app.mkdir()
    info = dict(CFBundleIdentifier=BUNDLE, CFBundlePackageType="APPL", CFBundleExecutable="Probe",
                CFBundleName="Probe", CFBundleVersion="1", CFBundleShortVersionString="1.0",
                MinimumOSVersion="17.0", CFBundleSupportedPlatforms=["iPhoneSimulator"],
                UIDeviceFamily=[1, 2], UILaunchScreen={},
                UIApplicationSceneManifest={"UIApplicationSupportsMultipleScenes": False},
                UISupportedInterfaceOrientations=["UIInterfaceOrientationPortrait"])
    (app / "Info.plist").write_bytes(plistlib.dumps(info))
    shutil.copyfile(html, app / "game.html")
    sdk = run("xcrun", "--sdk", "iphonesimulator", "--show-sdk-path")
    run("xcrun", "--sdk", "iphonesimulator", "swiftc", "-target", "arm64-apple-ios17.0-simulator",
        "-sdk", sdk, "-swift-version", "5", "-parse-as-library", Path(__file__).with_suffix(".swift"),
        "-o", app / "Probe")
    run("codesign", "-f", "-s", "-", app)


def play(axe, device, story, autoplay):
    log = Path(sim("get_app_container", device, BUNDLE, "data")) / "Documents/state.json"
    state = {}

    def expect(event):
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            if log.exists():
                observed = json.loads(log.read_text())
                if observed["sequence"] > state.get("sequence", 0) and observed["event"] == event:
                    assert observed["scale"] == 1, "畫面縮放改變"
                    state.update(observed)
                    return
            time.sleep(0.05)
        raise TimeoutError(f"未收到 {event}，最近畫面 {log.read_text() if log.exists() else '尚未載入'}")

    def touch(command, *args, event="pointerup"):
        run(axe, command, "--udid", device, *map(str, args))
        expect(event)

    def tap(name):
        x, y = state["controls"][name][:2]
        touch("tap", "-x", round(x), "-y", round(y))

    def slide(name, other=None):
        # 使用旋轉後的實際位置。沿長邊滑動，起訖點皆在同一個控制項內。
        x, y, width, height, _ = state["controls"][name]
        dx, dy = (11, 0) if width > height else (0, 11)
        if other:
            dx = dy = 0
            end_x, end_y = state["controls"][other][:2]
        else:
            end_x, end_y = x + dx, y + dy
        touch("swipe", "--start-x", round(x-dx), "--start-y", round(y-dy),
              "--end-x", round(end_x), "--end-y", round(end_y), "--duration", 1.2)

    expect("load")
    tap("rotate")
    if story:
        tap("mode1")
    tap("start")
    if story:
        tap("beginDuel")
    slide("tip")
    assert state["controls"]["tip"][-1] == "教學", "慢按教學失敗"
    if autoplay:
        suggestion, reason = state["suggestion"], state["reason"]
        tap("tip")
        assert state["controls"]["tip"][-1] == "代打" and "takeOver" in state["controls"]
        assert suggestion and reason and (suggestion, reason) == (state["suggestion"], state["reason"])
        tap("explain")
        assert not state["discarded"] and "backToTable" in state["controls"]
        time.sleep(5.5)
        tap("backToTable")
        assert not state["discarded"]
        expect("autoplay")
        assert state["discarded"] == 1 and state["discard"] == suggestion
        assert state["elapsed"] >= 5400, state["elapsed"]
        assert 1150 <= state["delay"] < 1750, state["delay"]
        print("故事模式" if story else "標準模式", "代打詳解", round(state["elapsed"]), "毫秒，手動關閉後", round(state["delay"]), "毫秒打出", suggestion, reason)
        return
    slide("hand0", "hand1")
    assert not state["selected"], "跨牌誤選"
    # 旋轉後牌頭朝右。從牌頭或取消鍵上方起按，慢慢向內移，避免點到教學詳解。
    for name, ratio, before, after in (("hand0", .125, "", "hand0"), ("deselect", .22, "hand0", "")):
        x, y, width, _, _ = state["controls"][name]
        right = x + width / 2
        touch("touch", "-x", round(right + ratio * width), "-y", round(y), "--down", event="pointerdown")
        assert state["selected"] == before and not state["discarded"]
        time.sleep(.8)
        touch("touch", "-x", round(right - 3), "-y", round(y), "--up")
        assert state["selected"] == after and not state["discarded"], f"{name} 從上緣往內慢按失敗"
    # 旋轉後相鄰牌上下排列，分別測試直向微移及沿牌縫斜移。
    def edge_press(name, neighbor, offset, inside=2):
        x, y, _, height, _ = state["controls"][name]
        _, other_y, _, other_h, _ = state["controls"][neighbor]
        boundary = round((y + height/2 + other_y - other_h/2) / 2)
        touch("touch", "-x", round(x)-offset, "-y", boundary-inside, "--down", event="pointerdown")
        assert not state["selected"], "慢按尚未放開就選牌"
        time.sleep(0.8)
        touch("touch", "-x", round(x)+offset, "-y", boundary+2, "--up")

    for offset, inside in ((0, 2), (8, 2), (0, 6), (8, 6)):
        edge_press("hand0", "hand1", offset, inside)
        assert state["selected"] == "hand0" and not state["discarded"], f"牌縫微移漏選或誤打，沿牌縫移動 {offset*2} 點，起點在內側 {inside} 點"
        tap("deselect")
    edge_press("tip", "sort", 8, 6)
    assert state["controls"]["tip"][-1] == "代打", "提示鍵邊緣慢按失敗"
    tap("tip")
    assert state["controls"]["tip"][-1] == "提示關", "關閉代打失敗"
    assert state["controls"]["sort"][-1] == "理牌・萬", "誤觸理牌"
    slide("hand0")
    assert state["selected"] == "hand0", "關閉提示時慢按失敗"
    tap("deselect")
    tap("tip")
    tap("tip")
    assert state["controls"]["tip"][-1] == "教學"
    slide("hand0")
    assert state["selected"] == "hand0", "慢按選牌失敗"
    slide("sort")
    assert not state["selected"] and state["controls"]["sort"][-1] == "理牌・筒", "慢按理牌失敗"
    x, y = map(round, state["controls"]["hand16"][:2])
    for count in (0, 1):
        touch("touch", "-x", x, "-y", y, "--down", event="pointerdown")
        assert state["discarded"] == count and not state["selected"], "按下時機錯誤"
        if not count:
            time.sleep(1.5)
        touch("touch", "-x", x, "-y", y, "--up")
        assert state["selected"] == ("" if count else "hand16") and state["discarded"] == count, "放開時機錯誤"
        if not count:
            time.sleep(3.5)
    print("故事模式" if story else "標準模式", "教學、牌縫微移、跨牌取消、慢按選牌與理牌、第二次按下只打一張通過")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--html", default="build/mahjong/全民打麻將.html")
    parser.add_argument("--device", default="iPhone-16")
    parser.add_argument("--runtime", default="18-3")
    parser.add_argument("--story", action="store_true")
    parser.add_argument("--autoplay", action="store_true", help="核對代打詳解時間、建議與實際出牌")
    args = parser.parse_args()
    axe = shutil.which(os.environ.get("AXE_BIN", "axe"))
    if not axe:
        parser.error("請安裝 AXe 或指定 AXE_BIN")
    with tempfile.TemporaryDirectory() as tmp:
        app = Path(tmp) / "Probe.app"
        build(app, args.html)
        device = sim("create", "Mahjong Touch", "com.apple.CoreSimulator.SimDeviceType." + args.device,
                     "com.apple.CoreSimulator.SimRuntime.iOS-" + args.runtime)
        try:
            sim("bootstatus", device, "-b")
            sim("install", device, app)
            sim("launch", device, BUNDLE)
            play(axe, device, args.story, args.autoplay)
        finally:
            subprocess.run(["xcrun", "simctl", "shutdown", device], check=False)
            sim("delete", device)


if __name__ == "__main__":
    main()
