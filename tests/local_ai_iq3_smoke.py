"""以短檔案驗證 IQ3 工具的安裝、啟用、拒絕損壞檔案與關閉流程。"""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class PrecisionTest(unittest.TestCase):
    def test_toggle_and_corruption(self):
        source = Path(__file__).resolve().parents[1] / "linux/installer/local-ai-inkling-iq3"
        script = source.read_text()
        payload = b"GGUF-test"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = root / "precision"
            model = root / "weights"
            model.write_bytes(payload)
            # 只替換測試副本的安裝位置、測試摘要與平台工具。
            script = script.replace("/opt/agenticos/local-ai/precision", str(store))
            script = script.replace("bytes=11663310784", f"bytes={len(payload)}")
            digest = next(line for line in script.splitlines() if line.startswith("digest="))
            script = script.replace(digest, "digest=" + hashlib.sha256(payload).hexdigest())
            script = script.replace('$(id -u)', '0').replace("flock -x 9", ":")
            if os.uname().sysname == "Darwin":
                script = script.replace("stat -c %s", "stat -f %z").replace("sha256sum", "shasum -a 256")
            tool = root / "tool"
            tool.write_text(script)

            def check(*args, ok=True):
                result = subprocess.run(["sh", tool, *args], text=True, capture_output=True)
                self.assertEqual(result.returncode == 0, ok, result.stderr)
                return result.stdout

            check("on", ok=False)
            self.assertIn("尚未安裝", check("status"))
            check("install", model)
            self.assertIn("未啟用", check("status"))
            check("on")
            self.assertIn("已選用", check("status"))
            check("off")
            installed = next(store.glob("*.gguf"))
            installed.write_bytes(b"x" * len(payload))
            check("on", ok=False)
            self.assertFalse((store / "inkling-iq3").exists())
            check("install", installed, ok=False)
            self.assertEqual(list(store.glob(".iq3.*")), [])
            check("install", model)
            self.assertEqual(installed.read_bytes(), payload)


if __name__ == "__main__":
    unittest.main()
