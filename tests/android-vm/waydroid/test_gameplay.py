"""鎖定 Play 來源、前景程序和實際操作的取樣邊界。"""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('gameplay', Path(__file__).parent/'hardware/gameplay.py')
gameplay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gameplay)
analyze, responses = gameplay.analyze, gameplay.responses


class GameTrace(unittest.TestCase):
    def test_motion_includes_stalls(self):
        log = 'GAME_DRAG_BEGIN=1.0\nGAME_DRAG_BEGIN=4.0\n'
        sample = gameplay.motion(log,0,6,[1.1,1.2,2,3,5],[1,2],1)['motion']
        self.assertEqual(sample['frames'],[2,0])
        self.assertEqual(sample['fps'],1)
        self.assertEqual(sample['first_changed_ms'],[100,None])
        self.assertEqual(sample['after_first_max_gap_ms'],800)
        self.assertEqual(sample['largest_gap_ms'],1000)
        for count,seconds in [(1,1),(2,3.1),(2,-1)]:
            with self.assertRaises(ValueError):
                gameplay.motion(log,0,6,[],[1]*count,seconds)

    def test_game_gpu(self):
        init = 'AOS_GL renderer=ANGLE (Apple, ANGLE Metal Renderer) size=1x1 lane=gles es=2 pid=71 uid=10901\n'
        trace = ''.join(f'AOS_GPU t_ns={n*10**9} lane=gles pid=71 uid=10901 stream=123 '
                        f'size=1080x1920 draws={n*12} swaps={n*6} final=0\n' for n in range(5))
        def gpu(text):
            return gameplay.game_gpu(text,'71',1,3)
        self.assertEqual(gpu(init+trace),[dict(lane='gles',es=2,size='1080x1920',
            draws=24,swaps=12,seconds=2.0,swap_fps=6,coverage=1.0)])
        self.assertEqual(gpu((init+trace).replace('gles','ui2'))[0]['lane'],'ui2')
        self.assertEqual(gpu((init+trace).replace('gles','gles1'))[0]['lane'],'gles1')
        self.assertFalse(gpu(init+trace.replace('gles','gles2')))
        for bad in (init.replace('Metal','CPU')+trace,init+trace.replace('pid=71','pid=70'),
                    init+trace.replace('10901','10902'),init+trace.replace('gles','ui3'),
                    init+trace.replace('draws=36','draws=12')):
            self.assertFalse(gpu(bad))
        with self.assertRaises(ValueError):
            gpu(init+trace.replace('swaps=12','swaps=100'))

    def test_presentation(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/'app.log'
            log = ''.join(f'AOS_PANEL t_ns={t*10**9} published=180 presented={t*60} failures=0\n'
                          for t in range(4))
            path.write_text(log)
            self.assertEqual(gameplay.presentation(path,0,4), dict(desktop_fps=60))
            for broken in (log.replace('failures=0','failures=1'),log.replace('presented=120','presented=1')):
                path.write_text(broken)
                with self.assertRaises(ValueError):
                    gameplay.presentation(path,0,4)

    def test_response(self):
        sample = [['a',1,1.25,8,1.281,10],['b',2,2.1,10,2.5,10]]
        self.assertEqual(responses(sample)['response'], dict(changed=1,missing=1,median_ms=31,p95_ms=31))
        with self.assertRaises(ValueError):
            responses([['a',1,2,12,1,13]])

    def test_window(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)/'test'
            folder.mkdir()
            (folder/'hardware.log').write_text('')
            folder.with_suffix('.json').write_text(json.dumps(dict(
                exit=0, start_monotonic=50, trace=[[t,{'qemu':[4096,t*1.2]}] for t in range(1,25)],
                qemu_footprint_KiB=[[t,3072] for t in range(1,25)])))
            (folder/'scene.json').write_text('{"start":55,"end":70}')
            log = ('GAME_RESULT package:example.game versionCode:12 installer=com.android.vending\n'
                   'AOS_WINDOW display=2 package=example.game\nAOS_WINDOW presented=540x960\n'
                   'GAME_SAMPLE=7.3 pid=52 focused=1\nGAME_SAMPLE=12.3 pid=52 focused=1\n'
                   'GAME_SAMPLE=17.3 pid=52 focused=1\n'
                   'AOS_FRAME_NS=9200000000 copy_us=87 write_us=40 bytes=23040\nQEMU_EXIT 0\n')
            path = folder/'window.log'
            path.write_text(log)
            result = analyze(folder, 'scene')
            self.assertEqual(result['cpu_percent'],120)
            self.assertEqual(result['qemu_footprint_mib'],3)
            self.assertEqual(result['rss_mib'],4)
            for before, after in [('pid=52','pid=55'),('focused=1','focused=0'),
                                  ('com.android.vending','other'),('QEMU_EXIT 0','Fatal signal')]:
                path.write_text(log.replace(before, after, 1))
                with self.assertRaises(ValueError):
                    analyze(folder, 'scene')
