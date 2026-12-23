"""驗證 Android 16 影片圖層的取樣與判定條件。"""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('playback', Path(__file__).parent/'hardware/analyze.py')
playback = importlib.util.module_from_spec(spec)
spec.loader.exec_module(playback)


class Playback(unittest.TestCase):
    name = '123 SurfaceView[com.google.android.youtube/.Activity](BLAST)#149'

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)/'video'
        self.folder.mkdir()
        (self.folder/'hardware.log').write_text(
            'AOS_VT codec=AVC hw=1 size=854x480 status=0\n'
            'AOS_AUDIO played=45184 queued=2944\nAOS_VT codec=AVC decoded=720\n')
        self.log = ''.join(
            f'PLAY_SAMPLE={i} {i*2}.00\nstate=PlaybackState {{state=PLAYING(3), position=0\n'
            f'PLAY_LAYER=RequestedLayerState{{{self.name} parentId=148}}\n33333333\nPLAY_END_LAYER\n'
            for i in range(1, 15))
        self.log += (f'layerName = {self.name}\ntotalFrames = 720\ndroppedFrames = 2\n'
                     'averageFPS = 23.900\nPLAY_DONE\nQEMU_EXIT=0\n')

    def analyze(self, text):
        (self.folder/'console.log').write_text(text)
        return playback.analyze(self.folder)

    def test_summary_only(self):
        data = self.analyze(self.log)
        self.assertEqual(data['timestats'], dict(frames=720, dropped=2, fps=23.9))
        self.assertEqual(data['playing'], 14)
        self.assertNotIn('surface', data)

    def test_decoder_output_and_residency(self):
        report = dict(start_monotonic=100, exit=0,
                      trace=[[i,{'qemu':[1024*i,0],'mac':[2048,0]}] for i in range(10,50)],
                      qemu_footprint_KiB=[[i,512*i] for i in range(10,50)])
        rows = [f'AOS_VT_SAMPLE t_ns={(110+i)*10**9} frame={1+i*24} size=1920x1080\n'
                for i in range(35)]
        def check(data):
            return playback.playback_memory(report,''.join(data),2*10**9,28*10**9,'1920x1080')
        stats=check(rows)
        self.assertEqual(stats['decoder_fps'],24)
        self.assertEqual(stats['qemu_rss'],{'median_mib':25,'peak_mib':38})
        self.assertEqual(stats['combined_rss']['median_mib'],27)
        self.assertEqual(stats['qemu_footprint']['peak_mib'],19)
        for bad in (rows[:5],rows[6:],rows[:12]+rows[15:],rows[:12]+rows[10:],
                    rows[:12]+[rows[12].replace('1920x1080','854x480')]+rows[13:]):
            with self.assertRaises(ValueError):
                check(bad)
        report['exit']=1
        with self.assertRaises(ValueError):
            check(rows)

    def test_playback_requires_matching_stream_and_no_buffering(self):
        report = dict(start_monotonic=0,exit=0,
                      trace=[[t,{'qemu':[4000,1]}] for t in range(36)],
                      qemu_footprint_KiB=[[t,3600] for t in range(36)])
        self.folder.with_suffix('.json').write_text(json.dumps(report))
        with (self.folder/'hardware.log').open('a') as f:
            for t in range(32):
                f.write(f'AOS_VT_SAMPLE t_ns={t*10**9} frame={t*24} size=854x480\n')
        log=self.folder/'console.log'
        log.write_text(self.log)
        self.assertEqual(playback.analyze(self.folder,size='854x480')['playing'],14)
        with self.assertRaises(ValueError):
            playback.analyze(self.folder,size='1920x1080')
        log.write_text(self.log.replace('PLAYING(3)', 'BUFFERING(6)',1))
        with self.assertRaises(ValueError):
            playback.analyze(self.folder,size='854x480')

    def test_reject_unrelated_layer(self):
        with self.assertRaises(ValueError):
            self.analyze(self.log.replace('layerName = '+self.name, 'layerName = StatusBar#1'))

    def test_mac_requires_window_frames_during_playback(self):
        hw = (self.folder/'hardware.log').read_text()
        window = self.folder/'window-1.log'
        for frames in ('', ''.join(f'AOS_FRAME_NS={n}\n' for n in range(120))):
            window.write_text(hw+self.log+frames)
            with self.assertRaises(ValueError):
                playback.analyze(self.folder)
        frames = ''.join(f'AOS_FRAME_NS={i*50000000}\n' for i in range(40,560))
        window.write_text(hw+self.log+frames)
        self.assertEqual(playback.analyze(self.folder)['window']['fps'], 20)

    def test_panel_counter(self):
        samples = [f'AOS_PANEL t_ns={i*500000000} published={30*i} presented={27*i} failures=0\n'
                   for i in range(20)]
        self.assertIsNone(playback.panel_rates('舊版', 1, 8))
        self.assertEqual(playback.panel_rates(''.join(samples), 1, 8),
                         dict(seconds=7, published_fps=60, presented_fps=54, gpu_failures=0))
        for rows in (samples[:8], samples[:7]+samples[10:], samples[:9]+samples[8:]):
            with self.assertRaises(ValueError):
                playback.panel_rates(''.join(rows), 1, 8)

    def test_frame_costs_exclude_warmup_and_duplicates(self):
        hw = (self.folder/'hardware.log').read_text()
        window = self.folder/'window-1.log'
        frames = ''.join(f'AOS_FRAME_NS={i*50000000} copy_us=250 write_us=2100 bytes=524288\n'
                         for i in range(40,560))
        window.write_text(hw+self.log+frames+frames+'AOS_FRAME_NS=20 copy_us=1 write_us=1 bytes=987654321\n')
        result = playback.analyze(self.folder)
        self.assertEqual(result['window']['fps'], 20)
        self.assertEqual(result['transfer']['copy']['median_ms'], .25)
        self.assertEqual(result['transfer']['write']['p95_ms'], 2.1)
        self.assertEqual(result['transfer']['between_frames']['p95_ms'], 47.65)
        self.assertEqual(result['window']['full_seconds'], [20]*26)
        self.assertEqual(result['transfer']['mib_s'], 10)

    def test_reject_partial_run(self):
        for marker in ('PLAY_SAMPLE=14', 'PLAY_DONE', 'QEMU_EXIT=0', 'PLAYING(3)'):
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                self.analyze(self.log.replace(marker, ''))

    def test_refresh_cycle(self):
        hw = (self.folder/'hardware.log').read_text()
        frames = ''.join(f'AOS_FRAME_NS={i*50000000}\n' for i in range(40,560))
        up,down='AOS_WINDOW min_refresh_rate=60.0\n','AOS_WINDOW min_refresh_rate=59\n'
        window = self.folder/'window-1.log'
        good = hw+frames+up+self.log.replace('33333333','16666838').replace('QEMU_EXIT',down+'QEMU_EXIT')
        window.write_text(good)
        result=playback.analyze(self.folder,refresh_cycle=True)
        self.assertEqual(result['minimum_hz'],[60,59])
        self.assertEqual(result['period_ns'],{'16666838':14})
        paused=good.replace('PLAY_DONE\n'+down,'PLAY_PAUSE_BEGIN\n'+down+
                            'state=PlaybackState {state=PAUSED(2),\nAOS_PAUSED_REFRESH=59\nPLAY_DONE\n')
        window.write_text(paused)
        self.assertEqual(playback.analyze(self.folder,True)['paused_minimum_hz'],59)
        for bad in (good.replace(down,''),good.replace('16666838','33333333',1),
                    paused.replace('PAUSED(2)','PLAYING(3)'),paused.replace('REFRESH=59','REFRESH=60'),
                    good.replace(up,'').replace('PLAY_DONE',up+'PLAY_DONE'),good.replace(down,up)):
            window.write_text(bad)
            with self.assertRaises(ValueError):
                playback.analyze(self.folder,refresh_cycle=True)

    def test_distinct_timestamps(self):
        stamps = '33333333\n1 3000000000 1\n1 3050000000 1\n'
        data = self.analyze(self.log.replace('33333333\n', stamps))
        self.assertEqual(data['surface']['frames'], 2)
        self.assertEqual(data['surface']['max_ms'], 24950)
