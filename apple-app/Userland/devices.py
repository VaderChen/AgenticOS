"""Linux ARM64 的 fbdev 與 evdev 使用者空間裝置。"""

import ctypes
import errno
import mmap
import struct


class FramebufferSurface:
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


class Framebuffer:
    variable_info = 0x4600
    fixed_info = 0x4602
    pan_display = 0x4606
    shared_present = 0x401846E0
    fifo_present = 0x401846E1
    pending_info = 0x800846E2
    finish_mode = 0x400446E3
    vblank_info = 0x801046E5
    pending_offset = 4096

    def __init__(self, path, width, height, present=None, surface=0, create_surface=None):
        self.path = path
        self.staging_path = path.with_name(".framebuffer-next.bin")
        self.active = FramebufferSurface(path, width, height, present, surface)
        self.create_surface = create_surface
        self.pending = None
        self.refresh = 0

    @property
    def width(self):
        return self.active.width

    @property
    def height(self):
        return self.active.height

    @property
    def stride(self):
        return self.active.stride

    def stage(self, width, height):
        if self.active.present is None:
            self.pending = FramebufferSurface(self.staging_path, width, height)
        else:
            present, address = self.create_surface(width, height)
            self.pending = FramebufferSurface(None, width, height, present, address)

    def finish(self, apply):
        if apply:
            if self.pending.present is None:
                self.staging_path.replace(self.path)
            self.active = self.pending
        elif self.pending.present is None:
            self.staging_path.unlink(missing_ok=True)
        self.pending = None

    def flip(self, overlap):
        surface = self.active
        if surface.present is not None:
            return surface.present(surface.address, overlap)

    def flip_shared(self, address, length, offset, stride, fifo, metal_import):
        surface = self.active
        if surface.present is not None:
            return surface.present(address, False, length, offset, stride, fifo, metal_import)
        # AppKit 從原有的 fbdev 檔案更新畫面。
        source = address + offset
        if stride == self.stride:
            ctypes.memmove(surface.address, source, surface.size)
        else:
            for row in range(self.height):
                ctypes.memmove(surface.address + row * self.stride, source + row * stride, self.stride)
        return 0

    def ioctl(self, request, _argument):
        if request == self.vblank_info and self.active.present is not None:
            if not self.refresh:
                return bytes(16)
            # 提前四分之一個更新週期，讓繪圖與合成在上屏前完成。
            lead = max(1, 250_000 // self.refresh)
            return struct.pack("<QII", self.active.present(), self.refresh, lead)
        if request == 0x46E4 and self.active.present is not None:
            return b""  # App 支援離開全螢幕。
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
            struct.pack_into("<I", info, 24, self.active.size)
            struct.pack_into("<I", info, 36, 2)  # FB_VISUAL_TRUECOLOR
            struct.pack_into("<I", info, 48, self.stride)
            return info
        if request == 0x4611:  # FBIOBLANK
            return b""
        raise OSError(errno.ENOTTY, "fbdev ioctl")


class InputDevice:
    # ARM64 evdev 的 ABS_X、ABS_Y 與 SYN_REPORT。最後 24 個零位元組是同步事件。
    _motion_report = struct.Struct("<16xHHi16xHHi24x")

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

    def pointer(self, x, y, down, secondary=False):
        if down == self.down and not secondary:
            self.pending.extend(self._motion_report.pack(3, 0, x, 3, 1, y))
            return
        events = [(3, 0, x), (3, 1, y)]
        if down != self.down:
            events.append((1, 272, int(down)))
        self.down = down
        if secondary:
            events.extend(((1, 273, 1), (1, 273, 0)))
        self.report(events)

    def read(self, count):
        count = min(count, len(self.pending)) // 24 * 24
        if not count:
            raise BlockingIOError(errno.EAGAIN, "evdev read")
        data = self.pending[:count]
        del self.pending[:count]
        return data
