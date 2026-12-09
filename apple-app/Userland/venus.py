"""將 Linux Mesa 的 Venus vtest 串流交給 App 內的 Vulkan 解碼器。"""
from __future__ import annotations

import ctypes as c
import errno
import hashlib
import itertools
import os
import shutil
import struct
import tarfile
import tempfile
import threading
import time
from collections import deque
from pathlib import Path

SOCKET = "/run/agenticos/venus"
MAX_PACKET = 16 << 20
MAX_MEMORY = 1 << 30
_lock = threading.RLock()
_ids = itertools.count(1)


def require(condition, number=errno.EINVAL):
    if not condition:
        raise OSError(number, "Mesa Venus")


class MesaRuntime:
    def __init__(self, modules):
        self.archive = modules / "mesa-runtime.tgz"
        self.checksum = modules / "mesa-runtime.sha256"
        app = next((parent for parent in modules.parents if parent.suffix == ".app"), None)
        self.library = None
        if app:
            contents = app / "Contents" if (app / "Contents").is_dir() else app
            library = contents / "Frameworks/Venus.framework/Venus"
            if library.is_file():
                self.library = library
        self.driver = None

    def install(self, process):
        if not self.library or not self.archive.is_file():
            return None
        revision = self.checksum.read_text().strip()
        require(len(revision) == 64 and all(x in "0123456789abcdef" for x in revision))
        path = "/opt/agenticos/mesa-" + revision
        target = process.host_path(path)
        if not target.is_dir():
            target.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=target.parent) as folder:
                staging = Path(folder) / "root"
                staging.mkdir()
                with self.archive.open("rb") as source:
                    digest = hashlib.sha256()
                    for block in iter(lambda: source.read(1 << 20), b""):
                        digest.update(block)
                    require(digest.hexdigest() == revision, errno.EIO)
                    source.seek(0)
                    with tarfile.open(fileobj=source, mode="r|gz") as archive:
                        for entry in archive:
                            member = Path(entry.name)
                            require(entry.isfile() and not member.is_absolute() and ".." not in member.parts)
                            file = staging / member
                            file.parent.mkdir(parents=True, exist_ok=True)
                            with file.open("xb") as output:
                                shutil.copyfileobj(archive.extractfile(entry), output)
                staging.rename(target)
        return path

    def connect(self):
        require(self.library is not None, errno.ECONNREFUSED)
        with _lock:
            if self.driver is None:
                driver = c.CDLL(str(self.library))
                u32, u64, ptr = c.c_uint32, c.c_uint64, c.c_void_p
                signatures = {
                    "aos_venus_open": (c.c_int, [u32]),
                    "aos_venus_close": (None, [u32]),
                    "aos_venus_finish": (c.c_int, [u32, u32]),
                    "vkr_get_capset": (c.c_size_t, [ptr, u32]),
                    "vkr_renderer_create_resource": (c.c_bool, [u32, u32, u64, u64, u32, ptr, ptr, ptr, ptr]),
                    "vkr_renderer_destroy_resource": (None, [u32, u32]),
                    "vkr_renderer_submit_cmd": (c.c_bool, [u32, ptr, u32]),
                }
                for name, (result, arguments) in signatures.items():
                    function = getattr(driver, name)
                    function.restype, function.argtypes = result, arguments
                self.driver = driver
        return self.driver


