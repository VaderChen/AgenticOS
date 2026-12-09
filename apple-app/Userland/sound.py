"""將 Linux ALSA 的交錯 PCM 交給 Apple Audio Queue。"""

import ctypes as c
import errno
import mmap
import os
import select
import stat
import struct
import time

from unicorn import UC_PROT_READ, UC_PROT_WRITE

from native_memory import borrow_guest_buffers
from network import SocketWait


CONTROL = "/dev/snd/controlC0"
PLAYBACK = "/dev/snd/pcmC0D0p"
CAPTURE = "/dev/snd/pcmC0D0c"
PERIOD = 1024
CAPACITY = 4 * PERIOD
INFO = 0x20010163  # 交錯 mmap、顯式同步應用指標、區塊傳輸與原生 drain
MMAP_INTERLEAVED, RW_INTERLEAVED = 0, 3
SYNC_APPL, SYNC_AVAIL_MIN = 2, 4
OPEN, SETUP, PREPARED, RUNNING, XRUN, DRAINING = range(6)
PCM_VERSION, CTL_VERSION = 0x0002000F, 0x00020000


def require(condition, code=errno.EINVAL):
    if not condition:
        raise OSError(code, "ALSA PCM")


def ioctl(direction, group, command, size=0):
    return direction << 30 | size << 16 | ord(group) << 8 | command


def char_info(inode, minor):
    return os.stat_result((stat.S_IFCHR | 0o660, inode, 0, 1, 1000, 1000, 0, 0, 0, 0),
                          {"st_rdev": (116 << 8) | minor})


def pcm_info(capture):
    data = bytearray(288)
    stream = b"Capture" if capture else b"Playback"
    name = b"Apple PCM Input" if capture else b"Apple PCM Output"
    struct.pack_into("<i", data, 8, int(capture))
    struct.pack_into("<64s80s32siiII", data, 16, b"AgenticOS", name, stream, 0, 0, 1, 1)
    return data


class SoundControl:
    info = char_info(0xa000, 0)

    def ioctl(self, guest, _fd, _file, request, pointer):
        if request == ioctl(2, "U", 0, 4):
            guest.put(pointer, "<I", CTL_VERSION)
        elif request == ioctl(2, "U", 1, 376):
            card = struct.pack("<ii16s16s32s80s16x80s128s", 0, 0, b"AgenticOS", b"AppleAudio",
                               b"Apple Audio", b"AgenticOS Apple Audio", b"", b"")
            guest.uc.mem_write(pointer, card)
        elif request == ioctl(2, "U", 0x30, 4):
            device, = guest.get(pointer, "<i")
            guest.put(pointer, "<i", 0 if device < 0 else -1)
        elif request == ioctl(3, "U", 0x31, 288):
            device, subdevice, stream = guest.get(pointer, "<IIi")
            require(device == subdevice == 0 and stream in (0, 1), errno.ENOENT)
            guest.uc.mem_write(pointer, bytes(pcm_info(stream == 1)))
        elif request == ioctl(1, "U", 0x32, 4):
            index, = guest.get(pointer, "<i")
            require(index in (-1, 0))
        else:
            raise OSError(errno.ENOTTY, "ALSA control ioctl")
        return 0


class SoundCard:
    def __init__(self, modules):
        self.driver = None
        app = next((parent for parent in modules.parents if parent.suffix == ".app"), None)
        contents = app / "Contents" if app and (app / "Contents").is_dir() else app
        self.library = contents / "Frameworks/GuestAudio.framework/GuestAudio" if contents else None
        self.nodes = {}
        if self.library and self.library.is_file():
            self.nodes = {
                "/dev/snd": (("controlC0", stat.S_IFCHR, 0xa000), ("pcmC0D0p", stat.S_IFCHR, 0xa010),
                             ("pcmC0D0c", stat.S_IFCHR, 0xa018)),
                CONTROL: SoundControl(),
                "/proc/asound": (("cards", stat.S_IFREG, 0xa020), ("pcm", stat.S_IFREG, 0xa021)),
                "/proc/asound/cards": b" 0 [AgenticOS      ]: AppleAudio - Apple Audio\n                      AgenticOS Apple Audio\n",
                "/proc/asound/pcm": b"00-00: AgenticOS : Apple PCM : playback 1 : capture 1\n",
            }

    def stat(self, path):
        if self.nodes and path in (PLAYBACK, CAPTURE):
            return char_info(0xa018, 24) if path == CAPTURE else char_info(0xa010, 16)

    def open(self, path, flags):
        if self.driver is None:
            driver = c.CDLL(str(self.library))
            ptr, uint = c.c_void_p, c.c_uint
            for method, result, arguments in (
                ("input_authorized", c.c_int, ()),
                ("open", ptr, (uint, uint, uint, uint, c.c_int, c.c_bool, ptr)),
                ("start", c.c_int, (ptr,)),
                ("write", uint, (ptr, ptr, uint)),
                ("read", uint, (ptr, ptr, uint)),
                ("commit", c.c_int, (ptr, uint)),
                ("status", c.c_int, (ptr, c.POINTER(c.c_uint64))),
                ("drain", None, (ptr,)),
                ("close", None, (ptr,)),
            ):
                function = getattr(driver, "aos_audio_" + method)
                function.restype, function.argtypes = result, arguments
            self.driver = driver
        capture = path == CAPTURE
        if capture:
            require(self.driver.aos_audio_input_authorized(), errno.EACCES)
        return PcmStream(self.driver, flags, capture, self.stat(path))


