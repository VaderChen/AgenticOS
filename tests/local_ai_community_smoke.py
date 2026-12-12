"""本機合成 GGUF，驗證標頭重建與拒絕損壞檔的行為。"""
from pathlib import Path
import runpy
import struct
import tempfile
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1] / "linux/installer"
module = runpy.run_path(str(root / "local-ai-strata-check.py"))


def string(value):
    return struct.pack("<Q", len(value)) + value


def sample(template=b"trusted", vocab=b"token", offset=0, weight=b"A"):
    values = [(b"general.architecture", b"test"), (b"tokenizer.chat_template", template),
              (b"tokenizer.ggml.tokens", vocab)]
    header = struct.pack("<4sIQQ", b"GGUF", 3, 1, len(values))
    for key, value in values:
        header += string(key) + struct.pack("<I", 8) + string(value)
    header += string(b"test.weight") + struct.pack("<IQIQ", 1, 8, 0, offset)
    return header + bytes(-len(header) % 32) + weight * 32


class TestCommunity(unittest.TestCase):
    def test_header(self):
        with tempfile.TemporaryDirectory() as d:
            stock, candidate, output = (Path(d) / k for k in ("stock", "candidate", "out"))
            stock.write_bytes(sample())
            candidate.write_bytes(sample(b"untrusted" * 100, weight=b"B"))
            def copy(dst, src, pos, n):
                import os
                return os.write(dst, os.pread(src, n, pos))
            with patch("os.sendfile", copy):
                module["compare"](stock, candidate, output)
            self.assertEqual(output.read_bytes(), sample(weight=b"B"))
            for invalid in (sample(offset=1), sample(vocab=b"other"), sample()[:-1],
                            sample() + bytes(32), b"PK\x03\x04", b"GGUF" + bytes(64)):
                candidate.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    module["compare"](stock, candidate)

    def test_registry(self):
        entries = (root / "local-ai-strata-models.txt").read_text().splitlines()
        self.assertEqual(len(entries), 4)
        for entry in entries:
            name, repo, revision, filename, size, digest = entry.split()
            self.assertIn(name, ("inkling", "qwen4", "image", "z-image"))
            self.assertRegex(repo, r"^[\w.-]+/[\w.-]+$")
            self.assertRegex(revision, "^[a-f0-9]{40}$")
            self.assertRegex(digest, "^[a-f0-9]{64}$")
            self.assertTrue(filename.endswith(".gguf"))
            self.assertGreater(int(size), 0)


if __name__ == "__main__":
    unittest.main()
