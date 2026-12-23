#!/usr/bin/env python3
"""驗證本機提供的原版套件、Play 服務生命週期與跨套件 Binder。全程離線。"""
import argparse
import json
import os
from pathlib import Path
import re
import select
import socket
import struct
import time
import subprocess
import tempfile
import zlib

# 本機測試樣本經 Android SDK 驗證的舊版與輪替後簽章。僅用於測試前檢查。
CERTIFICATES = {
    "f0fd6c5b410f25cb25c3b53346c8972fae30f8ee7411df910480ad6b2d60db83",
    "7ce83c1b71f3d572fed04c8d40c5cb10ff75e6d87d9df6fbd53f0468c2905053",
}


def desktop(cli, tools, maps, gms, vending, temp, seconds):
    """使用檢視器的雙向連線。讓程式自行排程，接收每幀像素並確認通道可以正常關閉。"""
    client, child = socket.socketpair()
    args = [cli, "--android-worker", maps, "--portrait", "--verify-sdk", tools,
            "--with-apk", vending, "--with-code-apk", gms, "--stream-pcm"]
    with client, child, subprocess.Popen(args, cwd=temp, stdin=child) as proc:
        child.close()
        client.settimeout(120)

        def receive(size):
            data = bytearray()
            while len(data) < size:
                chunk = client.recv(size - len(data))
                assert chunk, "桌面工作階段提前結束"
                data.extend(chunk)
            return data

        def header():
            return struct.unpack("<5I", receive(20))

        try:
            assert header() == (1, 0, 0, 540, 960)
            count, hashes = 0, set()
            start = None
            while True:
                if start is not None and time.monotonic() - start >= seconds:
                    break
                if start is not None and not select.select([client], [], [], 0.25)[0]:
                    assert proc.poll() is None, "桌面工作階段中斷"
                    continue
                packet = header()
                if packet == (8, 48000, 2, 480, 2):
                    receive(1920)
                    continue
                if packet[0] == 7:
                    proc.wait(timeout=10)
                    raise AssertionError(f"桌面通道在第 {count} 幀後回報錯誤 {packet}")
                assert packet == (2, 0, 0, 540, 960), packet
                hashes.add(zlib.crc32(receive(540 * 960 * 4)))
                assert header() == (4, 0, 0, 0, 0)
                count += 1
                if start is None:
                    start = time.monotonic()
            assert count >= 2 and len(hashes) >= 2, "桌面沒有更新畫面"
            client.close()
            assert proc.wait(timeout=20) == 0, "桌面未正常結束"
            print("桌面連續收圖通過", seconds, "秒", count, "幀", len(hashes), "種畫面", flush=True)
        finally:
            if proc.poll() is None:
                proc.kill()


