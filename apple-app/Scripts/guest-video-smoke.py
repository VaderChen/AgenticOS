"""以相容層的實際客體記憶體介面測試兩種視訊格式與越界處理。"""
import errno
import struct
import sys
from contextlib import contextmanager
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from guest_video import VideoDevice


class Guest:
    def __init__(self):
        self.uc = self
        self.buffer = bytearray(7 << 20)

    def get(self, addr, fmt):
        return struct.unpack_from(fmt, self.buffer, addr)

    def mem_read(self, addr, size):
        return self.buffer[addr:addr + size]

    def mem_write(self, addr, data):
        self.buffer[addr:addr + len(data)] = data

    def mapped_with_permission(self, start, end, permission):
        return 0 <= start < end <= len(self.buffer)

    @contextmanager
    def borrow(self, uc, vectors, size, permission):
        start = vectors[0][0]
        yield [memoryview(self.buffer)[start:start+size]] if self.direct else None

    def exchange(self, device, src, dst, size, flags):
        struct.pack_into("<QQIIII", self.buffer, 0, src, dst, size, 640, 360, flags)
        return device.process(self, 0, self.borrow, 1, 2)


for codec in ("hevc", "h264"):
    guest = Guest()
    enc = VideoDevice(sys.argv[1], "/dev/agenticos-encode-" + codec)
    dec = VideoDevice(sys.argv[1], "/dev/agenticos-" + codec)
    try:
        assert guest.exchange(enc, 64, len(guest.buffer), 640*360*3, 3) == -errno.EFAULT
        assert guest.exchange(dec, 64, 64, 4194305, 0) == -errno.EINVAL
        for direct in (True, False):
            guest.direct = direct
            start = 1 << 20
            original = bytes((215, 36, 12)) if direct else bytes((12, 36, 215))
            guest.mem_write(64, original * (640 * 360))
            n = guest.exchange(enc, 64, start, 640*360*3, 3)
            assert n > 5 and guest.buffer[start] == (3 if codec == "hevc" else 2)
            assert guest.exchange(dec, start+1, 64, n-1, 1) == 0
            b, g, r, a = guest.buffer[64:68]
            assert not a and max(abs(i-j) for i,j in zip((r,g,b), original)) < 35
        print(codec, "客體直接記憶體、跨區複製與像素檢查通過")
    finally:
        enc.close()
        dec.close()
