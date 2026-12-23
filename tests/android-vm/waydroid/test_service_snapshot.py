"""檢查服務取樣能區分重新啟動的程序，拒收不完整記錄。"""
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    'snapshot', Path(__file__).parent/'hardware/service-snapshot.py')
snapshot = importlib.util.module_from_spec(spec)
spec.loader.exec_module(snapshot)


def sample(t, start, ticks):
    return f"""AOS_SAMPLE {t}
AOS_STATE [init.svc.media]: [running]
AOS_TASK 73 {start} {ticks} 200 300 120 mediaserver
AOS_SERVICE app/.Service
AOS_SAMPLE_END
"""


class Services(unittest.TestCase):
    def test_deltas(self):
        for birth, expected in [(4, 3), (17, None)]:
            first, second = snapshot.report(sample(10,4,20)+sample(60,birth,23))
            self.assertEqual(second['states'],{'media':'running'})
            self.assertEqual(second['services'], ['app/.Service'])
            self.assertIsNone(first['tasks'][0]['delta_ticks'])
            self.assertEqual(second['tasks'][0]['delta_ticks'], expected)
            self.assertEqual(second['tasks'][0]['pss_kib'],200)

    def test_incomplete(self):
        for extra in ('', sample(10,1,5), sample(20,1,3).replace('AOS_TASK','other')):
            with self.assertRaises(ValueError):
                snapshot.report(sample(10,1,2)+extra)
