"""將 Linux ALSA 的交錯 PCM 交給 Apple Audio Queue。"""

import ctypes as c
import errno
import json
import mmap
import os
import select
import stat
import struct
import time
from weakref import WeakSet

from unicorn import UC_PROT_READ, UC_PROT_WRITE

from audio_routes import AudioRoutes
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


def pcm_info(capture, label):
    data = bytearray(288)
    stream = b"Capture" if capture else b"Playback"
    name = label.encode()[:79].decode(errors="ignore").encode()
    struct.pack_into("<i", data, 8, int(capture))
    struct.pack_into("<64s80s32siiII", data, 16, b"AgenticOS", name, stream, 0, 0, 1, 1)
    return data


class SoundControl:
    info = char_info(0xa000, 0)
    elements = ((1, b"Master Playback Volume", 2, 100), (2, b"Master Playback Switch", 1, 1))

    def __init__(self, card):
        self.card = card

    @staticmethod
    def element_id(number, name):
        return struct.pack("<IIII44sI", number, 2, 0, 0, name, 0)

    def mixer(self, guest, request, pointer):
        if request == ioctl(3, "U", 0x10, 80):
            offset, capacity, _, _, destination = guest.get(pointer, "<IIIIQ")
            listed = self.elements[offset:offset+capacity]
            guest.put(pointer + 8, "<II", len(listed), len(self.elements))
            if listed:
                guest.uc.mem_write(destination, b"".join(self.element_id(number, name) for number, name, _, _ in listed))
            return 0
        number, interface, _, _, name, index = guest.get(pointer, "<IIII44sI")
        element = next((entry for entry in self.elements if
                        (entry[0] == number if number else interface == 2 and not index and
                         entry[1] == name.split(b"\0", 1)[0])), None)
        require(element is not None, errno.ENOENT)
        number, name, kind, maximum = element
        identifier = self.element_id(number, name)
        if request == ioctl(3, "U", 0x11, 272):
            limits = struct.pack("<qqq", 0, maximum, 1)
            guest.uc.mem_write(pointer, identifier + struct.pack("<IIIi", kind, 3, 1, 0) + limits.ljust(192, b"\0"))
            return 0
        value = self.card.volume if number == 1 else self.card.enabled
        if request == ioctl(3, "U", 0x13, 1224):
            previous = value
            value, = guest.get(pointer + 72, "<q")
            require(0 <= value <= maximum)
            self.card.set_mixer(number, value)
        guest.uc.mem_write(pointer, identifier)
        guest.put(pointer + 72, "<q", value)
        return int(value != previous) if request & 255 == 0x13 else 0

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
            label = self.card.capture if stream else self.card.output
            require(label, errno.ENOENT)
            guest.uc.mem_write(pointer, bytes(pcm_info(stream == 1, label)))
        elif request == ioctl(1, "U", 0x32, 4):
            index, = guest.get(pointer, "<i")
            require(index in (-1, 0))
        elif self.card.output and request in (ioctl(3, "U", 0x10, 80), ioctl(3, "U", 0x11, 272),
                                             ioctl(3, "U", 0x12, 1224), ioctl(3, "U", 0x13, 1224)):
            return self.mixer(guest, request, pointer)
        else:
            raise OSError(errno.ENOTTY, "ALSA control ioctl")
        return 0