def refine(guest, pointer, configure):
    # snd_pcm_hw_params 與 snd_interval，依 Linux AArch64 的 UAPI 位置存取。
    data = guest.uc.mem_read(pointer, 608)
    changed = 0

    def intersect(index, low, high):
        nonlocal changed
        offset = 260 + (index - 8) * 12
        minimum, maximum, flags = struct.unpack_from("<III", data, offset)
        require(not flags & 8)
        if flags & 4:
            minimum += bool(flags & 1)
            maximum -= bool(flags & 2)
        first, last = max(low, minimum), min(high, maximum)
        require(first <= last)
        if (first, last, 4) != (minimum, maximum, flags):
            changed |= 1 << index
        struct.pack_into("<III", data, offset, first, last, 4)
        return first, last

    for index, mask in enumerate(((1 << MMAP_INTERLEAVED) | (1 << RW_INTERLEAVED), 1 << 2, 1)):
        offset = 4 + index * 32
        original, = struct.unpack_from("<I", data, offset)
        mask &= original
        require(mask)
        if original != mask or any(data[offset + 4:offset + 32]):
            changed |= 1 << index
        struct.pack_into("<8I", data, offset, mask, 0, 0, 0, 0, 0, 0, 0)
    intersect(8, 16, 16)
    for index, frames in ((9, 8), (14, PERIOD), (18, CAPACITY)):
        low, high = intersect(index, frames * 2, frames * 4)
        intersect(10, (low + frames * 2 - 1) // (frames * 2), high // (frames * 2))
    channels, channels_max = intersect(10, 1, 2)
    for index, frames in ((9, 8), (14, PERIOD), (18, CAPACITY)):
        intersect(index, frames * 2 * channels, frames * 2 * channels_max)
    rate, rate_max = intersect(11, 8000, 96000)
    intersect(12, PERIOD * 1000000 // rate_max, PERIOD * 1000000 // rate)
    intersect(13, PERIOD, PERIOD)
    intersect(15, CAPACITY // PERIOD, CAPACITY // PERIOD)
    intersect(16, CAPACITY * 1000000 // rate_max, CAPACITY * 1000000 // rate)
    intersect(17, CAPACITY, CAPACITY)
    intersect(19, 0, 0)
    struct.pack_into("<IIIIIIQ", data, 512, 0, changed, INFO, 16, rate if rate == rate_max else 0, 1, 0)
    guest.uc.mem_write(pointer, bytes(data))
    access, = struct.unpack_from("<I", data, 4)
    if configure:
        require(rate == rate_max and channels == channels_max and access in (1, 1 << RW_INTERLEAVED))
    return rate, channels, access == 1


class PcmStream:
    def __init__(self, driver, flags, capture, info):
        self.driver = driver
        self.flags = flags & (3 | 0x800)
        self.capture = capture
        self.info = info
        self.reader, self.writer = os.pipe()
        os.set_blocking(self.reader, False)
        os.set_blocking(self.writer, False)
        self.native = None
        self.ring = None
        self.mapped_access = False
        self.rate = self.channels = 0
        self.state = OPEN
        self.threshold = CAPACITY
        self.avail_min = PERIOD
        self.boundary = 1 << 52

    def reset(self, state):
        if self.native:
            self.driver.aos_audio_close(self.native)
            self.native = None
        if state == OPEN:
            self.ring = None
            self.mapped_access = False
        self.state = state

    def close(self):
        self.reset(OPEN)
        if self.writer >= 0:
            os.close(self.writer)
            self.writer = -1

    def discard_signal(self, file):
        try:
            os.read(file.host, 4096)
        except BlockingIOError:
            pass

    def position(self):
        if not self.native:
            return 0, 0
        counters = (c.c_uint64 * 2)()
        status = self.driver.aos_audio_status(self.native, counters)
        if status < 0:
            self.state = XRUN
        elif status and self.state == DRAINING:
            self.state = SETUP
        return tuple(counters)

    def poll(self, file, events):
        self.discard_signal(file)
        written, completed = self.position()
        if self.state == XRUN:
            return select.POLLERR
        available = written - completed if self.capture else CAPACITY - (written - completed)
        if self.state in (PREPARED, RUNNING) and available >= self.avail_min:
            return events & (select.POLLIN if self.capture else select.POLLOUT)
        return 0

    def start(self):
        require(self.state == PREPARED)
        if self.capture:
            require(self.driver.aos_audio_input_authorized(), errno.EACCES)
        if self.driver.aos_audio_start(self.native):
            self.state = XRUN
            raise OSError(errno.EIO, "Apple Audio Queue")
        self.state = RUNNING

    def transfer(self, guest, fd, file, pointer, frames):
        self.discard_signal(file)
        written, completed = self.position()
        require(self.state != XRUN, errno.EPIPE)
        require(self.state in (PREPARED, RUNNING), errno.EINVAL)
        require(not self.mapped_access, errno.EINVAL)
        if not frames:
            return 0
        if self.capture and self.state == PREPARED:
            self.start()
        available = written - completed if self.capture else CAPACITY - (written - completed)
        count = min(frames, available)
        if not count:
            require(not self.flags & 0x800, errno.EAGAIN)
            raise SocketWait(fd, file, select.POLLIN, lambda: self.transfer(guest, fd, file, pointer, frames))
        size = count * self.channels * 2
        permission = UC_PROT_WRITE if self.capture else UC_PROT_READ
        transfer = self.driver.aos_audio_read if self.capture else self.driver.aos_audio_write
        with borrow_guest_buffers(guest.uc, ((pointer, size),), size, permission) as views:
            if views:
                address = c.c_char.from_buffer(views[0])
                try:
                    count = transfer(self.native, c.addressof(address), count)
                finally:
                    del address
            elif self.capture:
                data = c.create_string_buffer(size)
                count = transfer(self.native, data, count)
                guest.uc.mem_write(pointer, data.raw[:count * self.channels * 2])
            else:
                data = bytes(guest.uc.mem_read(pointer, size))
                count = transfer(self.native, c.c_char_p(data), count)
        if self.state == PREPARED and written + count >= self.threshold:
            self.start()
        return count

    def transfer_frames(self, guest, fd, file, pointer):
        _, source, frames = guest.get(pointer, "<qQQ")
        try:
            count = self.transfer(guest, fd, file, source, frames)
        except SocketWait:
            raise SocketWait(fd, file, select.POLLIN, lambda: self.transfer_frames(guest, fd, file, pointer))
        guest.put(pointer, "<q", count)
        return 0

    def map_buffer(self, offset, length, flags, protection):
        require(offset == 0 and self.ring is not None, errno.ENODEV)
        require(length <= len(self.ring) and flags & 3 == 1 and not protection & 4)
        return self.ring

    def commit(self, appl):
        require(self.state != XRUN, errno.EPIPE)
        require(self.state in (PREPARED, RUNNING) and appl < self.boundary)
        written, completed = self.position()
        require(self.state != XRUN, errno.EPIPE)
        app = completed if self.capture else written
        advance = (appl - app) % self.boundary
        require(advance <= CAPACITY)
        if advance:
            result = self.driver.aos_audio_commit(self.native, advance)
            require(result <= 0, errno.EPIPE)
            require(result == 0, errno.EINVAL)

    def sync_pointer(self, guest, pointer):
        flags, = guest.get(pointer, "<I")
        if self.mapped_access and not flags & SYNC_APPL and self.native:
            appl, = guest.get(pointer + 72, "<Q")
            self.commit(appl)
        if not flags & SYNC_AVAIL_MIN:
            avail, = guest.get(pointer + 80, "<Q")
            self.avail_min = max(1, min(avail, CAPACITY))
        written, completed = self.position()
        seconds, nanos = divmod(time.monotonic_ns(), 1000000000)
        app, hardware = (completed, written) if self.capture else (written, completed)
        guest.put(pointer + 8, "<I4xQqq", self.state, hardware % self.boundary, seconds, nanos)
        guest.put(pointer + 72, "<QQ", app % self.boundary, self.avail_min)

    def drain(self, guest, fd, file):
        self.discard_signal(file)
        written, completed = self.position()
        if self.state == PREPARED and written != completed:
            self.start()
        if self.state == RUNNING:
            self.state = DRAINING
            self.driver.aos_audio_drain(self.native)
        if self.state == DRAINING:
            require(not self.flags & 0x800, errno.EAGAIN)
            raise SocketWait(fd, file, select.POLLIN, lambda: self.drain(guest, fd, file))
        require(self.state in (SETUP, PREPARED), errno.EPIPE)
        if self.state == PREPARED:
            self.reset(SETUP)
        return 0

    def ioctl(self, guest, fd, file, request, pointer):
        if request == ioctl(2, "A", 0, 4):
            guest.put(pointer, "<I", PCM_VERSION)
        elif request == ioctl(2, "A", 1, 288):
            guest.uc.mem_write(pointer, bytes(pcm_info(self.capture)))
        elif request in (ioctl(1, "A", 2, 4), ioctl(1, "A", 3, 4), ioctl(1, "A", 4, 4)):
            guest.get(pointer, "<I")
        elif request in (ioctl(3, "A", 0x10, 608), ioctl(3, "A", 0x11, 608)):
            configure = request & 255 == 0x11
            rate, channels, mapped = refine(guest, pointer, configure)
            if configure:
                size = CAPACITY * channels * 2
                ring = mmap.mmap(-1, size, flags=mmap.MAP_SHARED) if mapped else None
                self.reset(SETUP)
                self.rate, self.channels = rate, channels
                self.mapped_access, self.ring = mapped, ring
        elif request == ioctl(3, "A", 0x13, 136):
            data = guest.uc.mem_read(pointer, 136)
            avail, _, threshold, _, _, _, boundary = struct.unpack_from("<7Q", data, 16)
            require(self.state != OPEN and boundary >= CAPACITY and boundary % CAPACITY == 0)
            self.avail_min, self.threshold, self.boundary = max(1, min(avail, CAPACITY)), threshold, boundary
        elif request == ioctl(3, "A", 0x23, 136):
            self.sync_pointer(guest, pointer)
        elif request == ioctl(2, "A", 0x32, 24):
            channel, = guest.get(pointer, "<I")
            require(self.mapped_access and channel < self.channels)
            guest.put(pointer, "<I4xqII", channel, 0, channel * 16, self.channels * 16)
        elif request in (ioctl(2, "A", 0x20, 152), ioctl(3, "A", 0x24, 152)):
            written, completed = self.position()
            data = bytearray(152)
            seconds, nanos = divmod(time.monotonic_ns(), 1000000000)
            app, hardware = (completed, written) if self.capture else (written, completed)
            delay = written - completed
            available = delay if self.capture else CAPACITY - delay
            struct.pack_into("<I4xqqqqQQqQQ", data, 0, self.state, 0, 0, seconds, nanos, app % self.boundary,
                             hardware % self.boundary, delay, available, CAPACITY)
            guest.uc.mem_write(pointer, bytes(data))
        elif request == ioctl(2, "A", 0x21, 8):
            written, completed = self.position()
            guest.put(pointer, "<q", written - completed)
        elif request == ioctl(0, "A", 0x22):
            self.position()
        elif request == ioctl(0, "A", 0x40):
            require(self.state != OPEN)
            self.reset(SETUP)
            address = c.addressof(c.c_ubyte.from_buffer(self.ring)) if self.ring is not None else None
            self.native = self.driver.aos_audio_open(self.rate, self.channels, PERIOD, CAPACITY, self.writer,
                                                      self.capture, address)
            require(self.native, errno.EIO)
            self.state = PREPARED
        elif request == ioctl(0, "A", 0x42):
            self.start()
        elif request in (ioctl(0, "A", 0x12), ioctl(0, "A", 0x43)):
            self.reset(OPEN if request & 255 == 0x12 else SETUP)
        elif request == ioctl(0, "A", 0x44):
            if self.capture:
                require(self.state != OPEN)
                self.reset(SETUP)
            else:
                return self.drain(guest, fd, file)
        elif request == (ioctl(2, "A", 0x51, 24) if self.capture else ioctl(1, "A", 0x50, 24)):
            return self.transfer_frames(guest, fd, file, pointer)
        else:
            raise OSError(errno.ENOTTY, "ALSA PCM ioctl")
        return 0
