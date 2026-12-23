"""封裝 Android 映像。archive 用 XZ 縮小傳輸檔，extract 還原並比對 QEMU 使用的 qcow2 分區。"""
import argparse
import hashlib
import json
import lzma
from pathlib import Path
import shutil
import subprocess
import tempfile


BOOT = {'Image', 'initrd.gz', 'root.qcow2'}
PARTS = ('system', 'vendor')
RUNTIME = BOOT | {p+'.qcow2' for p in PARTS}
ARCHIVE = BOOT | {p+'.img.xz' for p in PARTS}
MAX_RAW = 8 * 1024**3


def disk_info(item):
    info = json.loads(subprocess.check_output(['qemu-img','info','-f','qcow2','--output=json',item]))
    if 'backing-filename' in info or info['format-specific']['data'].get('data-file'):
        raise ValueError('唯讀映像不可依賴外部磁碟')
    return info


def expand(source, raw):
    # 不接受多段串流、額外尾碼或無上限的解壓輸出。只處理分區，不掛載檔案系統。
    decoder = lzma.LZMADecompressor(format=lzma.FORMAT_XZ, memlimit=128 * 1024**2)
    with source.open('rb') as src, raw.open('xb') as dst:
        while not decoder.eof:
            block = src.read(1024**2) if decoder.needs_input else b''
            if decoder.needs_input and not block:
                raise ValueError('XZ 分區提前結束')
            data = decoder.decompress(block, max_length=4 * 1024**2)
            if dst.tell() + len(data) > MAX_RAW:
                raise ValueError('分區超過容量上限')
            dst.write(data)
        if decoder.unused_data or src.read(1) or not dst.tell() or dst.tell() % 512:
            raise ValueError('XZ 分區長度錯誤')


def archive(folder, target):
    """傳輸時以大字典壓縮原始分區，使用時才恢復小區塊隨機讀取。"""
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    with tempfile.TemporaryDirectory(dir=target.parent) as td:
        packed = Path(td)/'packed'
        packed.mkdir()
        for name in BOOT:
            shutil.copyfile(folder/name, packed/name)
        disk_info(packed/'root.qcow2')
        for part in PARTS:
            src = folder/(part+'.qcow2')
            size = disk_info(src)['virtual-size']
            if not 0 < size <= MAX_RAW or size % 512:
                raise ValueError('無效的分區容量')
            raw = Path(td)/(part+'.img')
            subprocess.run(['qemu-img','convert','-f','qcow2','-O','raw',src,raw], check=True)
            out = packed/(part+'.img.xz')
            with out.open('xb') as dest:
                subprocess.run(['xz','-c','-T4','--block-size=96MiB','--arm64',
                                '--lzma2=preset=6,dict=32MiB',raw], stdout=dest, check=True)
            raw.unlink()
            expand(out, raw)
            subprocess.run(['qemu-img','compare','-q','-f','raw','-F','qcow2',raw,src], check=True)
            raw.unlink()
        iso(packed, target)


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def compress(source, fmt, output, cluster_kib=64):
    if cluster_kib not in (64, 128):
        raise ValueError('磁碟區塊僅支援 64 或 128 KiB')
    subprocess.run(['qemu-img', 'convert', '-f', fmt, '-O', 'qcow2', '-c', '-o',
                    f'compression_type=zstd,cluster_size={cluster_kib * 1024}', str(source), str(output)], check=True)
    subprocess.run(['qemu-img', 'check', '-q', '-f', 'qcow2', output], check=True)
    subprocess.run(['qemu-img', 'compare', '-q', '-f', fmt, '-F', 'qcow2', source, output], check=True)
    print(source.name, source.stat().st_size, '→', output.stat().st_size, flush=True)


