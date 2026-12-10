"""Linux ARM64 的 fbdev 與 evdev 使用者空間裝置。"""

import ctypes
import errno
import mmap
import struct


class Framebuffer:
    variable_info = 0x4600
    fixed_info = 0x4602
    pan_display = 0x4606
    shared_present = 0x401846E0
    fifo_present = 0x401846E1

    def __init__(self, path, width, height, present=None, surface=0):
        self.width = width
        self.height = height
        self.stride = width * 4
        self.size = self.stride * height
        self.mapping_size = (self.size + 4095) & ~4095
        self.memory = None
        if surface:
            # 原生工作階段持有共享 Metal 緩衝區，直到 Linux 執行緒結束。
            self.address = surface
        else:
            if present is not None:
                self.memory = mmap.mmap(-1, self.mapping_size)
            else:
                with path.open("w+b") as output:
                    output.truncate(self.mapping_size)
                    self.memory = mmap.mmap(output.fileno(), self.mapping_size)
            self.address = ctypes.addressof(ctypes.c_char.from_buffer(self.memory))
        self.present = present
        self.apple_host = present is not None
        self.refresh = 0

    def flip(self, overlap):
        if self.present is not None:
            return self.present(self.address, overlap)

    def flip_shared(self, address, length, offset, stride, fifo):
        if self.present is not None:
            return self.present(address, False, length, offset, stride, fifo)
        # AppKit 從原有的 fbdev 檔案更新畫面。
        source = address + offset
        if stride == self.stride:
            ctypes.memmove(self.address, source, self.size)
        else:
            for row in range(self.height):
                ctypes.memmove(self.address + row * self.stride, source + row * stride, self.stride)
        return 0

    def ioctl(self, request, _argument):
        if request == self.variable_info:
            # struct fb_var_screeninfo。XRGB8888 與虛擬解析度和實體解析度一致。
            fields = [self.width, self.height, self.width, self.height, 0, 0, 32, 0,
                      16, 8, 0, 8, 8, 0, 0, 8, 0, 0, 0, 0, 0, 0,
                      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
            if self.refresh:
                fields[25] = round(10 ** 15 / (self.width * self.height * self.refresh))
            return struct.pack("<40I", *fields)
        if request == self.fixed_info:
            # ARM64 的 unsigned long 為 8 bytes，line_length 位於 offset 48。
            info = bytearray(80)
            struct.pack_into("<16s", info, 0, b"AgenticOS fbdev")
            struct.pack_into("<I", info, 24, self.size)
            struct.pack_into("<I", info, 36, 2)  # FB_VISUAL_TRUECOLOR
            struct.pack_into("<I", info, 48, self.stride)
            return info
        if request == 0x46e4 and self.apple_host:
            return b""
        if request == 0x4611:  # FBIOBLANK
            return b""
        raise OSError(errno.ENOTTY, "fbdev ioctl")


class InputDevice:
    def __init__(self, width, height):
        self.width = width
        self.height = height
        self.pending = bytearray()
        self.down = False

    def ioctl(self, request, _argument):
        size = (request >> 16) & 0x3fff
        command = request & 0xff
        if (request >> 8) & 255 != ord("E") or not size:
            raise OSError(errno.ENOTTY, "evdev ioctl")
        if command == 1:
            return struct.pack("<I", 0x010001)
        if command == 6:
            return b"AgenticOS AppKit keyboard and pointer\0"[:size]
        if command in (0x40, 0x41):  # EVIOCGABS(ABS_X / ABS_Y)
            limit = self.width if command == 0x40 else self.height
            return struct.pack("<6i", 0, 0, limit - 1, 0, 0, 1)
        keys = {0x20: (0, 1, 2, 3), 0x21: (*range(1, 113), 125, 126, 272, 273),
                0x22: (8,), 0x23: (0, 1)}
        if command not in keys:
            raise OSError(errno.ENOTTY, "evdev ioctl")
        bits = bytearray(size)
        for code in keys[command]:
            index, bit = divmod(code, 8)
            if index < size:
                bits[index] |= 1 << bit
        return bits

    def report(self, events):
        for kind, code, value in (*events, (0, 0, 0)):
            self.pending.extend(struct.pack("<qqHHi", 0, 0, kind, code, value))

    def pointer(self, x, y, down):
        events = [(3, 0, x), (3, 1, y)]
        if down != self.down:
            events.append((1, 272, int(down)))
        self.down = down
        self.report(events)

    def read(self, count):
        count = min(count, len(self.pending)) // 24 * 24
        if not count:
            raise BlockingIOError(errno.EAGAIN, "evdev read")
        data = self.pending[:count]
        del self.pending[:count]
        return data
