#!/usr/bin/env python3
"""從獨立 QEMU 測試已安裝程式、桌面捷徑和同機切換。畫格僅計數，不存影像。"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import select
import socket
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[3]
BRIDGE = ROOT/'apple-app/Userland/waydroid.py'
STORE = 'com.android.vending'


def shortcuts(desktop):
    result = {}
    for path in desktop.glob('*.android'):
        if path.is_symlink() or not path.is_file() or path.stat().st_size > 37128:
            continue
        data = path.read_bytes().split(b'\n', 2)
        if len(data) == 3 and data[0] == b'AOSAPP1' and len(data[2]) == 96*96*4 and any(data[2][3::4]):
            result[data[1].decode('ascii')] = path
    return result


def verify(home, environment, packages, switch, online):
    profile = hashlib.sha256(os.fsencode(environment)).hexdigest()
    folder = home/'profiles'/profile
    if not (folder/'data.qcow2').is_file():
        raise ValueError('請指定已建立 Android 資料磁碟的測試環境')
    guest = environment/'linux-root'
    desktop = guest/'home/agenticos/Desktop'
    if desktop.resolve() != desktop or not guest.is_dir():
        raise ValueError('桌面目錄有誤')
    desktop.mkdir(exist_ok=True,mode=0o700)
    env = {'PATH':'/usr/bin:/bin','TMPDIR':'/tmp','AGENTICOS_ANDROID_DESKTOP':str(desktop)}
    fonts = guest/'usr/share/fonts/android'
    if fonts.is_dir() and fonts.resolve() == fonts:
        env['AGENTICOS_WINDOW_FONTS'] = str(fonts)
    log = folder/'window.log'
    def report():
        return log.read_text(errors='replace') if log.exists() else ''
    first = STORE
    with tempfile.TemporaryFile() as source:
        source.write(b'AOSAPP1\n'+first.encode()+b'\n')
        source.seek(0)
        client, worker = socket.socketpair()
        child = subprocess.Popen(['/usr/bin/python3','-I','-B',BRIDGE,home,str(source.fileno()),'.android',
                                  'online' if online else 'offline','zh-TW',profile], stdin=worker,
                                 pass_fds=(source.fileno(),),env=env)
        worker.close()
        start = time.monotonic()
        current, frames, switched = first, 0, False
        try:
            client.settimeout(15)
            def receive(size):
                buf = bytearray(size)
                view = memoryview(buf)
                while view:
                    n = client.recv_into(view)
                    if not n:
                        raise EOFError("畫格傳輸中斷")
                    view = view[n:]
                return buf
            with client:
                while time.monotonic()-start < 105:
                    if not select.select([client],[],[],.25)[0]:
                        if child.poll() is not None:
                            raise RuntimeError('提前結束')
                    else:
                        header = receive(20)
                        if len(header) != 20:
                            raise RuntimeError('通道提前關閉')
                        kind, _, _, w, h = struct.unpack('<5I',header)
                        if kind in (2,10):
                            if not (1<=w<=2160 and 1<=h<=2160) or len(receive(w*h*4)) != w*h*4:
                                raise ValueError('畫格大小有誤')
                        elif kind == 4:
                            frames += 1
                        elif kind != 1:
                            raise ValueError('通道回報錯誤 '+str(kind))
                    if not frames:
                        continue
                    text = report()
                    if 'catalog=' not in text or ' package='+current+'\n' not in text:
                        continue
                    found = shortcuts(desktop)
                    if not set([first,*packages]+([switch] if switch else [])) <= found.keys():
                        continue
                    if not switched and switch:
                        raw = switch.encode('ascii')
                        client.sendall(struct.pack('<5I',7,len(raw),0,0,0)+raw)
                        switched, current, frames = True, switch, 0
                        continue
                    if frames >= 2:
                        print('清單及圖示',len(found),'指定套件',len(packages),'同機切換',switched, flush=True)
                        break
                else:
                    raise TimeoutError('應用程式、清單或切換尚未就緒')
        finally:
            client.close()
            try:
                child.wait(timeout=28)
            except subprocess.TimeoutExpired:
                child.terminate()
                child.wait(timeout=24)
    text = report()
    if child.returncode or text.count('QEMU_PID ')!=1 or 'QEMU_EXIT 0' not in text or 'closed neon=true' not in text:
        raise RuntimeError('硬體加速、視窗或關機檢查未通過')
    print('已正常關機',re.search(r'closed neon=true.*',text)[0])


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('runtime',type=Path)
    ap.add_argument('environment',type=Path)
    ap.add_argument('--online',action='store_true')
    ap.add_argument('--switch')
    ap.add_argument('--expect',nargs='*',default=[])
    args=ap.parse_args()
    verify(args.runtime.resolve(),args.environment.resolve(),args.expect,args.switch,args.online)
