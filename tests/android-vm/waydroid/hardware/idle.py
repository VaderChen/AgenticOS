"""以獨立的 Metal 緩衝區檢查閒置回收、分段讀取和舊版完整畫格相容性。"""
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time


def verify(folder):
    width, height = 1920, 1080
    angle = (folder/'angle-dir').read_text().strip()
    parent, peer = socket.socketpair()
    with parent, peer, tempfile.TemporaryFile() as log:
        proc = subprocess.Popen([folder/'aos-gles', angle, 'test'], stdin=peer, stderr=log)
        peer.close()
        parent.settimeout(8)

        def read(size):
            data = parent.recv(size, socket.MSG_WAITALL)
            assert len(data) == size
            return data

        def request(op, *args):
            data = struct.pack('<Q16I', 1, 0x324c4741, op, 0, *args, *([0]*(13-len(args))))
            parent.sendall(data[:5])
            time.sleep(.005)
            parent.sendall(data[5:])
            status, size = struct.unpack('<II', read(8))
            assert size <= width * height * 4
            return status, read(size) if size else b''

        def rss():
            return int(subprocess.check_output(['/bin/ps','-p',str(proc.pid),'-o','rss=']))

        try:
            status, renderer = request(1, width, height, 3)
            assert status == 1 and b'Metal' in renderer
            status, old = request(2)
            assert status == 1 and len(old) == width * height * 4
            before = rss()
            time.sleep(6)
            after = rss()
            status, new = request(2)
            assert status == 1 and new == old
            request(3)
            parent.close()
            assert proc.wait(timeout=5) == 0
            log.seek(0)
            assert b'AOS_GL idle_bytes=' in log.read()
            print(f'Metal 閒置前 RSS {before} KiB，閒置後 {after} KiB，恢復後畫格相同')
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait()


if __name__ == '__main__':
    verify(Path(sys.argv[1]).resolve())
