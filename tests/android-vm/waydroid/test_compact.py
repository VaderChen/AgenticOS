"""檢查精簡啟動參數、捷徑隔離與更新。測試不會執行 QEMU。"""
import importlib.util
import hashlib
import os
import socket
from types import SimpleNamespace
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('bridge', ROOT/'apple-app/Userland/waydroid.py')
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)
spec = importlib.util.spec_from_file_location('compact', ROOT/'linux/waydroid/compact.py')
compact = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compact)


def record(package, label, pixel):
    name = package.encode()
    text = label.encode()
    return bytes([len(name),len(text)]) + name + text + bytes([pixel])*36864


class Compact(unittest.TestCase):
    def test_properties(self):
        lines = compact.properties16().splitlines()
        props = dict(line.split('=', 1) for line in lines)
        self.assertEqual(len(lines), len(props))
        self.assertEqual(props['dalvik.vm.usejit'], 'true')
        self.assertEqual(props['dalvik.vm.usejitprofiles'], 'false')
        self.assertNotIn('-Xint', props.get('dalvik.vm.extra-opts', '').split())
        self.assertEqual(props['ro.product.cpu.abilist32'], '')
        self.assertEqual(props['ro.hardware.egl'], 'mesa')
        self.assertEqual(props['ro.hardware.gralloc'], 'minigbm')
        self.assertIn('dalvik.vm.extra-opts=-Xint', (compact.VM/'prop').read_text())

    def test_font_copy_and_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            original = Path(tmp)/'a.ttc'
            data = b'font'*100000
            original.write_bytes(data)
            sha = hashlib.sha256(data).hexdigest()
            for i, clone in enumerate((bridge._clonefile, None, lambda *_: -1)):
                target = Path(tmp)/f'copy{i}.ttc'
                with patch.object(bridge, '_clonefile', clone):
                    bridge.install_font(original, target, sha)
                self.assertEqual(target.stat().st_mode & 0o777, 0o444)
                self.assertFalse(original.samefile(target))
                self.assertEqual(target.read_bytes(), data)
                target.chmod(0o600)
                target.write_bytes(b'changed')
                self.assertEqual(original.read_bytes(), data)
            with self.assertRaisesRegex(OSError, '摘要'):
                bridge.install_font(original, Path(tmp)/'bad.ttc', '0'*64)

    def test_window_channel(self):
        sender, receiver = socket.socketpair()
        other, unrelated = socket.socketpair()
        with sender, receiver, other, unrelated:
            peer = object()
            endpoints = {1: SimpleNamespace(host=other.fileno(), device=object()),
                         2: SimpleNamespace(host=receiver.fileno(), device=peer)}
            guest = SimpleNamespace(descriptor=lambda fd: SimpleNamespace(device=SimpleNamespace(peer=peer)),
                                    processes={1: SimpleNamespace(descriptor_tables=lambda: [endpoints])})
            before = other.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)
            bridge.window_channel(guest, sender.fileno())
            self.assertGreaterEqual(sender.getsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF), 256*1024)
            self.assertGreaterEqual(receiver.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF), 256*1024)
            self.assertEqual(before, other.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF))
            with patch.object(socket, 'fromfd', side_effect=OSError('資源上限')):
                bridge.window_channel(guest, sender.fileno())
            sender.sendall(b'abc')
            self.assertEqual(receiver.recv(3), b'abc')

    def test_disks_and_limits(self):
        with patch.object(Path,'is_file',return_value=True), patch.dict(os.environ,{},clear=True):
            args = bridge.machine("offline","/tmp/test","a"*64)
            self.assertEqual(args[args.index('-m')+1], '1920')
            self.assertEqual(args[args.index('-smp')+1], '4')
            self.assertEqual(args[args.index('-nic')+1], 'none')
            drives = [s for s in args if s.startswith("if=none")]
            self.assertEqual([s.split(',')[1] for s in drives],['id=root','id=apps','id=system','id=vendor','id=data'])
            for s in drives[1:4]:
                self.assertIn('readonly=on',s)
            self.assertIn('snapshot=on',drives[0])
            self.assertIn('profiles/'+('a'*64)+'/data.qcow2',drives[-1])
            self.assertIn("virtio-balloon-pci,free-page-reporting=on",args)
            os.environ['AGENTICOS_WAYDROID_MEMORY_MB']='2560'
            custom = bridge.machine("offline", "/tmp/test", "a"*64)
            self.assertEqual(custom[custom.index('-m')+1], '2560')
            os.environ['AGENTICOS_WAYDROID_MEMORY_MB']='1919'
            with self.assertRaises(ValueError):
                bridge.machine("online","/tmp/test")

    def test_service_profile(self):
        for value, expected in [('full', True), ('', False), ('full rdinit=/other', False)]:
            with patch.object(Path,'is_file',return_value=True), patch.dict(
                    os.environ,{'AGENTICOS_WAYDROID_SERVICES': value},clear=True):
                args = bridge.machine("offline", "/tmp/test")
                line = args[args.index('-append')+1]
                self.assertEqual('aos.services=full' in line.split(), expected)
                self.assertNotIn('/other',line)

    def test_previous_compact_limits(self):
        with patch.object(Path,'is_file',lambda p: p.name != 'aos-memory'), patch.dict(os.environ,{},clear=True):
            args = bridge.machine("online","/tmp/test")
            self.assertEqual(args[args.index('-m')+1], '2048')
            self.assertEqual(args[args.index('-smp')+1], '3')
            os.environ['AGENTICOS_WAYDROID_MEMORY_MB']='2047'
            with self.assertRaises(ValueError):
                bridge.machine("online","/tmp/test")

    def test_shortcut_updates(self):
        with tempfile.TemporaryDirectory() as tmp:
            desktop=Path(tmp)/'Desktop'
            desktop.mkdir()
            outside=Path(tmp)/'target'
            outside.write_bytes(b'private')
            (desktop/'保留.android').symlink_to(outside)
            fd=os.open(desktop,os.O_RDONLY | os.O_DIRECTORY)
            try:
                bridge.update_shortcuts(fd,record('com.example.app','../測試',42)+
                                        record('com.example.two','保留',11)+record('com.example.three','測試',17))
                self.assertEqual(outside.read_bytes(),b'private')
                self.assertTrue((desktop/'保留.android').is_symlink())
                self.assertEqual(len(list(desktop.glob('*.android'))),4)
                saved=desktop/'測試.android'
                self.assertTrue(saved.read_bytes().startswith(b'AOSAPP1\ncom.example.app\n'))
                bridge.update_shortcuts(fd,record('com.example.app','測試',73))
                self.assertEqual(saved.read_bytes()[-36864:],bytes([73])*36864)
                for data in [record('bad/pkg','測試',1), record('com.example.app','測試',1)[:-1]]:
                    with self.assertRaises(ValueError):
                        bridge.update_shortcuts(fd,data)
                self.assertEqual(saved.read_bytes()[-1],73)
            finally:
                os.close(fd)


if __name__=='__main__':
    unittest.main()
