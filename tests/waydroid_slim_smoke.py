#!/usr/bin/env python3
"""驗證 Waydroid 精簡規則。傳入建置目錄時一併檢查三套實際映像。"""

import csv
import re
import runpy
import sys
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

mod = runpy.run_path(str(Path(__file__).resolve().parents[1] / "scripts/android/build-waydroid-slim.py"))
run, select = mod["run"], mod["select"]
artifacts = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None


class Policy(unittest.TestCase):
    def setUp(self):
        self.apps = {f"/system/app/item{i}/base.apk": name for i, name in enumerate(mod["PROTECTED"])}
        self.music = "/system/product/priv-app/Eleven/Eleven.apk"
        self.search = "/system/product/priv-app/Velvet/Velvet.apk"
        self.overlay = "/system/product/overlay/GmsConfigOverlayGSA.apk"
        self.apps.update({self.music: "org.lineageos.eleven",
                          self.search: "com.google.android.googlequicksearchbox",
                          self.overlay: "com.google.android.overlay.gmsconfig.gsa"})
        self.oat = "/system/product/priv-app/Eleven/oat/arm64/Eleven.odex"
        self.neighbour = "/system/product/priv-app/ElevenPlus/base.apk"
        self.nodes = dict.fromkeys([*self.apps, self.oat, self.neighbour])

    def test_scope_and_keep(self):
        kept, removed = select(self.nodes, self.apps, set())
        self.assertEqual(set(removed), {self.music, self.search, self.overlay, self.oat})
        self.assertIn(self.neighbour, kept)
        kept, removed = select(self.nodes, self.apps, {"搜尋與助理"})
        self.assertIn(self.overlay, kept)
        self.assertIn(self.search, kept)
        self.assertEqual(set(removed), {self.music, self.oat})

    def test_refuse_shared_directory(self):
        child = self.music.replace("Eleven.apk", "m/another.apk")
        self.apps[child] = "com.example.another"
        with self.assertRaisesRegex(ValueError, "另含 APK"):
            select({**self.nodes, child: None}, self.apps, set())

    def test_refuse_missing_core_or_unknown_group(self):
        with self.assertRaisesRegex(ValueError, "未知"):
            select(self.nodes, self.apps, {"unknown"})
        apps = {p: n for p, n in self.apps.items() if n != "com.google.android.gms"}
        with self.assertRaisesRegex(ValueError, "必要元件"):
            select(self.nodes, apps, set())


    def test_no_camera_in_shared_config(self):
        clean = mod["camera_config"]
        manifest = '<manifest>\n    <hal><name>android.hardware.camera.provider</name></hal>\n' \
                   '    <hal><name>android.hardware.audio</name></hal>\n</manifest>'
        new = clean("/etc/vintf/manifest.xml", manifest)
        self.assertNotIn("camera", new)
        self.assertIn("android.hardware.audio", new)
        rc = "service vendor.camera-provider-2-4 /vendor/bin/hw/android.hardware.camera.provider@2.4-service\n" \
             "    user cameraserver\n\non boot\n    start netd\n"
        new = clean("/system/etc/init/init.waydroid.rc", rc)
        self.assertNotIn("camera", new)
        self.assertIn("start netd", new)

    def test_aosp_webview(self):
        apps = {p: n for p, n in self.apps.items() if n not in mod["GOOGLE_WEBVIEW"]}
        select(self.nodes, apps, set())
        apps = {p: n for p, n in apps.items() if n != "com.android.webview"}
        with self.assertRaisesRegex(ValueError, "WebView"):
            select(self.nodes, apps, set())


@unittest.skipUnless(artifacts, "未指定實際映像")
class Images(unittest.TestCase):
    def test_pairs(self):
        for arch, abi in [("arm64", "arm64-v8a,armeabi-v7a,armeabi"), ("arm64_only", "arm64-v8a"),
                          ("x86_64", "x86_64,x86")]:
            with self.subTest(arch=arch):
                folder = artifacts / arch
                for line in (folder / "SHA256SUMS").read_text().splitlines():
                    sha, name = line.split("  ")
                    self.assertEqual(mod["digest"](folder / name), sha)
                for part in ("system", "vendor"):
                    img = folder / f"{part}.img"
                    run("e2fsck", "-fn", img)
                    prop = "/system/build.prop" if part == "system" else "/build.prop"
                    values = run("debugfs", "-R", f"cat {prop}", img).splitlines()
                    self.assertIn(f"ro.product.{part}.device=waydroid_{arch}", values)
                    self.assertIn(f"ro.{part}.product.cpu.abilist={abi}", values)
                    tree = run("7zz", "l", "-slt", img)
                    files = {"/" + p for p in re.findall(r"^Path = (.+)$", tree, re.M)}
                    self.assertFalse(any(mod["CAMERA_FILES"].fullmatch(p) for p in files))
                    if part == "vendor":
                        self.assertFalse(any(mod["CAMERA_LIBS"].fullmatch(p) for p in files))
                        for path in ("/etc/vintf/manifest.xml", "/etc/permissions/handheld_core_hardware.xml"):
                            doc = ET.fromstring(run("debugfs", "-R", f"cat {path}", img))
                            self.assertFalse(any(node.get("name", "").startswith("android.hardware.camera")
                                                 for node in doc.iter("feature")))
                            self.assertFalse(any(node.text == "android.hardware.camera.provider"
                                                 for node in doc.iter("name")))
                    else:
                        contents = tree
                        for path in files:
                            if path.endswith("/init.waydroid.rc") or re.search(r"/init\.zygote[^/]*\.rc$", path):
                                rc = run("debugfs", "-R", f"cat {path}", img)
                                self.assertNotRegex(rc, r"camera-provider|restart cameraserver")
                paths = {"/" + p for p in re.findall(r"^Path = (.+\.apk)$", contents, re.M)}
                with (folder / "packages.tsv").open(encoding="utf-8") as stream:
                    rows = list(csv.DictReader(stream, delimiter="\t"))
                self.assertEqual(paths, {r["原始位置"] for r in rows if r["處理"] == "保留"})
                names = {r["套件名稱"] for r in rows if r["原始位置"] in paths}
                self.assertTrue(mod["CORE"] <= names)
                self.assertTrue("com.android.webview" in names or mod["GOOGLE_WEBVIEW"] <= names)
                self.assertNotIn("com.android.cameraextensions", names)
                self.assertNotIn("org.lineageos.aperture", names)
                self.assertNotIn("com.google.android.apps.googlecamera.fishfood", names)
                self.assertNotIn("com.google.android.googlequicksearchbox", names)
                self.assertNotIn("com.google.android.apps.messaging", names)


if __name__ == "__main__":
    unittest.main()
