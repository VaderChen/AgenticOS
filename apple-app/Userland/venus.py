"""將 Linux Mesa 的 Venus vtest 串流交給 App 內的 Vulkan 解碼器。"""
from __future__ import annotations

import ctypes as c
import errno
import fcntl
import itertools
import os
import select
import shutil
import struct
import tempfile
import threading
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path

SOCKET = "/run/agenticos/venus"
MAX_PACKET = 16 << 20
MAX_MEMORY = 1 << 30
RING_COUNT = 64
MAX_SYNC_UPDATES = 32768
F_SETNOSIGPIPE = getattr(fcntl, "F_SETNOSIGPIPE", 73)
_lock = threading.RLock()
_ids = itertools.count(1)


def require(condition, number=errno.EINVAL):
    if not condition:
        raise OSError(number, "Mesa Venus")


class MesaRuntime:
    def __init__(self, modules, diagnostics):
        from browser_archive import preferred
        self.archive = preferred(modules / "mesa-runtime.tgz", "mesa-runtime")
        self.checksum = modules / "mesa-runtime.sha256"
        app = next((parent for parent in modules.parents if parent.suffix == ".app"), None)
        self.library = None
        if app:
            contents = app / "Contents" if (app / "Contents").is_dir() else app
            library = contents / "Frameworks/Venus.framework/Venus"
            if library.is_file():
                self.library = library
        self.driver = None
        self.diagnostics = diagnostics
        self.connections = set()
        self.synchronous_fences = os.getenv("AGENTICOS_SYNC_VENUS_FENCES") == "1"

    def install(self, process):
        if not self.library or not self.archive.is_file():
            return None
        from browser_archive import checksums, digest_stream
        embedded, revision = checksums(self.checksum, legacy=self.archive.suffix != ".zst")
        path = "/opt/agenticos/mesa-" + revision
        target = process.host_path(path)
        require(not target.is_symlink())
        if not target.is_dir():
            target.parent.mkdir(parents=True, exist_ok=True)
            with self.archive.open("rb") as source:
                with memoryview(bytearray(64 * 1024)) as buffer:
                    require(digest_stream(source, buffer) == embedded, errno.EIO)
                from runtime_files import clone_runtime
                if clone_runtime(getattr(process, "profile", None), target, self.archive.parent, revision, mesa=True):
                    return path
                source.seek(0)
                with tempfile.TemporaryDirectory(dir=target.parent) as folder:
                    staging = Path(folder) / "root"
                    staging.mkdir()
                    from runtime_archive import open_tar, members
                    with open_tar(self.archive, fileobj=source, gzip_mode="r|gz") as archive:
                        for entry in members(archive):
                            member = Path(entry.name)
                            require(entry.isfile() and not member.is_absolute() and ".." not in member.parts)
                            file = staging / member
                            file.parent.mkdir(parents=True, exist_ok=True)
                            with file.open("xb") as output:
                                shutil.copyfileobj(archive.extractfile(entry), output, 64 * 1024)
                    staging.rename(target)
        return path

    def connect(self):
        require(self.library is not None, errno.ECONNREFUSED)
        with _lock:
            if self.driver is None:
                driver = c.CDLL(str(self.library))
                u32, u64, ptr = c.c_uint32, c.c_uint64, c.c_void_p
                signatures = {
                    "aos_venus_open": (c.c_int, [u32, c.c_int]),
                    "aos_venus_close": (None, [u32]),
                    "aos_venus_submit_fence": (c.c_int, [u32, u32, u64]),
                    "aos_venus_collect_fences": (None, [u32, ptr]),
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

    def service_fences(self, wait_host):
        deadline = float("inf")
        for connection in self.connections:
            if connection.pending:
                connection.collect_fences()
                if connection.pending:
                    wait_host[connection.reader] = select.POLLIN
            if time.monotonic() >= connection.deadline:
                connection.signal_waiters()
            deadline = min(deadline, connection.deadline)
        return deadline


@dataclass
class SyncPoint:
    value: int


class FenceWait:
    def __init__(self, writer, targets, wait_any, deadline):
        self.writer = writer
        self.targets = targets
        self.wait_any = wait_any
        self.deadline = deadline

    def signal_if_ready(self):
        values = (sync.value >= target for sync, target in self.targets)
        if not (any(values) if self.wait_any else all(values)):
            return False
        try:
            os.write(self.writer, b"\1")
        except BrokenPipeError:
            pass
        return True

    def __del__(self):
        # 與客體持有的讀端同壽命。等候逾時的描述符維持未觸發。
        os.close(self.writer)


class VenusSocket:
    """每個客體連線各自擁有 context、共享區段和同步物件。"""

    def __init__(self):
        self.driver = None
        self.runtime = None
        self.context = 0
        self.reader = self.writer = -1
        self.input = bytearray()
        self.output = bytearray()
        self.handles = deque()
        self.resources = {}
        self.next_id = itertools.count(1)
        self.syncs = {}
        self.waiters = []
        self.deadline = float("inf")
        self.tokens = itertools.count(1)
        self.retired = (c.c_uint64 * RING_COUNT)()
        self.pending = {}
        self.pending_updates = 0
        self.submitted_fences = self.completed_fences = self.peak_pending = 0
        self.closed = False

    def connect(self, runtime, path):
        require(path == SOCKET, errno.ENOENT)
        require(self.driver is None, errno.EISCONN)
        self.driver = runtime.connect()
        self.runtime = runtime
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
            self.reply(cmd, struct.pack("<II", param == 1, RING_COUNT if param == 1 else 0))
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
            self.reader, self.writer = os.pipe()
            os.set_blocking(self.reader, False)
            os.set_blocking(self.writer, False)
            require(context < 2**32 and self.driver.aos_venus_open(context, self.writer))
            self.context = context
            self.runtime.connections.add(self)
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
            self.handles.append((fd.value, "venus-memory", None))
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
            require(not flags & ~1 and ring < RING_COUNT)
            require(header <= offset <= len(body) // 4 and size <= len(body) // 4 - offset)
            require(not sync_count or header <= offset_sync <= len(body) // 4 - 3 * sync_count)
            require(sync_count <= MAX_SYNC_UPDATES)
            updates = []
            for j in range(sync_count):
                index, value = struct.unpack_from("<IQ", body, offset_sync * 4 + 12 * j)
                require(index in self.syncs)
                updates.append((self.syncs[index], value))
            if size:
                data = body[offset * 4:(offset + size) * 4]
                require(self.driver.vkr_renderer_submit_cmd(self.context, data, len(data)))
            if updates:
                if flags & 1 and ring:
                    self.submit_fence(ring, updates)
                else:
                    self.apply_updates(updates)
                    self.signal_waiters()

    def submit_fence(self, ring, updates):
        if self.pending_updates + len(updates) > MAX_SYNC_UPDATES:
            self.collect_fences()
            require(self.pending_updates + len(updates) <= MAX_SYNC_UPDATES, errno.ENOSPC)
        token = next(self.tokens)
        require(self.driver.aos_venus_submit_fence(self.context, ring, token), errno.EIO)
        self.pending.setdefault(ring, deque()).append((token, updates))
        self.pending_updates += len(updates)
        self.submitted_fences += 1
        self.peak_pending = max(self.peak_pending, self.submitted_fences - self.completed_fences)
        if self.runtime.synchronous_fences:
            poll = select.poll()
            poll.register(self.reader, select.POLLIN)
            deadline = time.monotonic() + 10
            while self.retired[ring] < token:
                remaining = deadline - time.monotonic()
                require(remaining > 0 and poll.poll(int(remaining * 1000 + 0.999)), errno.ETIMEDOUT)
                self.collect_fences()

    @staticmethod
    def apply_updates(updates):
        for sync, value in updates:
            sync.value = max(value, sync.value)

    def collect_fences(self):
        try:
            if not os.read(self.reader, 4096):
                return
        except BlockingIOError:
            return
        self.driver.aos_venus_collect_fences(self.context, self.retired)
        # virglrenderer 可合併同一個 ring 的完成回呼。較新序號涵蓋前面的工作。
        for ring, queue in tuple(self.pending.items()):
            while queue and queue[0][0] <= self.retired[ring]:
                _, updates = queue.popleft()
                self.apply_updates(updates)
                self.pending_updates -= len(updates)
                self.completed_fences += 1
            if not queue:
                del self.pending[ring]
        self.signal_waiters()

    def synchronize(self, cmd, body):
        if self.pending:
            self.collect_fences()
        if cmd == 19:
            value, = struct.unpack("<Q", body)
            require(len(self.syncs) < 8192)
            index = next(self.next_id)
            self.syncs[index] = SyncPoint(value)
            self.reply(cmd, struct.pack("<I", index))
        elif cmd == 23:
            flags, timeout = struct.unpack_from("<II", body)
            require(flags <= 1 and 0 < len(body) - 8 <= 12 * MAX_SYNC_UPDATES)
            targets = []
            for index, value in struct.iter_unpack("<IQ", body[8:]):
                require(index in self.syncs)
                targets.append((self.syncs[index], value))
            require(len(self.waiters) < 1024 and len(self.handles) < 1024)
            reader, writer = os.pipe()
            try:
                fcntl.fcntl(writer, F_SETNOSIGPIPE, 1)
            except OSError:
                os.close(reader)
                os.close(writer)
                raise
            deadline = time.monotonic() + timeout / 1000 if timeout != 0xffffffff else float("inf")
            wait = FenceWait(writer, targets, bool(flags), deadline)
            self.handles.append((reader, "venus-fence", wait))
            self.reply(cmd)
            if not wait.signal_if_ready() and timeout:
                self.waiters.append(wait)
                self.deadline = min(self.deadline, deadline)
        else:
            require(cmd in (20, 21, 22))
            index, = struct.unpack_from("<I", body)
            require(index in self.syncs and len(body) == (12 if cmd == 22 else 4))
            if cmd == 20:
                del self.syncs[index]
            elif cmd == 21:
                self.reply(cmd, struct.pack("<Q", self.syncs[index].value))
            else:
                self.syncs[index].value, = struct.unpack_from("<Q", body, 4)
                self.signal_waiters()

    def signal_waiters(self):
        now = time.monotonic()
        self.waiters = [wait for wait in self.waiters if now < wait.deadline and not wait.signal_if_ready()]
        self.deadline = min((wait.deadline for wait in self.waiters), default=float("inf"))

    def receive_handle(self, process, message, file_type):
        require(self.handles, errno.EAGAIN)
        _, _, vectors, count, ancillary, capacity, _ = process.get(message, "<QI4xQQQQI")
        require(count and capacity >= 24)
        pointer, size = process.get(vectors, "<QQ")
        require(size and ancillary)
        host, path, wait = self.handles[0]
        fd = process.new_fd(file_type(path, host, device=wait))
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
            self.runtime.connections.remove(self)
            if os.getenv("AGENTICOS_PROFILE_VENUS_FENCES") == "1":
                print(f"venus_fences submitted={self.submitted_fences} completed={self.completed_fences} "
                      f"peak_pending={self.peak_pending}", file=self.runtime.diagnostics, flush=True)
            self.context = 0
        for fd in (self.reader, self.writer):
            if fd >= 0:
                os.close(fd)
        self.reader = self.writer = -1
        while self.handles:
            os.close(self.handles.popleft()[0])
        self.waiters.clear()
        self.pending.clear()
        self.output.clear()
        self.input.clear()
        self.closed = True
