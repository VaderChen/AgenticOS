"""確認同一輪只計入目標程序樹，子程序消失的取樣必須略過。"""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('measure', Path(__file__).with_name('measure.py'))
measure = importlib.util.module_from_spec(spec)
spec.loader.exec_module(measure)


class Physical(unittest.TestCase):
    def test_window(self):
        trace = [(0, {'worker': [512, 2]}),
                 (20, {'qemu': [120, 1], 'aos-gles': [80, 1]}),
                 (21, {'qemu': [180, 2], 'aos-gles': [90, 1.5]}),
                 (22, {'qemu': [190, 3]}), (30, {})]
        self.assertEqual(measure.running_window(trace, [(20, 100), (22, 120)]),
                         dict(seconds=2, samples=3, cpu_seconds=2.5, cpu_percent=125,
                              median_rss_KiB=200, footprint_samples=2, median_footprint_KiB=110))
        self.assertIsNone(measure.running_window(trace[:2], []))
        self.assertNotIn('median_footprint_KiB', measure.running_window(trace, []))

    def test_group(self):
        rows = """1 0 12 0:01.00 /init
10 1 10 0:01.00 /AgenticOS
11 10 15 0:02.00 /qemu
12 11 20 0:03.00 /aos-gles
13 11 25 0:04.00 /aos-gles
14 1 30 0:05.00 /qemu
"""
        for missing in (None, 12, 11):
            def read(pid, version, result):
                self.assertEqual(version, 2)
                result._obj.footprint = 1024 * pid
                return -1 if pid == missing else 0
            qemu, group = [], []
            with patch.object(measure.subprocess, 'check_output', return_value=rows), \
                    patch.object(measure, 'usage', read):
                trace = measure.sample(10, qemu, group)
            self.assertEqual(trace['aos-gles'], [45, 7.0])
            self.assertEqual(qemu, [] if missing == 11 else [11])
            self.assertEqual(group, [] if missing else [46])


if __name__ == '__main__':
    unittest.main()
