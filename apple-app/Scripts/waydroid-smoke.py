#!/usr/bin/env python3
"""在隔離的 Mac 桌面依實際面板尺寸測試套件圖示、轉向、關窗和重新開啟。"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]


def android_frame(width, height, landscape):
    # 測試桌面採預設底部 Dock 和頂端狀態列。與 desktop_policy/windows.rs
    # 的 Android 等比框及 windows.c 的轉向規則一致，標題按鈕本身不放大。
    area = height - 28 - 80
    unit = min((area-40)//16, (width-4)//9, 60)
    if unit < 20:
        raise ValueError('桌面過小，無法操作 Android 標題列')
    w, h = (16*unit, 9*unit) if landscape else (9*unit, 16*unit)
    return (width-w-4)//2, 28 + (area-h-40)//2, w+4, h+40


def title_controls(frame):
    x, y, w, _ = frame
    return f'{x+w-171} {y+17}', f'{x+w-24} {y+17}'


def run(out, packages, online, switch, playback=False, hardware=False, idle_seconds=0, quality_reader=None):
    android16 = (ROOT / 'build/waydroid-apps/runtime/aos-audio-service').is_file()
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    for i, package in enumerate(packages, 1):
        suffix = package.suffix.lower()
        if suffix not in ('.apk', '.xapk', '.android'):
            raise ValueError('只接受 APK、XAPK 或 Android 捷徑')
        shutil.copyfile(package, out / f'{i} {package.stem[:40]}{suffix}')
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_PHASE='waydroid-a',
               AGENTICOS_NATIVE_SMOKE_ROOT=str(out), AGENTICOS_WAYDROID_NETWORK=str(int(online)))
    with (out / 'app.log').open('wb') as log:
        app = subprocess.Popen([ROOT / 'apple-app/Waydroid.command'], env=env,
                               stdout=log, stderr=subprocess.STDOUT)
    control = out / 'input'

    def wait(test, timeout=15):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if test():
                return
            if app.poll() is not None:
                raise RuntimeError('測試 App 提早結束')
            time.sleep(.15)
        raise TimeoutError('等待桌面或 Android 回覆逾時')

    def send(command):
        wait(lambda: not control.exists())
        temp = out / 'input.tmp'
        temp.write_text(str(command))
        temp.replace(control)
        wait(lambda: not control.exists())

    def capture(number):
        send(number)
        wait(lambda: (out / f'desktop-{number}.png').is_file())

    def choose_quality():
        # 選單列數與排序會因 YouTube 版本和環境而異。
        for index, step in enumerate(('settings', 'advanced', '1080p60')):
            for attempt in range(4):
                shot = 10 + index*4 + attempt
                capture(shot)
                result = subprocess.run([quality_reader, out/f'desktop-{shot}.png', step],
                                        timeout=12, text=True, stdout=subprocess.PIPE)
                if result.returncode != 1:
                    result.check_returncode()
                    break
                time.sleep(.6)
            else:
                raise RuntimeError(f'未找到畫質選項 {step}')
            x, y = map(int, result.stdout.split())
            left, top, w, h = portrait
            if not (left+9 <= x < left+w-9 and top+(h+32)//2 <= y < top+h-28):
                raise RuntimeError('畫質選項超出影片選單')
            send(f'{x} {y}')
            time.sleep(.8)

    def read(path):
        return path.read_text(errors='replace') if path.is_file() else ''

    try:
        wait(lambda: any('desktop_first_present_ms' in read(p)
                         for p in out.glob('Environments/*/desktop.log')), 65)
        desktop, = out.glob('Environments/*/desktop.log')
        profile = hashlib.sha256(os.fsencode(desktop.parent.resolve())).hexdigest()
        window = ROOT / 'build/waydroid-apps/runtime/profiles' / profile / 'window.log'
        host_log = window.with_name('hardware.log')
        time.sleep(12)
        capture(1)
        with (out/'desktop-1.png').open('rb') as frame:
            frame.seek(16)
            dimensions = struct.unpack('>II', frame.read(8))
        portrait = android_frame(*dimensions, False)
        rotate, close = title_controls(portrait)
        restore, close_wide = title_controls(android_frame(*dimensions, True))
        if window.exists():
            raise RuntimeError('讀取預覽不應啟動 Android')
        for i in range(len(packages)):
            old = read(window).splitlines()[:1]
            for _ in range(2):
                send(f'64 {312+i*83}')
            wait(lambda: read(window).startswith('QEMU_PID ') and read(window).splitlines()[:1] != old, 12)
            def phase(marker):
                wait(lambda: marker in read(window) or 'QEMU_EXIT' in read(window), 185 if android16 else 86)
                if marker not in read(window):
                    raise RuntimeError('沒有觀察到 ' + marker)
            def settle(count, delay):
                if hardware:
                    wait(lambda: read(host_log if host_log.is_file() else window).count(
                        'AOS_VT codec=HEVC decoded=12') >= count, 45 if android16 else 20)
                    if android16:
                        wait(lambda: read(window).count('AOS_WINDOW presented=')>=count, 12)
                    time.sleep(.8)
                else:
                    time.sleep(delay)
            phase('surface=540x960')
            if playback:
                phase('PLAY_BEGIN')
                if quality_reader:
                    phase('HD_MENU')
                    choose_quality()
                for number,marker in enumerate(('PLAY_SAMPLE=3 ', 'PLAY_SAMPLE=8 ', 'PLAY_DONE'),2):
                    phase(marker)
                    capture(number)
                send(close)
            else:
                settle(1,6)
                if idle_seconds:
                    time.sleep(idle_seconds)
                capture(10*i+2)
                phase('AOS_FONTS=agenticos')
                phase('icon=96x96')
                send(rotate)
                phase('surface=960x540')
                settle(2,2)
                capture(10*i+3)
                # 第一個橫向關閉，下一個必須能從原始直向大小開啟。
                if i or len(packages)==1:
                    send(restore)
                    wait(lambda: read(window).count('surface=540x960')==2)
                    settle(3,2)
                    capture(10*i+4)
                    if switch:
                        folder = desktop.parent / 'linux-root/home/agenticos/Desktop'
                        def open_item(item):
                            items = sorted(p for p in folder.iterdir() if not p.name.startswith('.'))
                            index = items.index(item)
                            if index > 3:
                                raise RuntimeError('測試桌面第一欄已滿')
                            for _ in range(2):
                                send(f'64 {312+83*index}')
                        before = read(window).splitlines()[0]
                        original = read(window).split(' package=')[-1].splitlines()[0]
                        open_item(folder/'Google Play.android')
                        phase(' package=com.android.vending')
                        phase('catalog=')
                        def shortcuts():
                            return [p for p in folder.glob('*.android') if p.read_bytes().startswith(
                                b'AOSAPP1\n'+original.encode('ascii')+b'\n')]
                        wait(lambda: len(shortcuts())==1)
                        time.sleep(1.5)
                        open_item(shortcuts()[0])
                        wait(lambda: read(window).count(' package='+original+'\n')==2)
                        if read(window).splitlines()[0] != before:
                            raise RuntimeError('切換時意外重啟了 QEMU')
                        print('同一台 QEMU 已切換至 Play 商店，並透過捷徑切回原程式',flush=True)
                        time.sleep(3)
                        capture(5)
                    send(close)
                else:
                    send(close_wide)
            phase('QEMU_EXIT 0')
            if 'neon=true' not in read(window):
                raise RuntimeError('視窗尚未使用 NEON')
            report = out / f'window-{i+1}.log'
            shutil.copyfile(window, report)
            if host_log.is_file():
                with host_log.open('rb') as src, report.open('ab') as dst:
                    dst.write(b'\n')
                    shutil.copyfileobj(src, dst)
            checks='影片取樣' if playback else '圖示、共用字型、方向切換'
            print(f'套件 {i+1} 已驗證{checks}及正常關機', flush=True)
            time.sleep(.8)
        shutil.copyfile(desktop, out / 'desktop.log')
    finally:
        if app.poll() is None:
            try:
                send('end')
                app.wait(timeout=15)
            except (TimeoutError, RuntimeError, subprocess.TimeoutExpired):
                if app.poll() is None:
                    app.terminate()
                    app.wait(timeout=10)
    if app.returncode:
        raise RuntimeError('測試 App 結束異常')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--hardware', action='store_true', help='使用硬體測試 APK，每次旋轉都等待影片解碼完成')
    parser.add_argument('--idle-seconds', type=int, default=0, help='第一次硬解後暫停操作，量測記憶體回收')
    parser.add_argument('--playback', action='store_true', help='搭配暫存的播放測試 initrd 驗證 YouTube')
    parser.add_argument('--quality-reader', type=Path, help='搭配 --full-hd 測試映像使用已編譯的 quality.swift')
    parser.add_argument('--online', action='store_true')
    parser.add_argument('--switch', action='store_true', help='在單一套件的離線測試中額外驗證 Play 和同機切換')
    parser.add_argument('output', type=Path)
    parser.add_argument('packages', type=Path, nargs='+')
    args = parser.parse_args()
    if len(args.packages) > 2:
        parser.error('請指定一或兩份可在 ARM64 安裝的測試套件')
    if args.switch and (args.online or len(args.packages)!=1):
        parser.error('同機切換僅適用一份離線測試套件')
    if args.playback and (not args.online or len(args.packages)!=1):
        parser.error('影片取樣需指定 --online 和一份 YouTube 套件')
    if args.quality_reader and not args.playback:
        parser.error('畫質辨識需搭配 --playback')
    if args.hardware and (args.online or args.switch or len(args.packages)!=1):
        parser.error('硬體測試限一份離線測試 APK')
    if args.idle_seconds and (not args.hardware or not 1 <= args.idle_seconds <= 600):
        parser.error('閒置取樣需搭配 --hardware，範圍為 1 到 600 秒')
    run(args.output.resolve(), args.packages, args.online, args.switch, args.playback, args.hardware,
        args.idle_seconds, args.quality_reader.resolve() if args.quality_reader else None)
