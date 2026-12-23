"""以小型分區檢查傳輸映像、舊版相容性及錯誤時不覆寫既有檔案。"""
import importlib.util
import lzma
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'pack', Path(__file__).resolve().parents[3]/'scripts/android/pack-waydroid.py')
pack = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pack)


class Archive(unittest.TestCase):
    def test_expand(self):
        with tempfile.TemporaryDirectory() as td:
            folder = Path(td)
            src = folder/'disk.img.xz'
            data = lzma.compress(bytes(4096))
            for i, bad in enumerate((data[:-12], data+b'x', data+data, lzma.compress(b'a'))):
                src.write_bytes(bad)
                with self.assertRaises((ValueError, lzma.LZMAError)):
                    pack.expand(src, folder/str(i))
            src.write_bytes(data)
            with patch.object(pack, 'MAX_RAW', 1024), self.assertRaises(ValueError):
                pack.expand(src, folder/'large')
            pack.expand(src, folder/'raw')
            self.assertEqual((folder/'raw').read_bytes(), bytes(4096))

    @unittest.skipUnless(all(shutil.which(x) for x in ('bsdtar','xz','qemu-img')), '需要封裝工具')
    def test_both_formats(self):
        with tempfile.TemporaryDirectory() as td:
            folder = Path(td)
            src = folder/'original'
            src.mkdir()
            for name in sorted(pack.RUNTIME):
                if name.endswith('.qcow2'):
                    raw = folder/(name+'.raw')
                    raw.write_bytes((name.encode()+bytes(512))[:512]*256)
                    pack.compress(raw,'raw',src/name)
                else:
                    (src/name).write_bytes(name.encode())
            for action in (pack.iso, pack.archive):
                out = folder/action.__name__
                image = out.with_suffix('.iso')
                action(src,image)
                pack.extract(image,out)
                self.assertEqual({p.name for p in out.iterdir()},pack.RUNTIME)
                for name in pack.RUNTIME:
                    if name.endswith('.qcow2'):
                        subprocess.run(['qemu-img','compare','-q',src/name,out/name],check=True)
                    else:
                        self.assertEqual((out/name).read_bytes(),(src/name).read_bytes())
                with self.assertRaises(FileExistsError):
                    pack.extract(image,out)
            (src/'vendor.qcow2').rename(src/'vendor.img.xz')
            pack.iso(src,folder/'mixed.iso')
            with self.assertRaises(ValueError):
                pack.extract(folder/'mixed.iso',folder/'mixed')
            self.assertFalse((folder/'mixed').exists())


if __name__ == '__main__':
    unittest.main()
