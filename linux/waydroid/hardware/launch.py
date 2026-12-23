#!/usr/bin/python3 -I
"""用匿名通訊端連接客體與加速程序。任何一端關閉時由核心回收連線。"""
import os
from pathlib import Path
import socket
import subprocess
import sys


def memory_channel(folder, command, log):
    """僅接管本啟動器的標準裝置。QMP 使用匿名通訊端，不對外開放。"""
    device = 'virtio-balloon-pci,free-page-reporting=on'
    helper = folder / 'aos-memory'
    if (not (folder/'aos-audio-service').is_file() or not helper.is_file()
            or device not in command or '-m' not in command or '-qmp' in command
            or os.getenv('AGENTICOS_WAYDROID_DYNAMIC_MEMORY') == '0'):
        return None
    maximum = command[command.index('-m')+1]
    if not maximum.isdecimal() or not 1536 < int(maximum) <= 16384:
        return None
    host, guest = socket.socketpair()
    with host:
        subprocess.Popen([sys.executable, '-I', '-B', str(helper), maximum],
                         stdin=host, stdout=log, stderr=log)
    guest.set_inheritable(True)
    command[command.index(device)] += ',id=aosballoon,deflate-on-oom=on,guest-stats-polling-interval=2'
    command += ['-chardev', f'socket,id=aosmem,fd={guest.fileno()}', '-qmp', 'chardev:aosmem']
    return guest


def direct_boot(command):
    # 直接載入 Linux 核心時不需要 PXE 開機韌體。保留外部指定的網卡 ROM。
    if ('-kernel' in command and '-nic' in command
            and any('model=virtio-net-pci' in arg.split(',') for arg in command)
            and not any('romfile=' in arg for arg in command)):
        command.extend(['-global', 'virtio-net-pci.romfile='])


def media_channel(name, window=False):
    host, guest = socket.socketpair()
    if name == 'video':
        # 視窗模式同時回傳畫格。讓完整 1080p NV12 可排入通道，超過主機限制時沿用分段傳輸。
        sizes = (3 * 1024 * 1024, 512 * 1024) if window else (512 * 1024,)
        for endpoint, option in ((host, socket.SO_SNDBUF), (guest, socket.SO_RCVBUF)):
            for size in sizes:
                try:
                    if endpoint.getsockopt(socket.SOL_SOCKET, option) < size:
                        endpoint.setsockopt(socket.SOL_SOCKET, option, size)
                    break
                except OSError:
                    continue
    return host, guest


def main(command):
    folder = Path(__file__).resolve().parent
    if (folder/'aos-audio-service').is_file():
        direct_boot(command)
    if (folder/'aos-audio-service').is_file() and not any(
            arg.startswith('virtio-gpu-') for arg in command):
        command += ['-device', 'virtio-gpu-pci,xres=540,yres=960']
    if 'virtio-serial-pci' not in command:
        command += ['-device', 'virtio-serial-pci']
    log_path = os.environ.get('AGENTICOS_HW_LOG')
    log = open(log_path, 'ab') if log_path else sys.stderr
    window = any(arg.startswith('virtserialport,') and 'name=os.agentic.window' in arg.split(',')
                 for arg in command)
    channels = [memory_channel(folder, command, log)]
    # 切換視窗時，背景遊戲可能仍持有 EGLContext。備用通道收到 OPEN 才建立 Metal 資源。
    extra = ('gles1', 'gles2') if window and (folder/'aos-audio-service').is_file() else ()
    for name in ('video', 'audio', 'gles', 'ui0', 'ui1', 'ui2', 'ui3', 'ui4', 'ui5', *extra):
        binary = folder / ('aos-'+name if name in ('video','audio') else 'aos-gles')
        if not binary.is_file():
            continue
        args=[str(binary)]
        if name not in ('video','audio'):
            setting = folder / 'angle-dir'
            if not setting.is_file():
                continue
            angle = Path(setting.read_text().strip())
            if not angle.is_absolute() or not all((angle / lib).is_file() for lib in ('libEGL.dylib','libGLESv2.dylib')):
                continue
            args.extend((str(angle),name))
        host, guest = media_channel(name, window)
        child = subprocess.Popen(args, stdin=host, stdout=log, stderr=log)
        host.close()
        channels.append((child, guest))
        guest.set_inheritable(True)
        command += ['-chardev', f'socket,id={name},fd={guest.fileno()}',
                    '-device', f'virtserialport,chardev={name},name=os.agentic.{name}']
    os.execvp(command[0], command)


if __name__ == '__main__':
    main(sys.argv[1:])
