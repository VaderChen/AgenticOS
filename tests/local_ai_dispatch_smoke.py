"""檢查同輪比對、暖機排除與三成門檻。"""
import csv
import runpy
import tempfile
import unittest
from pathlib import Path

summarize = runpy.run_path(str(Path(__file__).resolve().parents[1] /
                              "scripts/summarize-local-dispatch.py"))["summarize"]


class DispatchTest(unittest.TestCase):
    def report(self, *extra):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sample.csv"
            with path.open("w", encoding="utf-8-sig", newline="") as stream:
                writer = csv.writer(stream)
                writer.writerow("平台 設定 題號 輸入token 生成token每秒 整題秒數 結束原因 答案SHA256 要求草稿 草稿token 接受token".split())
                writer.writerow(["amd", "a-base", 0, 1, 300, 1, "stop", "warm"])
                writer.writerow(["amd", "a-base", 1, 20, 10, 13, "stop", "x"])
                writer.writerows(extra)
            return list(summarize(path))

    def test_pair(self):
        result = self.report(["amd", "a-2", 1, 20, 13, 10, "stop", "y"])
        self.assertEqual(result[-1], ["amd", "a", "2", 1, 0, 13, 30, 10, 30, 1, 1])

    def test_matched_request(self):
        header = "平台 設定 題號 輸入token 生成token每秒 整題秒數 結束原因 答案SHA256".split()
        fields = "思考模式 思考預算 輸出上限 模型檔 模板SHA256 暖機提示SHA256 請求SHA256 思考串流".split()
        settings = ["medium", "預設", "2048", "a.gguf", "a" * 64, "d" * 64, "b" * 64, "是"]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "paired.csv"

            def pair(other, cross=False):
                with path.open("w", newline="", encoding="utf-8") as stream:
                    writer = csv.writer(stream)
                    writer.writerow(header + fields)
                    for variant, values in [("base", settings), ("opt", other)]:
                        site = "nv" if cross and variant == "opt" else "amd"
                        writer.writerow([site, "r-base" if cross else "r-" + variant, 1, 12, 10, 1, "stop", "x"] + values)
                return list(summarize(path))

            self.assertEqual(len(pair(settings)), 2)
            with self.assertRaisesRegex(ValueError, "思考模式"):
                pair(["high"] + settings[1:])
            with self.assertRaisesRegex(ValueError, "思考模式"):
                pair(["low"] + settings[1:], cross=True)
            for index, field in enumerate(fields):
                with self.subTest(field=field), self.assertRaisesRegex(ValueError, field):
                    pair(settings[:index] + ["c" * 64] + settings[index+1:])
            path.write_text(",".join(header) + "\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "缺少"):
                list(summarize(path, require_matched=True))

    def test_failed_answer(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "failed.csv"
            source = Path(__file__).resolve().parents[1] / "docs/local-ai/2026-12-12/matched-desktop.csv"
            with source.open(encoding="utf-8-sig") as stream:
                rows = list(csv.DictReader(stream))[:10]
            for field in ("False", ""):
                rows[6]["基本檢查通過"] = field
                with path.open("w", newline="") as stream:
                    writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
                    writer.writeheader()
                    writer.writerows(rows)
                with self.assertRaisesRegex(ValueError, "未通過基本檢查"):
                    list(summarize(path, require_matched=True))

    def test_draft(self):
        row = ["amd", "a-draft", 1, 20, 13, 10, "stop", "y", "是"]
        for counts in [[], [0, 0], [2, 3], [-1, 0]]:
            with self.subTest(counts=counts), self.assertRaisesRegex(ValueError, "草稿"):
                self.report(row + counts)
        self.assertEqual(len(self.report(row + [2, 0])), 2)

    def test_invalid(self):
        row = ["amd", "a-2", 1, 20, 13, 10, "stop", "y"]
        with self.assertRaises(ValueError):
            self.report(row, row)
        for i, value in enumerate(["nv", "b-2", 2, 21, "nan", 0, "length"]):
            with self.subTest(i=i), self.assertRaises(ValueError):
                self.report(row[:i] + [value] + row[i+1:])


if __name__ == "__main__":
    unittest.main()