def pair(folder, target, *, angle_only=False, cluster_kib=64):
    hashes = {name: value for value, name in
              (line.split('  ', 1) for line in (folder/'SHA256SUMS').read_text().splitlines())}
    target.mkdir(parents=True)
    for part in ('system', 'vendor'):
        source = folder/(part+'.img')
        if sha(source) != hashes[source.name]:
            raise ValueError('未通過來源校驗 '+source.name)
        with tempfile.TemporaryDirectory(dir=target) as work:
            if angle_only and part == 'vendor':
                trimmed = Path(work)/'vendor.img'
                script = Path(__file__).resolve().parents[2]/'linux/waydroid/hardware/trim.py'
                subprocess.run(['python3', script, source, trimmed], check=True)
                source = trimmed
            compress(source, 'raw', target/(part+'.qcow2'), cluster_kib)
    (target/'SHA256SUMS').write_text(''.join(sha(p)+'  '+p.name+'\n' for p in sorted(target.glob('*.qcow2'))))


def extract(image, folder):
    files = subprocess.check_output(['bsdtar','-tf',image], text=True).splitlines()
    names = ARCHIVE if 'system.img.xz' in files else RUNTIME
    if sorted(s for s in files if s != '.') != sorted(names | {'SHA256SUMS'}):
        raise ValueError('需要完整的 Waydroid 執行映像')
    sums = subprocess.check_output(['bsdtar','-xOf',image,'SHA256SUMS'],text=True)
    hashes = {p: h for h,p in (r.split('  ',1) for r in sums.splitlines())}
    if hashes.keys() != names or len(sums.splitlines()) != len(names):
        raise ValueError('檔案清單錯誤')
    folder.mkdir(parents=True,exist_ok=True)
    for name in RUNTIME:
        if (folder/name).exists() or (folder/name).is_symlink():
            raise FileExistsError(folder/name)
    with tempfile.TemporaryDirectory(dir=folder) as td:
        for name in sorted(names):
            item = Path(td)/name
            with item.open('xb') as f:
                subprocess.run(['bsdtar','-xOf',image,name], stdout=f,check=True)
            if sha(item) != hashes[name]:
                raise ValueError('未通過 ISO 內容校驗 '+name)
            if name.endswith('.qcow2'):
                disk_info(item)
        if names == ARCHIVE:
            for part in PARTS:
                raw = Path(td)/(part+'.img')
                expand(raw.with_suffix('.img.xz'), raw)
                compress(raw, 'raw', raw.with_suffix('.qcow2'), 128)
                raw.unlink()
        for name in RUNTIME:
            (Path(td)/name).rename(folder/name)


def iso(folder, target):
    if target.exists():
        raise FileExistsError(target)
    files = sorted(p for p in folder.iterdir() if p.name != 'SHA256SUMS')
    if not files or any(not p.is_file() or p.is_symlink() or p.stat().st_size >= 2**31 for p in files):
        raise ValueError('封裝僅接受小於 2 GiB 的一般檔案')
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        temp = Path(tmp).resolve()
        manifest = ''.join(sha(p)+'  '+p.name+'\n' for p in files)
        (temp/'SHA256SUMS').write_text(manifest)
        output = temp/'runtime.iso'
        subprocess.run(['bsdtar', '--format', 'iso9660', '-cf', output, '-C', temp, 'SHA256SUMS',
                        '-C', folder.resolve(), *(p.name for p in files)], check=True)
        check = temp/'check'
        check.mkdir()
        subprocess.run(['bsdtar', '-xf', output, '-C', check], check=True)
        if (check/'SHA256SUMS').read_text() != manifest or any(sha(check/p.name) != sha(p) for p in files):
            raise ValueError('ISO 內容與來源不符')
        output.rename(target)
        print(target.name, target.stat().st_size, flush=True)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    tasks = {'pair':pair, 'iso':iso, 'archive':archive, 'extract':extract}
    ap.add_argument('task', choices=tasks)
    ap.add_argument('source', type=Path)
    ap.add_argument('target', type=Path)
    ap.add_argument('--angle-only', action='store_true', help='只用於採用 ANGLE 的純 ARM64 分區')
    ap.add_argument('--cluster-kib', type=int, choices=(64,128), help='唯讀分區的壓縮區塊大小，單位 KiB')
    opts = ap.parse_args()
    if (opts.angle_only or opts.cluster_kib) and opts.task != 'pair':
        ap.error('--angle-only 與 --cluster-kib 只適用於 pair')
    if opts.task == 'pair':
        pair(opts.source, opts.target, angle_only=opts.angle_only, cluster_kib=opts.cluster_kib or 64)
    else:
        tasks[opts.task](opts.source, opts.target)
