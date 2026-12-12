"""驗證 Strata 的 Qwen4 快取配置，不啟動推論服務。"""
import json
import runpy
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[1] / "linux/installer/local-ai-strata-model.py"


class StrataProfile(unittest.TestCase):
    def configure(self, backend, settings, ink=False, context=65536, full=False, windows=None):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            script = root / "model.py"
            script.write_bytes(SOURCE.read_bytes())
            model_id = "inkling-2-mini" if ink else "qwen4-35b-a3b"
            if ink:
                (root / "polystrata").mkdir()
            (root / "profile").write_text(f"{model_id} {backend}\n")
            (root / "model-00002-of-00002.gguf").touch()
            configure = runpy.run_path(str(script))["configure"]
            config = {}

            def capture(path, text, **kwargs):
                self.assertEqual(str(path), "server.json")
                config.update(json.loads(text))

            def station(allowed, context=None):
                if context is not None:
                    self.assertEqual(allowed, {"mtp_draft_tokens"})
                    return (windows or {}).get(context, {})
                self.assertTrue(set(settings) <= allowed)
                return settings

            with patch.dict("os.environ", AGENTICOS_STRATA_CONTEXT=str(context)), \
                    patch.dict(configure.__globals__, station_settings=station, selected=lambda _: None), \
                    patch.object(Path, "write_text", capture):
                configure(str(root / "model-00001-of-00002.gguf"), "Qwen4", backend.upper() + "0")
            return config if ink or full else config["args"]

    def test_qwen_spec_window(self):
        for backend in ("cuda", "hip"):
            for value in (2, 3, 8):
                config = self.configure(backend, {"mtp_draft_tokens": value}, full=True)
                self.assertEqual(config["qwen4_mtp_spec"], value)
            for value in (1, 0, -1, 9, "2", True, 2.5, None):
                with self.subTest(backend=backend, value=value), self.assertRaisesRegex(SystemExit, "2 到 8"):
                    self.configure(backend, {"mtp_draft_tokens": value})

    def test_context_draft(self):
        for backend in ("cuda", "hip"):
            for size, expected in [(8192, 4), (16384, 3), (65536, 4)]:
                config = self.configure(backend, {"mtp_draft_tokens": 4}, context=size, full=True,
                                        windows={16384: {"mtp_draft_tokens": 3}})
                self.assertEqual(config["qwen4_mtp_spec"], expected)
            with self.assertRaisesRegex(SystemExit, "2 到 8"):
                self.configure(backend, {}, context=16384, windows={16384: {"mtp_draft_tokens": 1}})

    def test_inkling_budget(self):
        self.assertEqual(self.configure("cuda", {}, True)["reasoning_budget_tokens"], 256)
        self.assertNotIn("reasoning_budget_tokens", self.configure("cuda", {"reasoning_budget_tokens": 0}, True))
        for value in (-1, "0", False, None):
            with self.assertRaises(SystemExit):
                self.configure("cuda", {"reasoning_budget_tokens": value}, True)

    def test_short_context_isolation(self):
        settings = {"kv": "q4_0", "short_context": {"kv": "fp16", "reasoning_budget_tokens": 0}}
        for size in (4096, 8192, 16384, 524288):
            profile = self.configure("cuda", settings, True, size)
            args = profile["args"]
            self.assertEqual(args[args.index("--kv") + 1], "fp16" if size == 8192 else "q4_0")
            self.assertEqual(profile.get("reasoning_budget_tokens"), None if size == 8192 else 256)
        for invalid in (True, {"kv": "bad"}, {"chunk": 8}, {"reasoning_budget_tokens": False}):
            with self.assertRaises(SystemExit):
                self.configure("cuda", {"short_context": invalid}, True)

    def test_default_and_override(self):
        for backend, options, expected in [("hip", {}, "512"), ("cuda", {}, "512"), ("cuda", {"prompt_cache_root": 0}, "0"),
                                           ("hip", {"prompt_cache_root": 2048}, "2048")]:
            args = self.configure(backend, options)
            self.assertEqual(args.count("--prompt-cache-root"), 1)
            self.assertEqual(args[args.index("--prompt-cache-root") + 1], expected)

    def test_invalid(self):
        for value in (False, -1, "512", 0.1, None):
            with self.subTest(value=value), self.assertRaises(SystemExit):
                self.configure("cuda", {"prompt_cache_root": value})


if __name__ == "__main__":
    unittest.main()
