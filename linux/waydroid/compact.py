#!/usr/bin/env python3
"""用已驗證的 Alpine 核心和 Weston 執行檔建立專用 ARM64 啟動環境。"""
import argparse
import gzip
import os
from pathlib import Path
import posixpath
import re
import shutil
import stat
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
VM = HERE.parents[1] / 'tests/android-vm/waydroid'
TOOLS = '''dash env mount umount pivot_root timeout nsenter unshare setpriv weston
cat tr grep head sleep tail ls chmod chown mkdir seq sed awk date base64 stat cut touch
ps dirname basename sha256sum find wc cp'''.split()
MODULES = '''virtio_pci virtio_blk ext4 virtio_console 9pnet_virtio 9p af_packet virtio_net
fuse overlay loop tun configs nfnetlink nfnetlink_log nf_conntrack_netlink xfrm_user dummy
xt_owner xt_bpf xt_quota xt_LOG xt_IDLETIMER br_netfilter nf_conntrack virtio_balloon virtio_rng'''.split()


def run(*args, **kw):
    return subprocess.run(args, check=True, **kw)


def read(*args):
    return subprocess.check_output(args).decode()


def properties16():
    """依鍵名套用 16 的設定，避免沿用 13 的直譯模式或重複寫入屬性。"""
    props = {}
    for path in (VM/'prop', VM/'prop16'):
        for line in path.read_text().splitlines():
            if line and not line.startswith('#'):
                key, value = line.split('=', 1)
                props[key] = value
    opts = 'dalvik.vm.extra-opts'
    if opts in props:
        flags = [flag for flag in props[opts].split() if flag != '-Xint']
        if flags:
            props[opts] = ' '.join(flags)
        else:
            del props[opts]
    return ''.join(f'{key}={value}\n' for key, value in props.items())


def weston(image, out, work, readelf):
    # 從白名單與 ELF DT_NEEDED 建立新檔案系統，不複製原磁碟的使用者資料或可用區塊。
    source = work/'source.ext4'
    run('qemu-img','convert','-f','qcow2','-O','raw',image,source)
    rows = read('7zz','l','-slt',source).split('----------\n', 1)[1]
    files = {}
    for block in rows.split('\n\n'):
        ent = dict(s.split(' = ',1) for s in block.splitlines() if ' = ' in s)
        if 'Path' in ent:
            files[ent['Path']] = ent
    lib = 'usr/lib/aarch64-linux-gnu/'
    root = work/'weston'
    for name in ['usr/bin','usr/sbin','usr/lib','etc','proc','sys','dev','tmp','run','var','home/ubuntu','mnt']:
        (root/name).mkdir(parents=True,exist_ok=True)
    ready = set()
    links = {}
    def request(name):
        name = posixpath.normpath('/'+name).lstrip('/')
        if name in ready:
            return
        if not re.fullmatch(r'[A-Za-z0-9_+.,@/-]+',name) or name not in files:
            raise ValueError('缺少 Weston 所需檔案 '+name)
        ready.add(name)
        item = files[name]
        if item['Symbolic Link']:
            link = item['Symbolic Link']
            if not re.fullmatch(r'[A-Za-z0-9_+.,@/-]+',link):
                raise ValueError('不支援的符號連結')
            links[name] = link
            request(posixpath.join(posixpath.dirname(name), link))
        elif item['Mode'].startswith('-'):
            todo.add(name)
    todo = set()
    for tool in TOOLS:
        request(('usr/bin/' if 'usr/bin/'+tool in files else 'usr/sbin/')+tool)
    request('usr/lib/ld-linux-aarch64.so.1')
    for name in files:
        if name.startswith('usr/share/X11/xkb/') or (
                name.startswith(lib) and name.endswith(('/headless-backend.so','/kiosk-shell.so'))):
            request(name)
    while todo:
        batch = sorted(todo)
        todo.clear()
        for name in batch:
            (root/name).parent.mkdir(parents=True, exist_ok=True)
        data = ''.join(f"dump <{int(files[n]['iNode'])}> {n}\n" for n in batch)
        p = run('debugfs','-f','-',source,input=data,text=True,cwd=root,capture_output=True)
        if len(p.stderr.strip().splitlines()) > 1:
            raise ValueError(p.stderr[:400])
        elf = []
        for name in batch:
            f = root/name
            if f.stat().st_size != int(files[name]['Size']):
                raise ValueError('無法完整取出 '+name)
            f.chmod(0o755 if 'x' in files[name]['Mode'] else 0o644)
            with f.open('rb') as s:
                if s.read(4) == b'\x7fELF':
                    elf.append(f)
        if elf:
            for so in re.findall(r'Shared library: \[([^\]]+)\]',read(readelf,'-d',*elf)):
                request(lib+so if lib+so in files else lib+"weston/"+so)
    links.update({'bin':'usr/bin','lib':'usr/lib','sbin':'usr/sbin','usr/bin/sh':'dash'})
    for name, link in links.items():
        (root/name).parent.mkdir(parents=True,exist_ok=True)
        (root/name).symlink_to(link)
    (root/'etc/passwd').write_text('root:x:0:0:root:/root:/bin/sh\nubuntu:x:1000:1000:Weston:/home/ubuntu:/bin/sh\n')
    (root/'etc/group').write_text('root:x:0:\nubuntu:x:1000:\n')
    (root/'tmp').chmod(0o1777)
    raw = work/'weston.ext4'
    run('mke2fs','-q','-t','ext4','-b','4096','-d',root,'-m0','-O','^has_journal','-L','weston',raw,'32768')
    run('e2fsck','-fn',raw)
    run('qemu-img','convert','-f','raw','-O','qcow2','-c','-o','compression_type=zstd',raw,out/'root.qcow2')
    run('qemu-img','compare','-q','-f','raw','-F','qcow2',raw,out/'root.qcow2')
    print('Weston 執行環境',len(ready),'項，磁碟位元組',(out/'root.qcow2').stat().st_size)


