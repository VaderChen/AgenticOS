"""僅供隔離的 QEMU 測試機使用。依序確認設定、進階與解析度選單。"""
import base64
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys


def select_quality(reader, output):
    with socket.socket(fileno=0) as port, port.makefile('rb') as stream:
        port.settimeout(300)
        for step in ('settings', 'advanced', '1080p60'):
            try:
                line = stream.readline(12 * 1024 * 1024)
                if not line.endswith(b'\n'):
                    raise ValueError('選單截圖不完整')
                png = base64.b64decode(line[:-1], validate=True)
                if png[:8] != b'\x89PNG\r\n\x1a\n' or png[16:24] != struct.pack('>II', 1920, 1080):
                    raise ValueError('預期 1920 × 1080 的選單截圖')
                path = output if step == '1080p60' else output.with_name(step + '.png')
                with path.open('xb') as f:
                    f.write(png)
                xy = subprocess.check_output([reader, path, step], timeout=15, text=True)
                x, y = map(int, xy.split())
                if not (400 <= x < 1904 and 116 <= y < 940):
                    raise ValueError('座標超出畫質選單')
            except (ValueError, OSError, subprocess.SubprocessError):
                port.sendall(b'cancel\n')
                raise
            port.sendall(f'{x} {y}\n'.encode())


def launch(reader, output, command):
    host, guest = socket.socketpair()
    with host:
        subprocess.Popen([sys.executable, '-I', '-B', __file__, '--select', reader, output], stdin=host)
    guest.set_inheritable(True)
    if 'virtio-serial-pci' not in command:
        command.extend(['-device', 'virtio-serial-pci'])
    command.extend(['-chardev', f'socket,id=quality,fd={guest.fileno()}',
                    '-device', 'virtserialport,chardev=quality,name=os.agentic.quality'])
    os.execvp(command[0], command)


if __name__ == '__main__':
    if sys.argv[1] == '--select':
        select_quality(sys.argv[2], Path(sys.argv[3]))
    else:
        launch(sys.argv[1], sys.argv[2], sys.argv[3:])
