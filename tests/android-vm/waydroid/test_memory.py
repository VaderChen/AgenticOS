"""以可重現的 QMP 統計檢查動態記憶體與安全回復。"""
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('aos_memory', ROOT / 'linux/waydroid/hardware/memory.py')
memory = importlib.util.module_from_spec(spec)
spec.loader.exec_module(memory)
spec = importlib.util.spec_from_file_location('aos_launch', ROOT / 'linux/waydroid/hardware/launch.py')
launch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(launch)
spec = importlib.util.spec_from_file_location('resources', Path(__file__).parent/'hardware/resources.py')
resources = importlib.util.module_from_spec(spec)
spec.loader.exec_module(resources)


def stats(t, available=900, swap=0, stalls=0, kills=0):
    return {'last-update': t, 'stats': {
        'stat-available-memory': available * memory.MIB,
        'stat-swap-in': swap * memory.MIB,
        'stat-alloc-stalls': stalls,
        'stat-oom-kills': kills,
    }}


class Memory(unittest.TestCase):
    def test_media_channel(self):
        for name in ('audio', 'ui0', 'video'):
            host, guest = Mock(), Mock()
            host.getsockopt.return_value = 8192
            guest.getsockopt.return_value = 1024 * 1024
            host.setsockopt.side_effect = OSError('超過系統限制')
            with patch.object(launch.socket, 'socketpair', return_value=(host, guest)):
                self.assertEqual(launch.media_channel(name), (host, guest))
            if name == 'video':
                host.setsockopt.assert_called_once_with(launch.socket.SOL_SOCKET, launch.socket.SO_SNDBUF, 512*1024)
            else:
                host.setsockopt.assert_not_called()
            guest.setsockopt.assert_not_called()

    def test_media_window_fallback(self):
        host, guest = Mock(), Mock()
        host.getsockopt.return_value = guest.getsockopt.return_value = 8192
        host.setsockopt.side_effect = [OSError('超過系統限制'), None]
        with patch.object(launch.socket, 'socketpair', return_value=(host, guest)):
            self.assertEqual(launch.media_channel('video', True), (host, guest))
        self.assertEqual([call.args[2] for call in host.setsockopt.call_args_list], [3*1024*1024, 512*1024])
        guest.setsockopt.assert_called_once_with(launch.socket.SOL_SOCKET, launch.socket.SO_RCVBUF, 3*1024*1024)

    def test_direct_kernel_network(self):
        kernel = ['./qemu', '-kernel', 'Image', '-nic', 'user,model=virtio-net-pci,ipv6=off']
        args = kernel.copy()
        launch.direct_boot(args)
        launch.direct_boot(args)
        self.assertEqual(args, kernel+['-global', 'virtio-net-pci.romfile='])
        for original in (kernel[3:], kernel[:3]+['-nic', 'none'],
                         kernel+['-global', 'virtio-net-pci.romfile=custom.rom']):
            args = original.copy()
            launch.direct_boot(args)
            self.assertEqual(args, original)

    def test_footprint_alignment(self):
        log = ('AOS_RAM actual=1920 target=1888 reason=reclaim t=80\n'
               'AOS_RAM actual=1888 target=1888 reason=hold t=82\n'
               'AOS_RAM actual=1888 target=1920 reason=pressure t=90\n')
        report = dict(exit=0, trace=[[1, {'mac': [4096, 2]}]], qemu_footprint_KiB=[])
        for second, charge in [(0, 16), (80, 3600), (82, 3556), (90, 3600)]:
            for offset in ([0, .5] if second != 90 else [0]):
                t = 20 + second + offset
                report['trace'].append([t, {'qemu': [3800*1024, 5]}])
                report['qemu_footprint_KiB'].append([t,charge*1024])
        samples = resources.host_samples(log, report)
        self.assertEqual([s['actual_mib'] for s in samples], [1920,1888])
        self.assertEqual([s['rss_mib'] for s in samples], [3800,3800])
        self.assertEqual([s['footprint_mib'] for s in samples], [3600,3556])
        for bad in [dict(report, exit=1), dict(report, qemu_footprint_KiB=[])]:
            with self.assertRaises(ValueError):
                resources.host_samples(log, bad)

    def test_idle_and_recovery(self):
        budget = memory.Budget(2048, 0)
        for t in range(2, 200, 2):
            previous = budget.target
            budget.update(t, stats(t), previous)
            self.assertIn(previous-budget.target, (0,32,64))
            if t < 80:
                self.assertEqual(budget.target, 2048)
        self.assertEqual(budget.target, budget.floor)
        budget.update(200, stats(200, 264), budget.target)
        self.assertEqual(budget.target, 2048)
        for t in range(202,220,2):
            budget.update(t, stats(t), budget.target)
            self.assertEqual(budget.target, 2048)

    def test_larger_step_only_after_confirmed_headroom(self):
        for available, free, swap, expected in [(704,96,0,64), (703,96,0,32), (900,96,1,32),
                                               (570,96,0,0), (900,95,0,32), (900,999,0,32)]:
            budget = memory.Budget(1920,0)
            for t in (80,82,84):
                budget.update(t, stats(t), 1920)
            self.assertEqual(budget.target,1888)
            for t in (86,88,90):
                sample=stats(t,available if t==88 else 900,swap if t>=88 else 0)
                sample['stats']['stat-free-memory']=(free if t==88 else 128)*memory.MIB
                budget.update(t,sample,1888)
            self.assertEqual(budget.target,1888-expected)
            budget.update(92,stats(92,swap=23),budget.target)
            self.assertEqual(budget.target,1920)
            self.assertEqual(budget.spare,0)

    def test_sustained_headroom_after_two_steps(self):
        for free, available, swap, step in [(48,704,0,48), (47,704,0,32), (64,703,0,32),
                                             (50,712,512,32), (50,712,511,48)]:
            budget = memory.Budget(1920, 0)
            for t in range(80, 97, 2):
                sample = stats(t, available)
                sample['stats']['stat-free-memory'] = (free if t == 94 else 56) * memory.MIB
                sample['stats']['stat-swap-in'] = 1024 * swap if t >= 94 else 0
                budget.update(t, sample, budget.target)
                if t in (84, 90):
                    self.assertEqual(budget.target, 1888 if t == 84 else 1856)
            self.assertEqual(budget.target, 1856-step)
            budget.update(98, stats(98, swap=22), budget.target)
            self.assertEqual(budget.target, 1920)
            self.assertEqual(budget.stable, 0)

    def test_no_stale_or_missing_balloon(self):
        for unavailable in [{}, stats(84), stats(86,-1), stats(86,2**64)]:
            budget = memory.Budget(2048, 0)
            for t in [80,82,84]:
                budget.update(t,stats(t),2048)
            self.assertEqual(budget.target, 2016)
            budget.update(92,unavailable,2016)
            self.assertEqual(budget.target, 2048)

    def test_load_and_guest_deflation(self):
        for sample, actual in [(stats(86,swap=20),2016), (stats(86,stalls=36),2016),
                               (stats(86,kills=1),2016), (stats(86),2048)]:
            budget = memory.Budget(2048,0)
            for t in [80,82,84]:
                budget.update(t,stats(t),2048)
            self.assertLess(budget.target,2048)
            budget.update(86,sample,actual)
            self.assertEqual(budget.target,2048)

    def test_transient_stall(self):
        budget = memory.Budget(1920,0)
        for t in [80,82,84]:
            budget.update(t,stats(t),1920)
        budget.update(86,stats(86,stalls=6),1888)
        self.assertEqual(budget.target,1888)
        budget.update(88,stats(88,stalls=15),1888)
        self.assertEqual(budget.target,1920)

    def test_repeat_and_busy(self):
        budget = memory.Budget(1792,0)
        for t in range(10,80):
            budget.update(t,stats(10),1792)
        for t in range(82,132,2):
            budget.update(t,stats(t,440),1792)
        self.assertEqual(budget.target,1792)

    def test_isolated_channel(self):
        with tempfile.TemporaryDirectory() as d, patch.dict(os.environ, {}, clear=True), \
                patch.object(launch.subprocess,'Popen') as spawn:
            base = Path(d)
            (base/'aos-memory').touch()
            args = ['qemu','-m','1920','-device','virtio-balloon-pci,free-page-reporting=on']
            self.assertIsNone(launch.memory_channel(base,args,None))
            (base/'aos-audio-service').touch()
            os.environ['AGENTICOS_WAYDROID_DYNAMIC_MEMORY']='0'
            self.assertIsNone(launch.memory_channel(base,args,None))
            spawn.assert_not_called()
            os.environ.clear()
            with launch.memory_channel(base,args,None) as fd:
                self.assertTrue(fd.get_inheritable())
                self.assertIn(f'socket,id=aosmem,fd={fd.fileno()}',args)
                self.assertEqual(args[args.index('-qmp')+1],'chardev:aosmem')
                self.assertIn('deflate-on-oom=on',args[args.index('-device')+1])
                spawn.assert_called_once()

    def test_cycle_requires_actual_change(self):
        with tempfile.TemporaryDirectory() as d:
            folder=Path(d)
            (folder/'console.log').write_text('QEMU_EXIT=0\n')
            data = ('AOS_PRESENT lane=gles frames=2 packed=1 raw=2048 wire=1032\n'
                    'AOS_RAM actual=1920 target=1888 available=700 reason=reclaim\n'
                    'AOS_RAM actual=1888 target=1920 available=256 reason=pressure\n')
            report=folder/'hardware.log'
            report.write_text(data)
            with self.assertRaises(ValueError):
                resources.analyze(folder, True)
            report.write_text(data+'AOS_RAM actual=1920 target=1920 available=320 reason=pressure\n')
            self.assertEqual(resources.analyze(folder, True)['actual_mib'],[1920,1888,1920])


if __name__ == '__main__':
    unittest.main()
