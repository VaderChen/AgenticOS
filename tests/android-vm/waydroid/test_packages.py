"""離線驗證分包處理、結果分類和不完整的測試紀錄。"""
from pathlib import Path
import json
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import packages
import packages_report


class PackagesTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / "sample.xapk"

    def test_archive_names(self):
        with zipfile.ZipFile(self.source, "w") as z:
            z.writestr("../base.apk", b"base")
            z.writestr("nested/config.apk", b"split")
            z.writestr("manifest.json", b"{}")
        with tempfile.TemporaryDirectory(dir=self.root) as dest:
            parts = packages.unpack(self.source, Path(dest), "app01")
            self.assertEqual([p.read_bytes() for p in parts], [b"base", b"split"])
            self.assertTrue(all(p.parent == Path(dest) for p in parts))
            self.assertFalse((self.root / "base.apk").exists())

    def test_reject_mixed_splits(self):
        info = (("a.b", "100", "1.0"), ["signer"], [])
        for pkg, code, cert in (("a.c", "100", "signer"), ("a.b", "101", "signer"),
                                ("a.b", "100", "other")):
            other = ((pkg, code, ""), [cert], [])
            with patch.object(packages, "unpack", return_value=[1, 2]), \
                    patch.object(packages, "inspect", side_effect=[info, other]):
                with self.assertRaisesRegex(ValueError, "不一致"):
                    packages.stage(self.root, self.root, [self.source])

    def test_obb(self):
        with zipfile.ZipFile(self.source, "w") as z:
            z.writestr("base.apk", b"base")
            z.writestr("data.obb", b"data")
        with self.assertRaisesRegex(ValueError, "OBB"):
            packages.unpack(self.source, self.root, "app01")

    def test_status(self):
        record = dict(key="app01", package="a.b", code="22", count=1)
        (self.root / "packages.json").write_text(json.dumps([record]))
        data = ("BOOT=1 CPU=arm64-v8a\nService media.camera: not found\nCAMERA_DONE\n"
                "BEGIN=app01 PACKAGE=a.b\nINSTALLED=app01\npackage:/data/base.apk\n"
                "Status: ok\n  mCurrentFocus=Window{x u0 com.android.permissioncontroller/.Main}\n"
                "am_anr : [0,123,a.bc,0,service]\nEND=app01\n"
                "Service media.camera: not found\nCAMERA_RECHECK_DONE\nRUN_DONE\n"
                "reboot: Power down\nQEMU_EXIT=0\n")
        path = self.root / "console.log"
        for event, status in (("a.bc", "權限提示"), ("a.b", "崩潰或無回應"), ("a.b:sub", "崩潰或無回應")):
            path.write_text(data.replace("a.bc", event))
            packages_report.report(self.root)
            self.assertIn(status, (self.root / "report.tsv").read_text())
        path.write_text(data.replace("QEMU_EXIT=0", "QEMU_EXIT=1"))
        with self.assertRaisesRegex(ValueError, "QEMU_EXIT"):
            packages_report.report(self.root)


if __name__ == "__main__":
    unittest.main()