class SoundCard:
    def __init__(self, modules, profile=None):
        self.routes = AudioRoutes(profile or modules, self.enumerate_devices)
        self.driver = None
        app = next((parent for parent in modules.parents if parent.suffix == ".app"), None)
        contents = app / "Contents" if app and (app / "Contents").is_dir() else app
        library = contents / "Frameworks/GuestAudio.framework/GuestAudio" if contents else None
        self.library = library if library and library.is_file() else None
        self.nodes = {}
        self.output = self.capture = ""
        self.volume = 100
        self.enabled = 1
        self.streams = WeakSet()
        self.route_expires = 0

    def connect(self):
        if self.driver is not None:
            return
        driver = c.CDLL(str(self.library))
        ptr, uint = c.c_void_p, c.c_uint
        for method, result, arguments in (
            ("input_authorized", c.c_int, ()),
            ("request_input", None, ()),
            ("routes", c.c_bool, (ptr, uint)),
            ("device_name", c.c_bool, (c.c_bool, ptr, uint)),
            ("set_volume", c.c_int, (ptr, uint)),
            ("open", ptr, (uint, uint, uint, uint, c.c_int, c.c_bool, ptr, c.c_char_p)),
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

    def enumerate_devices(self):
        if not self.library:
            return None
        self.connect()
        buffer = c.create_string_buffer(256 * 1024)
        if not self.driver.aos_audio_routes(buffer, len(buffer)):
            return None
        return json.loads(buffer.value)

    def refresh(self):
        now = time.monotonic()
        if not self.library or now < self.route_expires:
            return
        self.route_expires = now + 1
        self.connect()

        def name(capture):
            buffer = c.create_string_buffer(256)
            if not self.driver.aos_audio_device_name(capture, buffer, len(buffer)):
                return ""
            return " ".join(buffer.value.decode(errors="replace").replace(":", " ").split())

        self.output, self.capture = name(False), name(True)
        self.nodes = {}
        if not (self.output or self.capture):
            return
        ident = b"AgenticOS\n"
        pcm_name = "Apple Audio" if self.output and self.capture else self.output or self.capture
        directions = (" : playback 1" if self.output else "") + (" : capture 1" if self.capture else "")
        endpoints = [("controlC0", stat.S_IFCHR, 0xa000)]
        classes = [("card0", stat.S_IFDIR, 0xa020)]
        for label, suffix, inode in ((self.output, "p", 0xa010), (self.capture, "c", 0xa018)):
            if label:
                pcm = "pcmC0D0" + suffix
                endpoints.append((pcm, stat.S_IFCHR, inode))
                classes.append((pcm, stat.S_IFDIR, inode))
                self.nodes["/sys/class/sound/" + pcm] = ()
        self.nodes.update({
            "/dev/snd": tuple(endpoints),
            CONTROL: SoundControl(self),
            "/proc/asound": (("cards", stat.S_IFREG, 0xa021), ("pcm", stat.S_IFREG, 0xa022),
                             ("card0", stat.S_IFDIR, 0xa023), ("AgenticOS", stat.S_IFLNK, 0xa024)),
            "/proc/asound/cards": b" 0 [AgenticOS      ]: AppleAudio - Apple Audio\n",
            "/proc/asound/pcm": f"00-00: {pcm_name}{directions}\n".encode(),
            "/proc/asound/card0": (("id", stat.S_IFREG, 0xa025),),
            "/proc/asound/card0/id": ident,
            "/sys/class/sound": tuple(classes),
            "/sys/class/sound/card0": (("id", stat.S_IFREG, 0xa025),),
            "/sys/class/sound/card0/id": ident,
        })

    def node(self, path):
        if path.startswith(("/dev/snd", "/proc/asound", "/sys/class/sound")):
            self.refresh()
            return self.nodes.get(path)

    def stat(self, path):
        if path in (PLAYBACK, CAPTURE):
            self.refresh()
            if path == CAPTURE:
                return char_info(0xa018, 24) if self.capture else None
            return char_info(0xa010, 16) if self.output else None

    def set_mixer(self, number, value):
        if number == 1:
            self.volume = value
        else:
            self.enabled = value
        for stream in self.streams:
            self.apply_volume(stream)

    def apply_volume(self, stream):
        if stream.native and not stream.capture:
            self.driver.aos_audio_set_volume(stream.native, self.volume if self.enabled else 0)

    def open(self, path, flags):
        capture = path == CAPTURE
        if capture and not self.driver.aos_audio_input_authorized():
            self.driver.aos_audio_request_input()
            raise PermissionError(errno.EACCES, "Apple microphone")
        stream = PcmStream(self, flags, capture, self.stat(path))
        self.streams.add(stream)
        return stream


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
    def __init__(self, card, flags, capture, info):
        self.card = card
        self.driver = card.driver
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
        if self.state == PREPARED and written == completed:
            self.reset(SETUP)
        if self.state in (PREPARED, RUNNING):
            self.driver.aos_audio_drain(self.native)
            if self.state == PREPARED:
                self.start()
            self.state = DRAINING
        if self.state == DRAINING:
            require(not self.flags & 0x800, errno.EAGAIN)
            raise SocketWait(fd, file, select.POLLIN, lambda: self.drain(guest, fd, file))
        require(self.state == SETUP, errno.EPIPE)
        return 0

    def ioctl(self, guest, fd, file, request, pointer):
        if request == ioctl(2, "A", 0, 4):
            guest.put(pointer, "<I", PCM_VERSION)
        elif request == ioctl(2, "A", 1, 288):
            guest.uc.mem_write(pointer, bytes(pcm_info(self.capture, self.card.capture if self.capture else self.card.output)))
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
                                                      self.capture, address, self.card.routes.selected(self.capture))
            require(self.native, errno.EIO)
            self.card.apply_volume(self)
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
