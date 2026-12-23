"""產生只用 ANGLE 與 pastel 的 ARM64 專用 vendor 副本。"""
from pathlib import Path
import argparse
import re
import shutil
import subprocess
import tempfile

def run(*cmd, **kwargs):
    return subprocess.run(cmd, check=True, **kwargs)

def clear_free(img):
    # macOS 上 discard 不一定能對一般檔案打洞，逐一核對 ext4 配置狀態。
    def query(command):
        return subprocess.check_output(['debugfs','-R',command,img],text=True)
    info = query('stats')
    def value(field):
        return int(re.search('^'+field+r':\s+(\d+)', info, re.M)[1])
    count, size = value('Block count'), value('Block size')
    if count * size != img.stat().st_size or size != 4096:
        raise ValueError('不支援的 ext4 分區配置')
    rows = query('testb 1 '+str(count-1)).splitlines()
    free = [index for index, row in enumerate(rows,1) if row==f'Block {index} not in use']
    if len(rows)!=count-1 or len(free)!=value('Free blocks'):
        raise ValueError('空白區塊數量不符')
    with img.open('r+b') as f:
        for index in free:
            f.seek(index*size)
            f.write(bytes(size))
    run('e2fsck','-fn',img)


def trim(source, target):
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    with tempfile.TemporaryDirectory(dir=target.parent) as work:
        img = Path(work)/'vendor.img'
        shutil.copyfile(source,img)
        def files(path):
            rows = subprocess.check_output(['debugfs','-R','ls -p /lib64'+path,img],text=True)
            return {line.split('/')[5] for line in rows.splitlines() if line.startswith('/')}
        hw = files('/hw')
        egl = files('/egl')
        if 'vulkan.pastel.so' not in hw or not {'libEGL_angle.so','libGLESv2_angle.so'} <= egl:
            raise ValueError('缺少必需的軟體備援')
        remove = ['hw/'+f for f in sorted(hw) if f.startswith('vulkan.') and f!='vulkan.pastel.so']
        remove += ['egl/'+f for f in sorted(egl) if f.endswith('_mesa.so')]
        remove += ['libLLVM22.so','libgallium_dri.so','dri_gbm.so']
        for name in remove:
            if not name.replace('.','').replace('/','').replace('_','').isalnum() or '..' in name:
                raise ValueError(name)
        run('debugfs','-w','-f','-',img,input=''.join('rm /lib64/'+f+'\n' for f in remove),text=True)
        remaining = files('') | {'hw/'+f for f in files('/hw')} | {'egl/'+f for f in files('/egl')}
        if remaining.intersection(remove):
            raise RuntimeError('移除未完成')
        for command in [['e2fsck','-fy'],['resize2fs','-M'],['e2fsck','-f','-y','-E','discard'],['e2fsck','-fn']]:
            status = subprocess.run([*command,img]).returncode
            if status and not (command[0]=='e2fsck' and '-fn' not in command and status==1):
                raise RuntimeError(command)
        clear_free(img)
        img.rename(target)

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path)
    parser.add_argument('target',type=Path)
    args=parser.parse_args()
    trim(args.source,args.target)
