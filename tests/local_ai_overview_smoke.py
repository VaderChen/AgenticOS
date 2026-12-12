"""核對首頁資料來源、題數及生圖配對。"""
import csv
import runpy
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "docs/local-ai/2026-12-12"
MODULE = runpy.run_path(str(ROOT / "scripts/summarize-local-generation.py"))
summarize = MODULE["summarize"]


class Overview(unittest.TestCase):
    def test_rebuild(self):
        with (DATA / "matched-overview.csv").open(encoding="utf-8-sig") as source:
            self.assertEqual(list(csv.reader(source)), [MODULE["HEADER"], *[list(map(str, r)) for r in summarize(DATA)]])
        rows = list(summarize(DATA))
        self.assertFalse(any(r[3] == "qfour" and r[4].startswith("gfxvalue") for r in rows))
        self.assertTrue(any(r[3:5] == ["nrepeat", "fp16"] for r in rows))
        for gpu in MODULE["DEVICES"].values():
            samples = [r for r in rows if r[0] == gpu]
            self.assertEqual(sum(r[3] == "首張" for r in samples), 6)
            self.assertEqual(sum(r[3] == "第二張" for r in samples), 6)
            self.assertEqual({(r[1], r[2]) for r in samples if r[5] == "tokens/秒"},
                             set(MODULE["MODELS"].values()))

    def test_reject_invalid_inputs(self):
        for filename, change in [
            ("matched-asym-summary.csv", lambda rows: rows[1].update(整題速度增益百分比="nan")),
            ("matched-asym.csv", lambda rows: rows[8].update(請求SHA256="different")),
            ("matched-asym.csv", lambda rows: rows[8].update(生成token每秒="0")),
            ("matched-phases.csv", lambda rows: rows[8].update(思考模式="off")),
            ("matched-phases.csv", lambda rows: rows[8].update(基準整題秒數="0")),
            ("matched-phases-summary.csv", lambda rows: rows[1].update(生成增益百分比="999")),
            ("matched-phases-summary.csv", lambda rows: rows[1].update(整題秒數="999")),
            ("matched-engine-summary.csv", lambda rows: rows[0].update(基本檢查通過="4")),
            ("matched-mix-summary.csv", lambda rows: rows[0].update(生成token每秒="nan")),
            ("matched-icache-summary.csv", lambda rows: rows.append(rows[0])),
            ("cuda-int8.csv", lambda rows: rows[0].update(整張秒數="99")),
            ("rocm-fast.csv", lambda rows: rows.pop(0)),
        ]:
            def read(path):
                data = MODULE["read"](path)
                if path.name == filename:
                    change(data)
                return data

            with self.subTest(source=filename), patch.dict(summarize.__globals__, read=read):
                with self.assertRaises(ValueError):
                    list(summarize(DATA))


if __name__ == "__main__":
    unittest.main()