def initrd(boot, out, work, hardware=None):
    root = work/'init'
    for directory in ('dev','proc','sys','usr/sbin','etc','tmp'):
        (root/directory).mkdir(parents=True, exist_ok=True)
    run('bsdtar','-xf',boot/'initramfs-lts','-C',root,'usr/bin/busybox','usr/lib/ld-musl-aarch64.so.1')
    for path, dest in (('bin','usr/bin'),('sbin','usr/sbin'),('lib','usr/lib'),('usr/bin/sh','busybox'),
                       ('usr/lib/libc.musl-aarch64.so.1','ld-musl-aarch64.so.1')):
        (root/path).symlink_to(dest)
    archive = boot/'modloop-lts'
    paths = read('7zz','l','-slt',archive)
    prefix, = re.findall(r'^Path = (modules/[0-9A-Za-z._+-]+/)modules.dep$',paths,re.M)
    deps = read('7zz','x','-so',archive,prefix+'modules.dep').splitlines()
    android16 = hardware is not None and (hardware/'aos-audio-service').is_file()
    targets = {name.replace('-','_') for name in MODULES}
    if android16:
        targets.update(('virtio_gpu', 'zram'))
    selected = set()
    for line in deps:
        node, rest = line.split(':',1)
        if Path(node).stem.replace('-','_') in targets:
            selected.update([node,*rest.split()])
    if not selected or any('..' in name or not re.fullmatch(r'kernel/[A-Za-z0-9._+/-]+.ko',name) for name in selected):
        raise ValueError('核心模組路徑錯誤')
    run('7zz','x','-y','-o'+str(root/'usr/lib'),archive,prefix+'modules.builtin',
        *(prefix+n for n in sorted(selected)),stdout=subprocess.DEVNULL)
    (root/'usr/lib'/prefix/'modules.dep').write_text(''.join(
        line+'\n' for line in deps if line.split(':',1)[0] in selected))
    for f in ('diag','guest','prop','probe','packages-probe'):
        shutil.copyfile(VM/f,root/f)
    shutil.copyfile(HERE/'window-session',root/'window-session')
    shutil.copyfile(HERE/'fonts',root/'fonts')
    if android16:
        if not any(Path(name).stem.replace('-','_')=='virtio_gpu' for name in selected):
            raise ValueError('Android 16 需要 virtio_gpu')
        components = ['libGLES_agentic.so', 'aos-audio-service']
        if (hardware/'aos-mediaserver').is_file():
            components += ['aos-mediaserver', 'libmediaplayerservice.so', 'libresourcemanagerservice.so',
                           'libstagefright_httplive.so', 'libstagefright_wfd.so',
                           'libdatasource.so', 'libstagefright.so', 'libaos_avc.so', 'libaos_hevc.so',
                           'audio.agentic.so']
        for lib in components:
            shutil.copyfile(hardware/lib, root/lib)
            (root/lib).chmod(0o755 if lib.startswith('aos-') else 0o644)
        (root/'prop').write_text(properties16())
    elif hardware:
        for lib in ('libaos_avc.so','libaos_hevc.so','libGLES_agentic.so','gralloc.agentic.so','audio.agentic.so'):
            shutil.copyfile(hardware/lib, root/lib)
            (root/lib).chmod(0o644)
    (root/'diag').chmod(0o755)
    shutil.copyfile(root/"diag",root/"init")
    (root/"init").chmod(0o755)
    (root/'compact').touch()
    (root/'netmode').write_text('offline\n')
    (root/'epoch').write_text('0\n')
    (root/'query').touch()
    (root/'font-list').touch()
    names = ['.'] + sorted(str(f.relative_to(root)) for f in root.rglob('*'))
    archive = run('cpio','-o','-H','newc','-R','0:0',cwd=root,
                  input=('\n'.join(names)+'\n').encode(),stdout=subprocess.PIPE)
    (out/'initrd.gz').write_bytes(gzip.compress(archive.stdout,compresslevel=9 if android16 else 5,mtime=0))
    print('核心模組',len(selected),'個，initrd 位元組',(out/'initrd.gz').stat().st_size)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('runtime', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--readelf',default='llvm-readelf')
    ap.add_argument('--hardware',type=Path,help='ARM64 硬體加速元件目錄')
    ap.add_argument('--initrd-only',action='store_true')
    ap.add_argument('--android', type=Path, help='含 SHA256SUMS 的 Android 系統及硬體映像目錄')
    args = ap.parse_args()
    if args.android and args.initrd_only:
        ap.error('只重建 initrd 時不需要 Android 映像')
    runtime, target = args.runtime.resolve(), args.out.resolve()
    target.mkdir(parents=True, exist_ok=args.initrd_only)
    with tempfile.TemporaryDirectory(dir=target.parent) as work:
        if not args.initrd_only:
            # QEMU 的 ARM64 載入器可直接解開 gzip 核心，保留原本的磁碟掛載順序。
            kernel = (runtime/'Image').read_bytes()
            if kernel[56:60] != b'ARMd':
                raise ValueError('需要未壓縮的 ARM64 核心')
            (target/'Image').write_bytes(gzip.compress(kernel,compresslevel=9,mtime=0))
            if args.android:
                run('python3', HERE.parents[1]/'scripts/android/pack-waydroid.py',
                    'pair',args.android.resolve(),Path(work)/'pair',
                    *(['--cluster-kib', '128'] if args.hardware and (args.hardware/'aos-audio-service').is_file()
                      else ['--angle-only'] if args.hardware else []))
                for part in ('system.qcow2','vendor.qcow2'):
                    (Path(work)/'pair'/part).rename(target/part)
            weston(runtime/'root.qcow2',target,Path(work),args.readelf)
        initrd(runtime/'boot',target,Path(work),args.hardware)
