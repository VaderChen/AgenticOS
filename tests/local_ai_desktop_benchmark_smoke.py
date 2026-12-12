"""核對固定桌面題本、配對限制與串流資料處理。"""
import csv
import json
import runpy
import tempfile
import time
import unittest
from unittest.mock import patch
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
bench = runpy.run_path(str(ROOT / "scripts/benchmark-local-desktop.py"))


class DesktopBenchmark(unittest.TestCase):
    def test_reference(self):
        data = ROOT / "docs/local-ai/2026-12-12/matched-desktop.csv"
        with data.open(encoding="utf-8-sig") as source:
            rows = list(csv.DictReader(source))
        self.assertEqual(len(rows), 50)
        for row in rows:
            name = next(model for model in bench["MODELS"] if row["模型檔"].startswith(model))
            question = bench["FIXTURE"]["questions"][int(row["題號"])]
            body = bench["payload"](name, question)
            self.assertEqual(bench["digest"](json.dumps(body, sort_keys=True)), row["請求SHA256"])
            self.assertEqual(body["reasoning"]["effort"], row["思考模式"])
        samples = [[row[k] for k in bench["HEADER"]] for row in rows[5:10]]
        self.assertEqual(len(bench["pair_rows"](rows[:5], samples)), 10)
        samples[0][bench["HEADER"].index("思考模式")] = "low"
        with self.assertRaisesRegex(ValueError, "思考模式"):
            bench["pair_rows"](rows[:5], samples)

    def test_baseline(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "base.csv"
            with path.open("w", newline="") as f:
                writer = csv.DictWriter(f, fieldnames=bench["HEADER"])
                writer.writeheader()
                for i in range(1, 6):
                    writer.writerow({"平台": "amd", "設定": "a-base", "題號": i})
            self.assertEqual(len(bench["load_baseline"](path, "amd", "a-opt")), 5)
            for platform, profile in [("nv", "a-opt"), ("amd", "b-opt"), ("amd", "a-base")]:
                with self.assertRaises(ValueError):
                    bench["load_baseline"](path, platform, profile)

    def test_tool(self):
        tool = {"type": "function_call", "name": "system__ls", "arguments": '{"path":"/"}'}
        self.assertTrue(bench["check"](6, "", [tool]))
        for bad in ([], [tool, tool], [dict(tool, arguments="{}")], [dict(tool, arguments="bad")]):
            self.assertFalse(bench["check"](6, "", bad))

    def test_stream(self):
        events = [{"type": "response.reasoning_text.delta", "delta": "hidden"},
                  {"type": "response.output_text.delta", "delta": "4"},
                  {"type": "response.completed", "response": {"status": "completed",
                                                             "timings": {"predicted_n": 2}}}]
        stream = [b"data: " + json.dumps(e).encode() for e in events]
        row = bench["read_stream"](stream, time.monotonic(), 0)
        self.assertTrue(row["ok"] and row["reasoning"])
        self.assertNotIn("hidden", str(row))
        with patch("time.monotonic", side_effect=[10, 10.25, 10.5, 11]):
            timed = bench["read_stream"]([stream[0], *stream], 10, 0)
        timed.update(profile="run-base", mode="medium", request="sample")
        self.assertEqual(bench["phase_row"]("amd", timed)[5:], [0, .25, .25, .5, 1])
        with self.assertRaises(ValueError):
            bench["phase_row"]("amd", dict(timed, last_thought=2))
        silent = dict(timed, begin_thought=None, last_thought=None, first=None)
        self.assertEqual(bench["phase_row"]("amd", silent)[5:], ["", "", "", "", 1])
        for bad in (stream[1:], stream[:-1], stream[:1] + stream[2:]):
            with self.assertRaises(ValueError):
                bench["read_stream"](bad, time.monotonic(), 0)


if __name__ == "__main__":
    unittest.main()
