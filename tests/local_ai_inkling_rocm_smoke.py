"""以本機小型封包驗證程式草稿的 ROCm 安裝與開關。"""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


class RocmDraftTest(unittest.TestCase):
    def test_install_and_switch(self):
        source = Path(__file__).resolve().parents[1] / "linux/installer/local-ai-inkling-rocm"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "engine.tar"
            executable = root / "llama-b12977/llama-server"
            executable.parent.mkdir()
            executable.write_text("#!/bin/sh\nexit 0\n")
            executable.chmod(0o755)
            subprocess.run(["tar", "-cf", archive, "-C", root, executable.parent.name], check=True)
            script = source.read_text().replace("/opt/agenticos/local-ai", str(root))
            script = re.sub(r"[a-f0-9]{64}  ", hashlib.sha256(archive.read_bytes()).hexdigest() + "  ", script)
            script = script.replace("$(id -u)", "0").replace("flock -x 9", ":")
            script = script.replace("-c /dev/kfd", "-c /dev/null").replace("bsdtar ", "tar ")
            script = script.replace("/usr/local/sbin/agenticos-inkling-draft active",
                                    'test -f "$dir/inkling-code" && echo "$dir/dspark-Inkling-2-Mini-Q8_0.gguf"')
            script = script.replace("54fc691ee5e371fdf1db885e3f05cca3be141385f7c6984b982f86b5dc6de404",
                                    hashlib.sha256(b"compact").hexdigest())
            script = script.replace('chown llama-server "$work/output.gguf"', ':')
            script = re.sub(r'^    su -s .*llama-quantize.*$', '    printf compact > "$work/output.gguf"',
                            script, flags=re.M)
            script = re.sub(r"su -s .*?--list-devices'", 'echo "  ROCm0: $GPU (32768 MiB, 32000 MiB free)"', script)
            if os.uname().sysname == "Darwin":
                script = script.replace("sha256sum", "shasum -a 256")
            tool = root / "tool"
            tool.write_text(script)
            store = root / "drafts"

            def check(*args, ok=True, gpu="AMD Radeon 8060S Graphics"):
                result = subprocess.run(["sh", tool, *args], text=True, capture_output=True,
                                        env=dict(os.environ, GPU=gpu))
                self.assertEqual(result.returncode == 0, ok, result.stderr)
                return result.stdout.strip()

            self.assertEqual(check("status"), "尚未安裝")
            check("install", archive, ok=False)
            (root / "image/current/radeon/usr/lib/x86_64-linux-gnu").mkdir(parents=True)
            (root / "image/rocm-571e42f-10.1.0/sdk/_rocm_sdk_libraries/lib").mkdir(parents=True)
            lib = root / "strata-models/inkling-2-mini/lib"
            lib.mkdir(parents=True)
            (lib / "ld-linux-x86-64.so.2").symlink_to(executable)
            check("install", tool, ok=False)
            self.assertFalse((store / "rocm-b12977").exists())
            self.assertEqual(list(store.glob(".install.*")), [])
            check("install", archive)
            check("install", archive)
            self.assertEqual(check("status"), "off")
            check("on", ok=False)
            (store / "inkling-code").touch()
            check("on", gpu="其他裝置", ok=False)
            self.assertEqual(check("status"), "off")
            check("on")
            self.assertEqual(check("status"), "on")
            check("compact-path", ok=False)
            check("compact")
            compact = Path(check("compact-path"))
            self.assertEqual(compact.read_bytes(), b"compact")
            compact.write_bytes(b"invalid")
            check("compact-path", ok=False)
            check("compact")
            self.assertEqual(Path(check("compact-path")), compact)
            self.assertFalse(list(store.glob(".compact.*")))
            check("off")
            self.assertEqual(check("status"), "off")
            self.assertTrue((store / "inkling-code").exists())


if __name__ == "__main__":
    unittest.main()