def check(cli, sdk, tools, gms, vending, maps, temp):
    def run(*args):
        result = subprocess.run(args, capture_output=True, cwd=temp, timeout=150)
        if result.returncode:
            raise RuntimeError(f"{args[0]} 執行失敗\n" + result.stderr.decode(errors="replace")[-1800:])
        return result.stdout.decode()

    def verify(apk, package):
        cert = run(tools / "apksigner", "verify", "--print-certs", apk)
        keys = set(re.findall(r"^Signer .* certificate SHA-256 digest: (\w+)$", cert, re.M))
        if not keys or not keys.issubset(CERTIFICATES):
            raise ValueError(f"測試套件的簽署憑證不符 {package}")
        ident = run(tools / "aapt2", "dump", "packagename", apk).strip()
        if ident != package:
            raise ValueError(f"套件識別碼不符 {package}")
        print("套件與簽章通過", ident, flush=True)

    verify(vending, "com.android.vending")
    verify(gms, "com.google.android.gms")
    if maps:
        verify(maps, "com.google.android.apps.maps")

    def launch(apk, *opts):
        flags = ("--application-only",) if apk == gms else ("--portrait",)
        report = json.loads(run(cli, "--android", "--direct", apk, *flags, "--verify-sdk", tools,
                                "--with-apk", vending, *opts, "--json"))
        assert report["executed"] and report["engine"] == "direct"
        assert not report["https"]["enabled"] and report["https"]["attempted"] == 0
        assert {"com.android.vending", "com.google.android.gms"} <= set(report["verified_packages"])
        return report

    app = launch(gms)
    assert app["application_only"] and app["manifest"]["package"] == "com.google.android.gms"
    print("Play 服務初始化通過", app["initialized_classes"], app["loaded_libraries"], flush=True)
    java = Path(os.environ["JAVA_HOME"]) / "bin" if "JAVA_HOME" in os.environ else Path(".")
    fixture = Path(__file__).resolve().with_name("android_google")
    platform = sdk / "platforms/android-36/android.jar"
    run(java / "javac", "--release", "8", "-encoding", "UTF-8", "-cp", platform, "-d", ".",
        fixture / "Main.java")
    run(tools / "d8", "--min-api", "28", "--lib", platform, "--output", ".",
        *sorted(temp.rglob("*.class")))
    run(tools / "aapt", "package", "-f", "-M", fixture / "AndroidManifest.xml", "-I", platform,
        "-F", "unsigned.apk")
    run(tools / "aapt", "add", "unsigned.apk", "classes.dex")
    run(java / "keytool", "-genkeypair", "-alias", "test", "-keystore", "test.p12", "-storetype",
        "PKCS12", "-storepass", "fixture-only", "-keyalg", "RSA", "-keysize", "2048",
        "-validity", "2", "-dname", "CN=Temporary Binder Test")
    run(tools / "apksigner", "sign", "--ks", "test.p12", "--ks-pass", "pass:fixture-only",
        "--out", "client.apk", "unsigned.apk")
    opts = ("--with-code-apk", gms, "--next-frame", "--next-frame")
    client = launch(temp / "client.apk", *opts)
    assert client["remote_binder"]["bindings"] >= 1 and client["remote_binder"]["sent"] >= 1, "未完成遠端繫結或交易"
    broker = "com.google.android.gms.common.internal.IGmsServiceBroker"
    assert any(view["text"] == broker for view in client["frames"][-1]["views"]), "服務未完成交易"
    print("定位服務繫結、Binder 介面查詢及解綁通過", broker, flush=True)

    if maps:
        activity = launch(maps, *opts, "--wait-ms", "6000")
        stats = activity["remote_binder"]
        assert stats["bindings"] and stats["sent"] and stats["received"], "地圖未完成跨套件雙向通訊"
        assert activity["waited_frames"] > 0, "未執行延遲工作"
        assert activity["manifest"]["package"] == "com.google.android.apps.maps"
        assert not activity["finished"] and len(activity["frames"]) == 3
        frame = activity["frames"][-1]
        pixels = activity["width"] * activity["height"]
        flat = zlib.crc32(bytes([*frame["center"], 255]) * pixels)
        assert frame["rgba_crc32"] not in (flat, zlib.crc32(bytes(pixels * 4))), "地圖仍為單色畫面"
        assert any(v["bounds"][2] > 0 and v["bounds"][3] > 0 and
                   (v["clickable"] or v["text"] or v["hint"]) for v in frame["views"]), "沒有可見的文字或控制項"
        print("地圖啟動", activity["locale"], stats, [f["rgba_crc32"] for f in activity["frames"]], flush=True)
        # 以直式 540 × 960 的實際控制項為準。等待可見的文字欄位，避免用固定秒數猜測焦點。
        interaction = launch(maps, "--with-code-apk", gms, "--tap", "230", "47",
                             "--wait-view", "editor", "--tap", "179", "32",
                             "--text", "台北", "--back", "--next-frame", "--next-frame")
        frames = interaction["frames"]
        assert not interaction["finished"] and len(frames)==7
        assert any(v["editor"] and v["focused"] and v["text"]=="台北" for v in frames[3]["views"]), "未收到鍵盤輸入"
        assert frames[3]["rgba_crc32"] != frames[1]["rgba_crc32"], "輸入時畫面未變動"
        assert not any(v["editor"] and v["focused"] for v in frames[-1]["views"]), "返回後仍在編輯"
        assert any(v["hint"] and not v["editor"] for v in frames[-1]["views"]), "未返回搜尋提示"
        print("地圖搜尋框輸入及返回通過", interaction["remote_binder"], flush=True)
        if any("eglGetDisplay failed" in item for r in (activity,interaction) for item in r["diagnostics"]):
            print("地圖繪圖執行緒無法取得 EGL，這次未驗證圖磚。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--gms", required=True, type=Path)
    parser.add_argument("--vending", required=True, type=Path)
    parser.add_argument("--maps", type=Path)
    parser.add_argument("--desktop-seconds", type=int, default=0, help="額外檢查地圖桌面畫面通道的秒數")
    parser.add_argument("--sdk", type=Path, default=os.environ.get("ANDROID_HOME", Path.home() / "Library/Android/sdk"))
    parser.add_argument("--build-tools", default="36.0.0")
    args = parser.parse_args()
    if args.desktop_seconds and (not args.maps or not 1 <= args.desktop_seconds <= 120):
        parser.error("桌面測試需要 --maps 與 1 至 120 秒的測試長度")
    with tempfile.TemporaryDirectory() as root:
        sdk = args.sdk.resolve()
        check(args.cli.resolve(), sdk, sdk / "build-tools" / args.build_tools, args.gms.resolve(),
              args.vending.resolve(), args.maps.resolve() if args.maps else None, Path(root))
        if args.desktop_seconds:
            desktop(args.cli.resolve(), sdk / "build-tools" / args.build_tools, args.maps.resolve(),
                    args.gms.resolve(), args.vending.resolve(), Path(root), args.desktop_seconds)
