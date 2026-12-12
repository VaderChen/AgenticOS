"""使用隔離目錄測試系統生成模型的切換與失敗復原，不連線或修改服務。"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1] / "linux/installer"


class Generation(unittest.TestCase):
    def test_switch(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            base = root / "base"
            data = root / "data"
            flags = root / "etc/strata-community"
            registry = (ROOT / "local-ai-strata-models.txt").read_text().splitlines()
            digests = {line.split()[0]: line.split()[-1] for line in registry}
            self.assertEqual(set(digests), {"inkling", "qwen4", "image", "z-image"})
            for name in ("image", "z-image"):
                slot = base / "image" / name
                slot.mkdir(parents=True)
                (slot / "images.json").write_text('{"llm":"encoder.gguf"}')
                (slot / "ready").touch()
                (slot / "run").touch(mode=0o755)
            current = base / "image/current"
            current.symlink_to(base / "image/image")
            data.mkdir()
            (data / "model-id").write_text("inkling-2-mini")
            flags.mkdir(parents=True)
            engines = root / "etc/engines"
            engines.mkdir()
            src = (ROOT / "local-ai-strata-community").read_text()
            for old, new in [("/opt/agenticos/local-ai", base), ("/var/lib/agenticos-local-ai", data),
                             ("/etc/agenticos-local-ai", root / "etc"), ("/usr/local/libexec", ROOT)]:
                src = src.replace(old, str(new))
            # macOS 沒有 flock 和 GNU mv -T，模擬相同的單程序原子替換。
            prelude = """id(){ echo 0; }
flock(){ :; }
rc_service(){ test "$2" = status; }
mv(){ case "$1" in -Tf) python3 -c 'import sys,os;os.replace(*sys.argv[1:])' "$2" "$3" ;; *) command mv "$@" ;; esac; }
"""
            script = root / "test.sh"
            script.write_text(prelude + src.replace("rc-service", "rc_service"))

            def run(name, action, expected=True):
                result = subprocess.run(["sh", str(script), name, action], capture_output=True)
                self.assertEqual(result.returncode == 0, expected, result.stderr)

            run("z-image", "on", False)
            self.assertEqual(current.resolve(), base / "image/image")
            for name, digest in digests.items():
                directory = base / "community" / name / digest
                directory.mkdir(parents=True)
                (directory / "ready").write_text(digest)
                run(name, "on")
                self.assertEqual((flags / name).read_text().strip(), digest)
                if name in ("image", "z-image"):
                    self.assertEqual(current.resolve(), base / "image" / name)
                run(name, "off")
                self.assertFalse((flags / name).exists())
            run("image", "off")
            (engines / "inkling-2-mini").write_text("strata")
            run("z-image", "on", False)
            self.assertEqual(current.resolve(), base / "image/image")
            self.assertFalse((flags / "z-image").exists())
            run("../bad", "on", False)


if __name__ == "__main__":
    unittest.main()