class VenusSocket:
    """每個客體連線各自擁有 context、共享區段和同步物件。"""

    def __init__(self):
        self.driver = None
        self.context = 0
        self.input = bytearray()
        self.output = bytearray()
        self.handles = deque()
        self.resources = {}
        self.next_id = itertools.count(1)
        self.syncs = {}
        self.waiters = []
        self.closed = False

    def connect(self, runtime, path):
        require(path == SOCKET, errno.ENOENT)
        require(self.driver is None, errno.EISCONN)
        self.driver = runtime.connect()
        return 0

    def read(self, count):
        if not count:
            return b""
        require(self.output or self.closed, errno.EAGAIN)
        data = bytes(self.output[:count])
        del self.output[:count]
        return data

    def write(self, data):
        require(self.driver and not self.closed, errno.ENOTCONN)
        require(len(self.input) + len(data) <= MAX_PACKET + 8, errno.EMSGSIZE)
        self.input.extend(data)
        try:
            while len(self.input) >= 8:
                words, command = struct.unpack_from("<II", self.input)
                size = words if command == 8 else words * 4
                require(size <= MAX_PACKET and (command != 8 or size <= 4096))
                if len(self.input) < 8 + size:
                    break
                body = bytes(self.input[8:8 + size])
                del self.input[:8 + size]
                with _lock:
                    self.dispatch(command, body)
        except (OSError, struct.error):
            self.close()
            raise OSError(errno.EPROTO, "Venus 協定錯誤")
        return len(data)

    def reply(self, command, data=b""):
        require(len(self.output) + len(data) + 8 <= MAX_PACKET)
        self.output.extend(struct.pack("<II", len(data) // 4, command) + data)

    def dispatch(self, cmd, body):
        if cmd == 8:  # CREATE_RENDERER 只攜帶客體程式名稱
            return
        if cmd == 10:
            require(not body)
            self.reply(cmd)
        elif cmd == 7:
            require(body == bytes(8))
            self.reply(cmd, bytes(4))
        elif cmd == 11:
            version, = struct.unpack("<I", body)
            self.reply(cmd, struct.pack("<I", min(version, 3)))
        elif cmd == 15:
            param, = struct.unpack("<I", body)
            self.reply(cmd, struct.pack("<II", param == 1, 64 if param == 1 else 0))
        elif cmd == 16:
            capset, version = struct.unpack("<II", body)
            if capset != 4 or version:
                self.reply(cmd, bytes(4))
                return
            caps = c.create_string_buffer(self.driver.vkr_get_capset(None, 0))
            self.driver.vkr_get_capset(caps, 0)
            self.reply(cmd, struct.pack("<I", 1) + caps.raw)
        elif cmd == 17:
            require(body == struct.pack("<I", 4) and not self.context)
            context = next(_ids)
            require(context < 2**32 and self.driver.aos_venus_open(context))
            self.context = context
        else:
            require(self.context)
            self.context_command(cmd, body)

    def context_command(self, cmd, body):
        if cmd == 18:
            kind, flags, size, blob = struct.unpack("<IIQQ", body)
            require(kind == 2 and 0 < size <= MAX_MEMORY - sum(self.resources.values()))
            require(len(self.resources) < 8192 and len(self.handles) < 1024)
            resource = next(self.next_id)
            fd, kind_out, cache = c.c_int(-1), c.c_int(), c.c_uint()
            info = c.create_string_buffer(128)
            ok = self.driver.vkr_renderer_create_resource(self.context, resource, c.c_uint64(blob),
                    c.c_uint64(size), flags, c.byref(kind_out), c.byref(fd), c.byref(cache), info)
            require(ok and fd.value >= 0, errno.ENOMEM)
            self.resources[resource] = size
            self.handles.append((fd.value, "venus-memory"))
            self.reply(cmd, struct.pack("<I", resource))
        elif cmd == 3:
            resource, = struct.unpack("<I", body)
            require(resource in self.resources)
            self.driver.vkr_renderer_destroy_resource(self.context, resource)
            del self.resources[resource]
        elif cmd == 6:
            require(self.driver.vkr_renderer_submit_cmd(self.context, body, len(body)))
        elif cmd == 24:
            self.submit(body)
        else:
            self.synchronize(cmd, body)

    def submit(self, body):
        count, = struct.unpack_from("<I", body)
        header = 1 + count * 6
        require(0 < count <= 1024 and header * 4 <= len(body))
        for i in range(count):
            flags, offset, size, offset_sync, sync_count, ring = struct.unpack_from("<6I", body, 4 + 24 * i)
            require(not flags & ~1 and ring < 64)
            require(header <= offset <= len(body) // 4 and size <= len(body) // 4 - offset)
            require(not sync_count or header <= offset_sync <= len(body) // 4 - 3 * sync_count)
            data = body[offset * 4:(offset + size) * 4]
            if data:
                require(self.driver.vkr_renderer_submit_cmd(self.context, data, len(data)))
            if sync_count:
                require(self.driver.aos_venus_finish(self.context, ring if flags & 1 else 0), errno.EIO)
                for j in range(sync_count):
                    index, value = struct.unpack_from("<IQ", body, offset_sync * 4 + 12 * j)
                    require(index in self.syncs)
                    self.syncs[index] = max(value, self.syncs[index])
                self.signal_waiters()

    def synchronize(self, cmd, body):
        if cmd == 19:
            value, = struct.unpack("<Q", body)
            require(len(self.syncs) < 8192)
            index = next(self.next_id)
            self.syncs[index] = value
            self.reply(cmd, struct.pack("<I", index))
        elif cmd == 23:
            flags, timeout = struct.unpack_from("<II", body)
            targets = list(struct.iter_unpack("<IQ", body[8:]))
            require(flags <= 1 and targets and all(i in self.syncs for i, _ in targets))
            require(len(self.waiters) < 1024 and len(self.handles) < 1024)
            reader, writer = os.pipe()
            self.handles.append((reader, "venus-fence"))
            deadline = time.monotonic() + timeout / 1000 if timeout != 0xffffffff else float("inf")
            self.waiters.append((writer, targets, bool(flags), deadline))
            self.signal_waiters()
        else:
            require(cmd in (20, 21, 22))
            index, = struct.unpack_from("<I", body)
            require(index in self.syncs and len(body) == (12 if cmd == 22 else 4))
            if cmd == 20:
                del self.syncs[index]
            elif cmd == 21:
                self.reply(cmd, struct.pack("<Q", self.syncs[index]))
            else:
                self.syncs[index], = struct.unpack_from("<Q", body, 4)
            self.signal_waiters()

    def signal_waiters(self):
        pending = []
        for fd, targets, any_target, deadline in self.waiters:
            values = [self.syncs.get(i, -1) >= v for i, v in targets]
            if (any(values) if any_target else all(values)) or any(i not in self.syncs for i, _ in targets):
                try:
                    os.write(fd, b"\1")
                except BrokenPipeError:
                    pass
                finally:
                    os.close(fd)
            elif time.monotonic() >= deadline:
                os.close(fd)
            else:
                pending.append((fd, targets, any_target, deadline))
        self.waiters = pending

    def receive_handle(self, process, message, file_type):
        require(self.handles, errno.EAGAIN)
        _, _, vectors, count, ancillary, capacity, _ = process.get(message, "<QI4xQQQQI")
        require(count and capacity >= 24)
        pointer, size = process.get(vectors, "<QQ")
        require(size and ancillary)
        host, path = self.handles[0]
        fd = process.new_fd(file_type(path, host))
        self.handles.popleft()
        try:
            process.uc.mem_write(pointer, b"\0")
            process.put(ancillary, "<Qiii4x", 20, 1, 1, fd)
            process.put(message + 40, "<QI", 24, 0)
        except Exception:
            process.close(fd)
            raise
        return 1

    def close(self):
        if self.context:
            with _lock:
                self.driver.aos_venus_close(self.context)
            self.context = 0
        while self.handles:
            os.close(self.handles.popleft()[0])
        for fd, _, _, _ in self.waiters:
            os.close(fd)
        self.waiters.clear()
        self.output.clear()
        self.input.clear()
        self.closed = True
