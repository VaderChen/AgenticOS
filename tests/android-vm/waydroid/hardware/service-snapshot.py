"""只在隔離測試用的 initrd 裡，為 Mac 視窗附加兩次 Android 服務與資源取樣。"""
import argparse
import gzip
import json
from pathlib import Path
import re
import subprocess
import tempfile


def build(source, target):
    here = Path(__file__).resolve().parent
    window = here.parents[3]/'linux/waydroid/window-session'
    with tempfile.TemporaryDirectory() as tmp:
        entry = Path(tmp)/'window-session'
        entry.write_bytes((here/'service-snapshot').read_bytes()+window.read_bytes())
        entry.chmod(0o644)
        subprocess.run(['sh','-n',entry],check=True)
        archive = subprocess.run(['cpio','-o','-H','newc','-R','0:0'],
                                 input=b'window-session\n',stdout=subprocess.PIPE,
                                 cwd=tmp,check=True)
        data = source.read_bytes()+gzip.compress(archive.stdout,mtime=0)
        with target.open('xb') as output:
            output.write(data)


def report(text):
    """依 PID 和啟動時間配對，避免將 PID 重用視為同一個程序的用量變化。"""
    samples = re.findall(r'^AOS_SAMPLE (\d+)\n(.*?)^AOS_SAMPLE_END$',text,re.M|re.S)
    if len(samples) != 2 or int(samples[0][0]) >= int(samples[1][0]):
        raise ValueError('需要兩次完整且依序排列的服務取樣')
    previous = {}
    result = []
    for stamp, block in samples:
        states = dict(re.findall(r'^AOS_STATE \[init\.svc\.([^\]]+)\]: \[([^\]]+)\]$',block,re.M))
        tasks = []
        for line in block.splitlines():
            if not line.startswith('AOS_TASK '):
                continue
            _, pid, start, ticks, pss, swap, dirty, name = line.split(maxsplit=7)
            if not (int(pss) or int(swap) or int(ticks)):
                continue
            key = pid, start
            delta = int(ticks)-previous[key] if key in previous else None
            previous[key] = int(ticks)
            tasks.append(dict(name=name,pid=int(pid),pss_kib=int(pss),swap_pss_kib=int(swap),
                              private_dirty_kib=int(dirty),ticks=int(ticks),delta_ticks=delta))
        if not states or not any(task['pss_kib'] for task in tasks):
            raise ValueError('缺少 init 服務狀態或程序 PSS')
        result.append(dict(seconds=int(stamp),states=states,
                           services=re.findall(r'^AOS_SERVICE (\S+)',block,re.M),
                           tasks=sorted(tasks,key=lambda row:-row['pss_kib'])))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path,help='原版 initrd，或搭配 --report 的 window.log')
    parser.add_argument('target',type=Path,help='新測試 initrd 或 JSON 報告')
    parser.add_argument('--report',action='store_true',help='由兩次完整取樣產生服務清單')
    args = parser.parse_args()
    if args.report:
        samples = report(args.source.read_text(errors='replace'))
        with args.target.open('x') as output:
            json.dump(samples,output,ensure_ascii=False,indent=2)
            output.write('\n')
    else:
        build(args.source, args.target)
