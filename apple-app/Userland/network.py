"""把 Linux 網路描述元接到 Darwin socket，並以 rtnetlink 提供 eth0。"""

import descriptor_rights as rights
import ctypes
import errno
import ipaddress
import os
import select
import socket
import stat
import struct
import time
import posixpath
from venus import VenusSocket, SOCKET as VENUS_SOCKET
from collections import deque
from contextlib import contextmanager
from dataclasses import dataclass
from unicorn import UC_PROT_READ, UC_PROT_WRITE

from native_memory import borrow_guest_buffers


FAMILIES = {2: socket.AF_INET, 10: socket.AF_INET6}
NONBLOCK = 0x800
MAX_IO = 16 * 1024 * 1024
NET_ERRORS = dict(zip(("ENOTSOCK", "EDESTADDRREQ", "EMSGSIZE", "EPROTOTYPE", "ENOPROTOOPT", "EPROTONOSUPPORT",
                       "ESOCKTNOSUPPORT", "ENOTSUP", "EPFNOSUPPORT", "EAFNOSUPPORT", "EADDRINUSE", "EADDRNOTAVAIL",
                       "ENETDOWN", "ENETUNREACH", "ENETRESET", "ECONNABORTED", "ECONNRESET", "ENOBUFS", "EISCONN",
                       "ENOTCONN", "ESHUTDOWN", "ETOOMANYREFS", "ETIMEDOUT", "ECONNREFUSED", "EHOSTDOWN",
                       "EHOSTUNREACH", "EALREADY", "EINPROGRESS"), range(88, 116)))


def linux_errno(number):
    if not number:
        return 0
    if number == errno.EAGAIN:
        return 11
    if number in (errno.ENOTSUP, errno.EOPNOTSUPP):
        return 95
    if number in (errno.ENOSYS, errno.ENAMETOOLONG, errno.ELOOP):
        return {errno.ENOSYS: 38, errno.ENAMETOOLONG: 36, errno.ELOOP: 40}[number]
    return NET_ERRORS.get(errno.errorcode.get(number), number)


@dataclass
class SocketState:
    family: int
    kind: int
    protocol: int
    nonblocking: bool
    receive_timeout: float = 0
    send_timeout: float = 0


@dataclass
class PacketBudget:
    """同一套客體內的所有程序共用，避免大量空封包或 socketpair 累積記憶體。"""
    used: int = 0
    limit: int = 32 * 1024 * 1024
    inflight: int = 0


class PairStream(SocketState):
    """資料由 Darwin socketpair 搬運，描述符依實際送達的位元組位置交付。"""

    def __init__(self, nonblocking):
        super().__init__(1, 1, 0, nonblocking)
        self.references = 1
        self.peer = None
        self.sent = self.consumed = 0
        self.pending = deque()

    def queued_rights(self):
        return (batch for _, _, batch in self.pending)

    def release(self, guest):
        self.references -= 1
        if not self.references:
            while self.pending:
                rights.discard(guest, self.pending.popleft()[2])



class SeqPacket:
    """客體內的具連線封包。封包與傳送者身分均由同一客體排程器持有。"""

    RECORD_OVERHEAD = 32
    PYTHON_OVERHEAD = 160

    def __init__(self, nonblocking, creator, budget):
        self.budget = budget
        self.nonblocking = nonblocking
        self.creator = creator
        self.peer = None
        self.references = 1
        self.records = deque()
        self.used = 0
        self.send_limit = self.receive_limit = 212992
        self.read_closed = self.write_closed = self.passcred = False
        self.error = 0

    @staticmethod
    def credentials(guest):
        return (guest.getpid(), guest.getuid(), guest.getgid())

    @staticmethod
    def peer_credentials(guest, identity):
        # 同一底層帳號跨命名空間傳遞時，收件端只看見自身對應的身分。
        namespace, pid = identity
        return (guest.pid_ns.translate(namespace, pid), guest.getuid(), guest.getgid())

    @staticmethod
    def changed(guest):
        for process in guest.processes.values():
            process.poll_generation += 1

    def shutdown(self, guest, how):
        if how not in (0, 1, 2):
            return -22
        if how != 1:
            self.read_closed = self.peer.write_closed = True
        if how != 0:
            self.write_closed = self.peer.read_closed = True
        self.changed(guest)
        return 0

    def queued_rights(self):
        return (batch for _, _, batch in self.records)

    def release(self, guest):
        self.references -= 1
        if not self.references:
            for batch in self.queued_rights():
                rights.discard(guest, batch)
            if self.records:
                self.peer.error = 104  # 對端還沒讀取先前送達的資料。
            self.budget.used -= self.used + self.PYTHON_OVERHEAD * len(self.records)
            self.records.clear()
            self.used = 0
            self.shutdown(guest, 2)

    def poll(self, events):
        result = 8 if self.error else 0
        if self.read_closed:
            result |= events & 0x2000  # POLLRDHUP
            if self.write_closed:
                result |= 16
        if self.read_closed or self.records:
            result |= events & (1 | 0x40)
        if self.write_closed or self.room(self.RECORD_OVERHEAD):
            result |= events & (4 | 0x100)
        return result

    def room(self, amount):
        return (self.peer.used + amount <= self.send_limit
                and len(self.peer.records) < 1024
                and self.budget.used + amount + self.PYTHON_OVERHEAD <= self.budget.limit)

    def send(self, network, fd, vectors, flags, retry, explicit_credentials=False, files=()):
        if flags & ~(0x40 | 0x80 | 0x4000):  # DONTWAIT、EOR、NOSIGNAL
            return -95
        g, file = network.guest, network.guest.descriptor(fd)
        if self.error:
            value, self.error = self.error, 0
            return -value
        if self.write_closed:
            return -32
        size = sum(length for _, length in vectors)
        cost = size + self.RECORD_OVERHEAD  # 空封包也須保留有界的佇列空間。
        if cost > self.send_limit:
            return -90
        if not self.room(cost):
            if self.nonblocking or flags & 0x40:
                return -11
            raise SocketWait(fd, file, 0, retry,
                             condition=lambda: self.write_closed or self.error or self.room(cost))
        if any(length and not g.mapped_with_permission(ptr, ptr + length, UC_PROT_READ)
               for ptr, length in vectors):
            return -14
        identity = (g.pid_ns, g.internal_pid()) if self.passcred or self.peer.passcred or explicit_credentials else None
        self.peer.records.append((network.read_payload(vectors), identity, rights.retain(g, self.peer, files)))
        self.budget.used += cost + self.PYTHON_OVERHEAD
        self.peer.used += cost
        self.changed(g)
        return size

    def receive(self, network, fd, vectors, flags, retry, header=None, address=0, addrlen=0):
        if flags & ~(0x02 | 0x20 | 0x40 | 0x100 | 0x40000000):  # PEEK、TRUNC、DONTWAIT、WAITALL、CMSG_CLOEXEC
            return -95
        g, file = network.guest, network.guest.descriptor(fd)
        if self.error:
            value, self.error = self.error, 0
            return -value
        if not self.records and not self.read_closed:
            if self.nonblocking or flags & 0x40:
                return -11
            raise SocketWait(fd, file, 0, retry, condition=lambda: self.records or self.read_closed or self.error)
        data, identity, held = self.records[0] if self.records else (b'', None, ())
        control, cap = (g.get(header + 32, "<QQ") if header is not None else (0, 0))
        # 在覆寫任何客體記憶體前核對輸出，避免重疊 msghdr 改變目的位址。
        outputs = []
        if header is not None:
            outputs += [(header + 8, 4), (header + 40, 12)]
            if self.passcred and identity and control and cap >= 16:
                outputs.append((control, min(cap, 28)))
        if address and addrlen:
            outputs.append((addrlen, 4))
        remaining = len(data)
        for ptr, length in vectors:
            take = min(length, remaining)
            if take:
                outputs.append((ptr, take))
            remaining -= take
        if any(not g.mapped_with_permission(ptr, ptr + length, UC_PROT_WRITE) for ptr, length in outputs):
            return -14
        taken = 0
        for ptr, length in vectors:
            if taken == len(data):
                break
            chunk = data[taken:taken + length]
            if chunk:
                g.uc.mem_write(ptr, chunk)
                taken += len(chunk)
        message_flags = (flags & 0x40000000) | (0x20 if taken < len(data) else 0)
        if header is not None:
            used = 0
            if self.passcred and identity:
                if control and cap >= 16:
                    # cmsg_len 不含尾端對齊。Linux 允許部分資料，並以 CTRUNC 回報。
                    included = min(cap, 28)
                    message = struct.pack("<QiiiII", included, 1, 2, *self.peer_credentials(g, identity))
                    g.uc.mem_write(control, message[:included])
                    used = min(cap, 32)
                if not control or cap < 28:
                    message_flags |= 8
            if held:
                extra, truncated = rights.deliver(g, held, control + used if control else 0, cap - used,
                                                  bool(flags & 0x40000000))
                used += extra
                message_flags |= truncated
            g.put(header + 8, '<I', 0)
            g.put(header + 40, '<Qi', used, message_flags)
        if address and addrlen:
            g.put(addrlen, '<I', 0)
        if self.records and not flags & 2:
            self.records.popleft()
            rights.discard(g, held)
            self.used -= len(data) + self.RECORD_OVERHEAD
            self.budget.used -= len(data) + self.RECORD_OVERHEAD + self.PYTHON_OVERHEAD
            self.changed(g)
        return len(data) if flags & 0x20 else taken

    def option(self, guest, level, option, ptr, size, get):
        if level != 1:
            return -92
        if get:
            capacity, = guest.get(size, '<I')
            if option == 17:
                value = struct.pack('<iII', *self.peer_credentials(guest, self.creator))
            else:
                values = {3: 5, 4: self.error, 7: self.send_limit, 8: self.receive_limit,
                          16: int(self.passcred), 38: 0, 39: 1}
                if option not in values:
                    return -92
                value = struct.pack('<i', values[option])
            if capacity:
                guest.uc.mem_write(ptr, value[:capacity])
            guest.put(size, '<I', min(capacity, len(value)))
            if option == 4:
                self.error = 0
            return 0
        if option not in (7, 8, 16):
            return -92
        if size < 4:
            return -22
        value, = guest.get(ptr, '<i')
        if option == 16:
            self.passcred = bool(value)
        else:
            # Linux 以加倍後的值回報緩衝區。上限限制每個客體 IPC 通道佔用。
            limit = min(1 << 20, max(4096, value * 2))
            if option == 7:
                self.send_limit = limit
            else:
                self.receive_limit = limit
            self.changed(guest)
        return 0


class SocketWait(Exception):
    def __init__(self, fd, file, events, resume, *, host=None, deadline=float("inf"), condition=None):
        self.fd, self.file, self.events, self.resume = fd, file, events, resume
        self.host = file.host if host is None else host
        self.deadline = deadline
        self.condition = condition
        if isinstance(file.device, SocketState) and deadline == float("inf") and condition is None:
            timeout = file.device.receive_timeout if events & select.POLLIN else file.device.send_timeout
            if timeout:
                self.deadline = time.monotonic() + timeout
                self.resume = self.resume_timed
                self.retry = resume

    def resume_timed(self):
        if time.monotonic() >= self.deadline and not poll_host({self.host: self.events}):
            return -11  # EAGAIN：阻塞操作已達 SO_RCVTIMEO / SO_SNDTIMEO。
        try:
            return self.retry()
        except SocketWait as wait:
            wait.deadline = min(wait.deadline, self.deadline)
            raise

    def ready(self, files, observed=None):
        if files.get(self.fd) is not self.file or time.monotonic() >= self.deadline:
            return True
        if self.condition is not None:
            return self.condition()
        if observed is not None and not observed.get(self.host, 0) & (
                self.events | select.POLLERR | select.POLLHUP | select.POLLNVAL):
            return False
        return bool(poll_host({self.host: self.events}))

    def register(self, descriptors):
        if self.host >= 0:
            descriptors[self.host] = descriptors.get(self.host, 0) | self.events
        return self.deadline


def host_poller(descriptors):
    poll = select.poll()
    for fd, events in descriptors.items():
        poll.register(fd, events & 7)
    return poll


def poll_host(descriptors, timeout=0):
    return dict(host_poller(descriptors).poll(timeout)) if descriptors else {}


@contextmanager
def host_socket(file):
    sock = socket.socket(fileno=file.host)
    try:
        yield sock
    finally:
        sock.detach()


class IfAddr(ctypes.Structure):
    pass


IfAddr._fields_ = [("next", ctypes.POINTER(IfAddr)), ("name", ctypes.c_char_p), ("flags", ctypes.c_uint),
                  ("address", ctypes.c_void_p), ("netmask", ctypes.c_void_p), ("destination", ctypes.c_void_p),
                  ("data", ctypes.c_void_p)]


def darwin_address(pointer):
    if pointer:
        size, family = ctypes.string_at(pointer, 2)
        if family == socket.AF_INET and size >= 8:
            return 2, ctypes.string_at(pointer + 4, 4)
        if family == socket.AF_INET6 and size >= 24:
            return 10, ctypes.string_at(pointer + 8, 16)
    return None


def host_links():
    libc = ctypes.CDLL(None)
    pointer = ctypes.POINTER(IfAddr)()
    if libc.getifaddrs(ctypes.byref(pointer)):
        return {}
    links = {}
    try:
        item = pointer
        while item:
            entry = item.contents
            name = os.fsdecode(entry.name)
            address = darwin_address(entry.address)
            mask = darwin_address(entry.netmask)
            if address and entry.flags & 1:
                family, packed = address
                prefix = sum(bin(x).count("1") for x in mask[1]) if mask and mask[0] == family else len(packed) * 8
                links.setdefault(name, []).append((family, packed, prefix))
            item = entry.next
    finally:
        libc.freeifaddrs(pointer)
    return links


def default_source(family, target):
    # UDP connect 讓核心選出來源位址，這裡不送出封包。
    try:
        with socket.socket(FAMILIES[family], socket.SOCK_DGRAM) as sock:
            sock.connect((target, 9))
            return socket.inet_pton(FAMILIES[family], sock.getsockname()[0].split("%")[0])
    except OSError:
        return None


def host_dns():
    try:
        resolver = ctypes.CDLL("/usr/lib/libresolv.9.dylib")
    except OSError:
        return ()
    # Darwin 的公開 resolver state 和 128-byte sockaddr union。
    state, addresses = (ctypes.c_uint64 * 128)(), ctypes.create_string_buffer(3 * 128)
    if resolver.res_9_ninit(state):
        return ()
    try:
        count = resolver.res_9_getservers(state, addresses, 3)
        return tuple(socket.inet_ntop(FAMILIES[family], address)
                     for index in range(max(0, min(3, count)))
                     if (record := darwin_address(ctypes.addressof(addresses) + 128 * index))
                     for family, address in (record,))
    finally:
        resolver.res_9_ndestroy(state)


def routing_table(kind):
    sysctl = ctypes.CDLL(None).sysctl
    mib = (ctypes.c_int * 6)(4, getattr(socket, "AF_ROUTE", 17), 0, 0, kind, 0)
    size = ctypes.c_size_t()
    if sysctl(mib, len(mib), None, ctypes.byref(size), None, 0) or not 0 < size.value <= 1024 * 1024:
        return b""
    buffer = ctypes.create_string_buffer(size.value)
    if sysctl(mib, len(mib), buffer, ctypes.byref(size), None, 0):
        return b""
    return buffer.raw[:size.value]


def interface_counters():
    # NET_RT_IFLIST2 提供 if_msghdr2 及 64 位元 if_data64，避免高流量時位元組計數繞回。
    data = routing_table(6)
    offset = 0
    while offset + 4 <= len(data):
        length, version, kind = struct.unpack_from("=HBB", data, offset)
        if length < 4 or offset + length > len(data):
            break
        if version == 5 and kind == 0x12 and length >= 144:
            index, = struct.unpack_from("=H", data, offset + 12)
            tx_drops, = struct.unpack_from("=i", data, offset + 24)
            yield index, tx_drops, struct.unpack_from("=11Q", data, offset + 56)
        offset += length


def host_gateways(index):
    if not index:
        return {}
    # Darwin NET_RT_DUMP 回傳 92-byte rt_msghdr，後面是按 4 bytes 對齊的 sockaddr。
    data = routing_table(1)
    result = {}
    offset = 0
    while offset + 92 <= len(data):
        length, version, _, interface, flags, addresses = struct.unpack_from("<HBBH2xII", data, offset)
        if length < 92 or offset + length > len(data):
            break
        end = offset + length
        if version == 5 and interface == index and flags & 3 == 3 and not flags & 0x1008 and addresses & 3 == 3:
            cursor = offset + 92
            first = data[cursor] if cursor + 2 <= end else 0
            second = cursor + max(4, (first + 3) & -4)
            if first >= 2 and second + 2 <= end and second + data[second] <= end:
                family = data[cursor + 1]
                ip_offset, ip_length = (4, 4) if family == socket.AF_INET else (8, 16)
                if family in FAMILIES.values() and data[second + 1] == family and data[second] >= ip_offset + ip_length:
                    destination = data[cursor + ip_offset: min(cursor + ip_offset + ip_length, cursor + first)]
                    gateway = data[second + ip_offset:second + ip_offset + ip_length]
                    if not any(destination) and any(gateway):
                        result.setdefault(2 if ip_length == 4 else 10, gateway)
        offset = end
    return result


def attribute(kind, data):
    length = len(data) + 4
    return struct.pack("<HH", length, kind) + data.ljust(((length + 3) & -4) - 4, b"\0")


def message(kind, seq, port, data=b"", flags=2):
    length = len(data) + 16
    return struct.pack("<IHHII", length, kind, flags, seq, port) + data.ljust(((length + 3) & -4) - 16, b"\0")


class RouteSocket:
    family = 16

    def __init__(self, port):
        self.port = port
        self.groups = 0
        self.links = None
        self.replies = deque()


class InterfaceSocket:
    pass


@dataclass
class UnixName:
    raw: bytes
    key: object
    inode: int
    listener: object
    mode: int = 0o700


class UnixStream(SocketState):
    """名稱只存在於客體；Darwin 以匿名 socketpair 搬運資料，不連接宿主路徑。"""

    def __init__(self, nonblocking, other=None):
        super().__init__(1, 1, 0, nonblocking)
        self.other = other
        self.local = self.remote = self.bound = None
        self.creator = self.credentials = None
        self.limit = None
        self.pending = deque()
        self.references = 1

    def release(self, guest):
        self.references -= 1
        if self.references:
            return
        if self.bound is not None:
            self.bound.listener = None
            if isinstance(self.bound.key, bytes):
                guest.unix_names.pop(self.bound.key, None)
        if self.other is not None:
            self.other.close()
        while self.pending:
            self.pending.popleft()[0].close()
            guest.unix_pending[0] -= 1
        SeqPacket.changed(guest)

    def listen(self, guest, backlog):
        if self.bound is None or self.remote is not None:
            return -22
        self.creator = (guest.pid_ns, guest.internal_pid())
        self.limit = max(1, min(backlog + 1, 256))
        return 0

    def enqueue(self, guest, fd, file, node):
        listener = node.listener
        if listener is None or listener.limit is None:
            return -111
        if self.limit is not None or listener is self:
            return -22
        if self.remote is not None:
            return -106
        # 客體各層 UID 僅映射到同一非特權帳號，不能因內層 UID 為零而跳過權限。
        if isinstance(node.key, str) and not node.mode & 0o200:
            return -13

        def ready():
            return (node.listener is None or self.remote is not None or
                    (len(listener.pending) < listener.limit and guest.unix_pending[0] < 1024))

        if not ready():
            if self.nonblocking:
                return -11
            # 保留原本解析的節點，不在等待後重讀客體可變的位址或被重綁的路徑。
            raise SocketWait(fd, file, 0, lambda: self.enqueue(guest, fd, file, node),
                             host=-1, condition=ready)
        # 佇列由空轉為非空才通知 poll。最後一筆 accept 才取走通知。
        if not listener.pending:
            listener.other.send(b'\1')
        listener.pending.append((self.other, self.local or b'', (guest.pid_ns, guest.internal_pid())))
        guest.unix_pending[0] += 1
        self.other = None
        self.remote, self.credentials = node.raw, listener.creator
        SeqPacket.changed(guest)
        return 0

    def accept(self, network, fd, pointer, length, flags):
        guest = network.guest
        file = guest.descriptor(fd)
        if self.limit is None or flags & ~(NONBLOCK | 0x80000):
            return -22
        if not self.pending:
            if self.nonblocking:
                return -11
            raise SocketWait(fd, file, select.POLLIN, lambda: self.accept(network, fd, pointer, length, flags))
        sock, peer, pid = self.pending[0]
        unix_output(guest, pointer, length, peer)
        state = UnixStream(bool(flags & NONBLOCK))
        state.local, state.remote, state.credentials = self.local, peer, pid
        result = network.register(sock, state, bool(flags & 0x80000))
        self.pending.popleft()
        guest.unix_pending[0] -= 1
        if not self.pending:
            os.read(file.host, 1)
        SeqPacket.changed(guest)
        return result


def unix_name_for_path(guest, path, *, follow=True):
    if not guest.unix_names or guest.volumes.lookup(path) or path == "/":
        return None
    host = guest.host_path(path) if follow else guest.host_entry(path)
    return guest.unix_names.get(str(host.relative_to(guest.root)))


def unix_output(guest, pointer, length, raw):
    if pointer:
        capacity, = guest.get(length, "<I")
        name = b"\1\0" + (raw or b"")
        if capacity:
            guest.uc.mem_write(pointer, name[:capacity])
        guest.put(length, "<I", len(name))


def unix_start(network, fd, pointer, size, bind):
    guest = network.guest
    file = guest.descriptor(fd)
    state = file.device
    if state.remote is not None:
        return -22 if bind else -106
    if not 3 <= size <= 110 or guest.get(pointer, "<H") != (1,):
        return -22
    raw = bytes(guest.uc.mem_read(pointer + 2, size - 2))
    if raw[0] == 0:
        key = raw  # 抽象名稱中間的 NUL 也屬於名稱。
    else:
        if guest.sealed_root:
            return -13
        raw = raw.split(b"\0", 1)[0] + b"\0"
        path = "/" + posixpath.normpath(posixpath.join(guest.working_directory, os.fsdecode(raw[:-1]))).lstrip("/")
        if path == VENUS_SOCKET and guest.mesa.library:
            if bind:
                return -98
            if state.bound is not None:
                return -22
            venus = VenusSocket()
            venus.connect(guest.mesa, VENUS_SOCKET)
            # dup、fork 保留同一條圖形服務連線，清掉原本的匿名端點。
            for process in guest.processes.values():
                for table in process.descriptor_tables():
                    for alias in table.values():
                        if alias.device is state:
                            os.close(alias.host)
                            alias.host, alias.device, alias.path = -1, venus, "venus-socket"
                            state.release(guest)
            return 0
        if guest.volumes.lookup(path):
            return -13
        if path == "/":
            return -98 if bind else -111
        host = guest.host_entry(path) if bind else guest.host_path(path)
        key = str(host.relative_to(guest.root))
    node = guest.unix_names.get(key)
    if bind:
        if state.bound is not None:
            return -22
        if node is not None:
            return -98
        if isinstance(key, str):
            if os.path.lexists(host):
                return -98
            if not host.parent.is_dir():
                return -2
            if not os.access(host.parent, os.W_OK | os.X_OK):
                return -13
        if len(guest.unix_names) >= 2048:
            return -28
        state.bound = UnixName(raw, key, file.proc_inode, state)
        state.local = raw
        guest.unix_names[key] = state.bound
        return 0
    if node is None:
        return -111 if isinstance(key, bytes) or os.path.lexists(host) else -2
    return state.enqueue(guest, fd, file, node)


class LinuxNetwork:
    def __init__(self, guest, file_type):
        self.guest = guest
        self.file_type = file_type
        self.snapshot_at = self.dns_at = 0
        self.wired = ()
        self.host_index = 0
        self.gateways = {}
        self.routes_at = 0
        self.dns = ()
        self.next_port = 1000

    def refresh(self):
        now = time.monotonic()
        if now < self.snapshot_at:
            return
        self.snapshot_at = now + 1
        links = host_links()
        sources = (default_source(2, "192.0.2.1"), default_source(10, "2001:db8::1"))
        name = next((name for source in sources if source for name, addresses in links.items()
                     if not name.startswith("lo") and any(address == source for _, address, _ in addresses)), None)
        if name is None:
            name = next((name for name in links if name.startswith(("en", "pdp_ip"))), None)
        self.wired = tuple(links.get(name, ()))
        try:
            self.host_index = socket.if_nametoindex(name) if name else 0
        except OSError:
            self.host_index = 0

    def refresh_routes(self):
        self.refresh()
        now = time.monotonic()
        if now >= self.routes_at:
            self.gateways = host_gateways(self.host_index)
            self.routes_at = now + 1

    def links(self):
        self.refresh()
        loopback = ((2, b"\x7f\0\0\1", 8), (10, b"\0" * 15 + b"\1", 128))
        return ((1, "lo", 772, 0x49, loopback), (2, "eth0", 1, 0x11043 if self.wired else 0x1003, self.wired))

    def node(self, path):
        if path == "/proc/net/dev":
            self.refresh()
            rows = []
            try:
                loopback = socket.if_nametoindex("lo0")
            except OSError:
                loopback = None
            for index, tx_drops, values in interface_counters():
                if index == loopback:
                    guest_name = "lo"
                elif index == self.host_index:
                    guest_name = "eth0"
                else:
                    continue
                rx, rx_errors, tx, tx_errors, collisions, rx_bytes, tx_bytes, multicast, _, dropped, _ = values
                rows.append(f"{guest_name}: {rx_bytes} {rx} {rx_errors} {dropped} 0 0 0 {multicast} "
                            f"{tx_bytes} {tx} {tx_errors} {tx_drops} 0 {collisions} 0 0")
            if not rows:
                return None
            return ("Inter-| Receive | Transmit\n face |bytes packets errs drop fifo frame compressed multicast "
                    "|bytes packets errs drop fifo colls carrier compressed\n" + "\n".join(rows) + "\n").encode()
        if path == "/etc/resolv.conf":
            now = time.monotonic()
            if now >= self.dns_at:
                self.dns = host_dns()
                self.dns_at = now + 5
            if self.dns:
                return "".join(f"nameserver {ip}\n" for ip in self.dns).encode()
        if path in ("/proc/net/route", "/proc/net/ipv6_route"):
            self.refresh_routes()
            if path == "/proc/net/route":
                header = "Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\tMask\tMTU\tWindow\tIRTT\n"
                gateway = self.gateways.get(2)
                return (header + (f"eth0\t00000000\t{int.from_bytes(gateway, 'little'):08X}\t0003\t0\t0\t0\t00000000\t0\t0\t0\n"
                                  if gateway else "")).encode()
            gateway = self.gateways.get(10)
            return (f"{'0' * 32} 00 {'0' * 32} 00 {gateway.hex()} 00000000 00000000 00000000 00000003 eth0\n"
                    if gateway else "").encode()
        if path == "/sys/class/net":
            return (("lo", stat.S_IFDIR, 0x9001), ("eth0", stat.S_IFDIR, 0x9002))
        if not path.startswith("/sys/class/net/"):
            return None
        parts = path.split("/")
        if parts[:4] != ["", "sys", "class", "net"] or len(parts) not in (5, 6) or parts[4] not in ("lo", "eth0"):
            return None
        index, name, kind, flags, _ = self.links()[parts[4] == "eth0"]
        attributes = {"ifindex": f"{index}\n", "type": f"{kind}\n", "mtu": "1500\n" if index == 2 else "65536\n",
                      "address": "02:00:00:00:00:02\n" if index == 2 else "00:00:00:00:00:00\n",
                      "operstate": "up\n" if flags & 64 else "down\n",
                      "carrier": "1\n" if flags & 64 else "0\n"}
        if len(parts) == 5:
            entries = tuple((key, stat.S_IFREG, 0x9020 + offset) for offset, key in enumerate(attributes))
            return entries + (("device", stat.S_IFDIR, 0x9040),) if name == "eth0" else entries
        if parts[5] == "device" and name == "eth0":
            return ()
        return attributes[parts[5]].encode() if parts[5] in attributes else None

    def new_socket(self, family, flags, protocol, *_):
        kind = flags & 15
        if flags & ~(15 | NONBLOCK | 0x80000):
            return -22
        cloexec = bool(flags & 0x80000)
        if family == 16 and kind in (2, 3) and protocol == 0:  # NETLINK_ROUTE
            self.next_port += 1
            return self.guest.new_fd(self.file_type("netlink-route", -1, device=RouteSocket(self.next_port),
                                                    cloexec=cloexec))
        if family == 1 and kind == 1 and protocol == 0:
            client, server = socket.socketpair()
            server.setblocking(False)
            with client:
                try:
                    return self.register(client, UnixStream(bool(flags & NONBLOCK), server), cloexec)
                except BaseException:
                    server.close()
                    raise
        if family == 1 and kind == 2 and protocol == 0:
            return self.guest.new_fd(self.file_type("interface-query", -1, device=InterfaceSocket(), cloexec=cloexec))
        if family not in FAMILIES:
            return -97
        if kind not in (1, 2):
            return -94
        with socket.socket(FAMILIES[family], kind, protocol) as sock:
            return self.register(sock, SocketState(family, kind, protocol, bool(flags & NONBLOCK)), cloexec)

    def register(self, sock, state, cloexec):
        sock.setblocking(False)
        sock.setsockopt(socket.SOL_SOCKET, getattr(socket, "SO_NOSIGPIPE", 0x1022), 1)
        fd = self.guest.new_fd(self.file_type("network-socket", sock.fileno(), device=state, cloexec=cloexec))
        sock.detach()
        return fd

    def seqpair(self, flags, output):
        g = self.guest
        if len(g.files) > 1022:
            return -24
        creator = (g.pid_ns, g.internal_pid())
        pair = [SeqPacket(bool(flags & NONBLOCK), creator, g.seqpacket_budget) for _ in range(2)]
        pair[0].peer, pair[1].peer = pair[1], pair[0]
        fds = []
        try:
            for end in pair:
                fds.append(g.new_fd(self.file_type("unix-seqpacket", -1, device=end, cloexec=bool(flags & 0x80000))))
            g.put(output, "<ii", *fds)
        except BaseException:
            for fd in fds:
                g.close(fd)
            raise
        return 0

    def socket_file(self, fd):
        file = self.guest.descriptor(fd)
        if not isinstance(file.device, SocketState):
            raise OSError(errno.ENOTSOCK, "socket")
        return file

    def address(self, pointer, length):
        if length < 2 or length > 128:
            raise OSError(errno.EINVAL, "sockaddr")
        data = self.guest.uc.mem_read(pointer, length)
        family, = struct.unpack_from("<H", data)
        if family == 2 and length >= 16:
            return socket.inet_ntop(socket.AF_INET, data[4:8]), int.from_bytes(data[2:4], "big")
        if family == 10 and length >= 28:
            self.refresh()
            scope = int.from_bytes(data[24:28], "little")
            if scope not in (0, 1, 2):
                raise OSError(errno.ENODEV, "介面索引")
            return (socket.inet_ntop(socket.AF_INET6, data[8:24]), int.from_bytes(data[2:4], "big"),
                    int.from_bytes(data[4:8], "big"), self.host_index if scope == 2 else scope)
        raise OSError(errno.EAFNOSUPPORT, "sockaddr")

    def write_address(self, pointer, length, family, address):
        if not pointer:
            return
        if family == 1:
            return unix_output(self.guest, pointer, length, b"")
        if family == 16:
            packed = struct.pack("<HHII", 16, 0, *address)
        else:
            host, port, *extra = address
            packed = struct.pack("<H", family) + struct.pack(">H", port)
            ip = socket.inet_pton(FAMILIES[family], host.split("%")[0])
            if family == 2:
                packed += ip + b"\0" * 8
            else:
                flow, scope = extra
                packed += struct.pack(">I", flow) + ip + struct.pack("<I", 2 if scope == self.host_index and scope else scope)
        size, = self.guest.get(length, "<I")
        self.guest.uc.mem_write(pointer, packed[:size])
        self.guest.put(length, "<I", len(packed))

    def bind(self, fd, pointer, length, *_):
        file = self.guest.descriptor(fd)
        if isinstance(file.device, UnixStream):
            return unix_start(self, fd, pointer, length, True)
        if isinstance(file.device, RouteSocket):
            if length != 12 or self.guest.get(pointer, "<H")[0] != 16:
                return -22
            port, file.device.groups = self.guest.get(pointer + 4, "<II")
            if port:
                file.device.port = port
            file.device.links = self.links()
        else:
            with host_socket(self.socket_file(fd)) as sock:
                sock.bind(self.address(pointer, length))
        return 0

    def connect(self, fd, pointer, length, *_):
        endpoint = self.guest.descriptor(fd).device
        if isinstance(endpoint, UnixStream):
            return unix_start(self, fd, pointer, length, False)
        if isinstance(endpoint, VenusSocket):
            if not 3 <= length <= 110 or self.guest.get(pointer, "<H") != (1,):
                return -22
            raw = bytes(self.guest.uc.mem_read(pointer + 2, length - 2))
            return endpoint.connect(self.guest.mesa, os.fsdecode(raw.split(b"\0", 1)[0]))
        file = self.socket_file(fd)
        with host_socket(file) as sock:
            error = sock.connect_ex(self.address(pointer, length))
        if error in (errno.EINPROGRESS, errno.EALREADY, errno.EAGAIN) and not file.device.nonblocking:
            def finish():
                with host_socket(file) as sock:
                    return -linux_errno(sock.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR))
            raise SocketWait(fd, file, select.POLLOUT, finish)
        return -linux_errno(error)

    def listen(self, fd, backlog, *_):
        state = self.socket_file(fd).device
        if isinstance(state, UnixStream):
            return state.listen(self.guest, backlog)
        with host_socket(self.socket_file(fd)) as sock:
            sock.listen(min(backlog, socket.SOMAXCONN))
        return 0

    def accept(self, fd, pointer, length, *_):
        return self.accept4(fd, pointer, length, 0)

    def accept4(self, fd, pointer, length, flags, *_):
        state = self.socket_file(fd).device
        if isinstance(state, UnixStream):
            return state.accept(self, fd, pointer, length, flags)
        file = self.socket_file(fd)
        if flags & ~(NONBLOCK | 0x80000):
            return -22
        try:
            with host_socket(file) as sock:
                client, address = sock.accept()
        except BlockingIOError:
            if file.device.nonblocking:
                raise
            raise SocketWait(fd, file, select.POLLIN, lambda: self.accept4(fd, pointer, length, flags))
        with client:
            self.write_address(pointer, length, file.device.family, address)
            accepted = SocketState(file.device.family, file.device.kind, file.device.protocol,
                                   bool(flags & NONBLOCK), file.device.receive_timeout, file.device.send_timeout)
            return self.register(client, accepted, bool(flags & 0x80000))

    def name(self, fd, pointer, length, peer=False):
        file = self.guest.descriptor(fd)
        if isinstance(file.device, UnixStream):
            state = file.device
            if peer and state.remote is None:
                return -107
            unix_output(self.guest, pointer, length, state.remote if peer else state.local)
            return 0
        if isinstance(file.device, SeqPacket):
            count, = self.guest.get(length, "<I")
            if count:
                self.guest.uc.mem_write(pointer, b"\x01\x00"[:count])
            self.guest.put(length, "<I", 2)
            return 0
        if isinstance(file.device, RouteSocket) and not peer:
            self.write_address(pointer, length, 16, (file.device.port, file.device.groups))
        else:
            with host_socket(self.socket_file(fd)) as sock:
                self.write_address(pointer, length, file.device.family, sock.getpeername() if peer else sock.getsockname())
        return 0

    def options(self, fd, level, option, pointer, size, get):
        endpoint = self.guest.descriptor(fd).device
        if isinstance(endpoint, UnixStream) and get and level == 1 and option in (17, 30, 38, 39):
            if option == 17:
                identity = (SeqPacket.peer_credentials(self.guest, endpoint.credentials)
                            if endpoint.credentials is not None else (0, 0xffffffff, 0xffffffff))
                value = struct.pack("<iII", *identity)
            else:
                value = struct.pack("<i", {30: int(endpoint.limit is not None), 38: 0, 39: 1}[option])
            capacity, = self.guest.get(size, "<I")
            if capacity:
                self.guest.uc.mem_write(pointer, value[:capacity])
            self.guest.put(size, "<I", min(len(value), capacity))
            return 0
        if isinstance(endpoint, SeqPacket):
            return endpoint.option(self.guest, level, option, pointer, size, get)
        file = self.socket_file(fd)
        # AArch64 Linux 的新舊 timeval 都是兩個 64 位元欄位。
        if level == 1 and option in (20, 21, 66, 67):
            key = "receive_timeout" if option in (20, 66) else "send_timeout"
            if get:
                length, = self.guest.get(size, "<I")
                micros = round(getattr(file.device, key) * 1_000_000)
                packed = struct.pack("<qq", *divmod(micros, 1_000_000))
                self.guest.uc.mem_write(pointer, packed[:length])
                self.guest.put(size, "<I", min(length, len(packed)))
            else:
                if size < 16:
                    return -22
                seconds, micros = self.guest.get(pointer, "<qq")
                if not 0 <= micros < 1_000_000:
                    return -33  # EDOM
                setattr(file.device, key, max(0, seconds + micros / 1_000_000))
            return 0
        options = {1: {2: "SO_REUSEADDR", 3: "SO_TYPE", 4: "SO_ERROR", 5: "SO_DONTROUTE", 6: "SO_BROADCAST",
                       7: "SO_SNDBUF", 8: "SO_RCVBUF", 9: "SO_KEEPALIVE", 15: "SO_REUSEPORT"},
                   0: {2: "IP_TTL"}, 6: {1: "TCP_NODELAY"}, 41: {26: "IPV6_V6ONLY"}}
        name = options.get(level, {}).get(option, "")
        code = getattr(socket, name, None)
        # Linux 的 TCP_KEEPIDLE 在 Darwin 叫 TCP_KEEPALIVE，兩者皆以秒為單位。
        if level == 6 and option in (4, 5, 6):
            code = {4: getattr(socket, "TCP_KEEPALIVE", 0x10),
                    5: getattr(socket, "TCP_KEEPINTVL", 0x101),
                    6: getattr(socket, "TCP_KEEPCNT", 0x102)}[option]
        if code is None:
            return -92
        host_level = {1: socket.SOL_SOCKET, 0: socket.IPPROTO_IP, 6: socket.IPPROTO_TCP, 41: socket.IPPROTO_IPV6}[level]
        with host_socket(file) as sock:
            if get:
                length, = self.guest.get(size, "<I")
                value = sock.getsockopt(host_level, code)
                packed = struct.pack("<i", linux_errno(value) if option == 4 and level == 1 else value)
                self.guest.uc.mem_write(pointer, packed[:length])
                self.guest.put(size, "<I", min(4, length))
            elif size >= 4:
                value, = self.guest.get(pointer, "<i")
                sock.setsockopt(host_level, code, value)
            else:
                return -22
        return 0

    def shutdown(self, fd, how, *_):
        endpoint = self.guest.descriptor(fd).device
        if isinstance(endpoint, UnixStream) and endpoint.remote is None:
            return -107
        if isinstance(endpoint, SeqPacket):
            return endpoint.shutdown(self.guest, how)
        if isinstance(endpoint, VenusSocket) and how == 2:
            endpoint.close()
            return 0
        if how > 2:
            return -22
        with host_socket(self.socket_file(fd)) as sock:
            sock.shutdown(how)
        return 0

    def ioctl(self, operation, pointer):
        links = self.links()
        if operation == 0x8910:  # SIOCGIFNAME
            index, = self.guest.get(pointer + 16, "<i")
            name = next((item[1] for item in links if item[0] == index), None)
            if name is None:
                return -19
            self.guest.uc.mem_write(pointer, name.encode().ljust(16, b"\0"))
            return 0
        if operation not in (0x8913, 0x8915, 0x8921, 0x8933):
            return -25
        name = bytes(self.guest.uc.mem_read(pointer, 16)).split(b"\0", 1)[0].decode("ascii", errors="replace")
        link = next((item for item in links if item[1] == name), None)
        if link is None:
            return -19
        index, _, _, flags, addresses = link
        if operation == 0x8913:
            self.guest.put(pointer + 16, "<H", flags & 0xffff)
        elif operation == 0x8915:
            address = next((ip for family, ip, _ in addresses if family == 2), None)
            if address is None:
                return -99
            self.guest.uc.mem_write(pointer + 16, b"\2\0\0\0" + address + b"\0" * 8)
        else:
            self.guest.put(pointer + 16, "<i", index if operation == 0x8933 else 1500 if index == 2 else 65536)
        return 0

    def vectors(self, pointer, *, receiving=False):
        name, _, iov, count, control, ancillary, _ = self.guest.get(pointer, "<QI4xQQQQi4x")
        if count > 1024 or (not receiving and control and ancillary):
            raise OSError(errno.ENOTSUP, "socket message ancillary data")
        vectors = []
        size = MAX_IO
        for offset in range(count):
            buffer, length = self.guest.get(iov + offset * 16, "<QQ")
            length = min(length, size)
            if length:
                vectors.append((buffer, length))
                size -= length
            if not size:
                break
        return name, vectors

    def sendmsg(self, fd, pointer, flags, *_):
        endpoint = self.guest.descriptor(fd).device
        files = ()
        if isinstance(endpoint, (SeqPacket, PairStream)):
            control, length = self.guest.get(pointer + 32, "<QQ")
            credentials = endpoint.credentials(self.guest) if isinstance(endpoint, SeqPacket) else None
            parsed = rights.parse_control(self.guest, control, length, credentials)
            if isinstance(parsed, int):
                return parsed
            files, explicit = parsed
            name, vectors = self.vectors(pointer, receiving=True)
            if isinstance(endpoint, SeqPacket):
                return endpoint.send(self, fd, vectors, flags, lambda: self.sendmsg(fd, pointer, flags),
                                     explicit_credentials=explicit, files=files)
        else:
            name, vectors = self.vectors(pointer)
        size, = self.guest.get(pointer + 8, "<I")
        return self.send_buffers(fd, vectors, flags, name, size, self.sendmsg, (fd, pointer, flags), files)

    def recvmsg(self, fd, pointer, flags, *_):
        endpoint = self.guest.descriptor(fd).device
        if isinstance(endpoint, SeqPacket):
            _, vectors = self.vectors(pointer, receiving=True)
            return endpoint.receive(self, fd, vectors, flags, lambda: self.recvmsg(fd, pointer, flags), header=pointer)
        if isinstance(endpoint, VenusSocket):
            return endpoint.receive_handle(self.guest, pointer, self.file_type)
        # recvmsg 的控制區是可用容量，即使發送端沒有附描述符也可以提供。
        # 通用 socket 的宿主描述符不屬於客體描述符表；接收時關閉並回報 MSG_CTRUNC。
        cloexec = flags & 0x40000000  # Linux MSG_CMSG_CLOEXEC
        ancillary = [0, 0, 0, bool(cloexec)]
        if isinstance(endpoint, PairStream) and endpoint.pending:
            ancillary[:2] = self.guest.get(pointer + 32, "<QQ")
            ptr, cap = ancillary[:2]
            needed = min(cap, 16 + 4 * len(endpoint.pending[0][2]))
            if ptr and needed and not self.guest.mapped_with_permission(ptr, ptr + needed, UC_PROT_WRITE):
                return -14
            if not self.guest.mapped_with_permission(pointer, pointer + 52, UC_PROT_WRITE):
                return -14
        name, vectors = self.vectors(pointer, receiving=True)
        file = self.guest.descriptor(fd)
        try:
            if isinstance(file.device, RouteSocket):
                size = sum(count for _, count in vectors)
                packet = self.route_packet(file.device, flags)
                if packet is None:
                    return -11
                data, sender = packet[:size], (0, 0)
                message_flags = 0x20 if len(packet) > size else 0
                returned_size = len(packet) if flags & 0x20 else len(data)
            else:
                # 若輸出與 msghdr 重疊，沿用先寫回標頭、再寫入資料的順序。
                direct = not name and all(buffer + count <= pointer or buffer >= pointer + 56
                                          for buffer, count in vectors)
                received, data, sender, message_flags = self.receive_buffers(fd, vectors, flags & ~cloexec, direct, ancillary)
                returned_size = received
        except SocketWait:
            raise SocketWait(fd, file, select.POLLIN, lambda: self.recvmsg(fd, pointer, flags))
        if sender is not None and name:
            self.write_address(name, pointer + 8, file.device.family, sender)
        elif not name:
            self.guest.put(pointer + 8, "<I", 0)
        self.guest.put(pointer + 40, "<Qi", ancillary[2], message_flags | cloexec)
        if data is not None:
            offset = 0
            for buffer, count in vectors:
                chunk = data[offset:offset + count]
                if not chunk:
                    break
                self.guest.uc.mem_write(buffer, chunk)
                offset += len(chunk)
        return returned_size

    def send(self, fd, pointer, count, flags=0, address=0, length=0):
        vectors = ((pointer, min(MAX_IO, count)),) if count else ()
        return self.send_buffers(fd, vectors, flags, address, length, self.send,
                                 (fd, pointer, count, flags, address, length))

    def read_payload(self, vectors):
        return b"".join(self.guest.uc.mem_read(buffer, count) for buffer, count in vectors)

    def send_buffers(self, fd, vectors, flags, address, length, resume, arguments, files=()):
        file = self.guest.descriptor(fd)
        if isinstance(file.device, SeqPacket):
            return file.device.send(self, fd, vectors, flags, lambda:resume(*arguments))
        if isinstance(file.device, RouteSocket):
            return self.route_request(file.device, self.read_payload(vectors))
        if isinstance(file.device, UnixStream):
            if file.device.remote is None:
                return -107
            if address:
                return -106
        if not isinstance(file.device, SocketState):
            raise OSError(errno.ENOTSOCK, "socket")
        if flags & ~(0x40 | 0x4000):  # MSG_DONTWAIT | MSG_NOSIGNAL
            return -95
        size = sum(count for _, count in vectors)
        if len(vectors) > 1 and not hasattr(socket.socket, "sendmsg"):
            size = 0
        stream = file.device if isinstance(file.device, PairStream) else None
        if stream and address:
            return -106
        held = rights.retain(self.guest, stream.peer, files) if files else ()
        try:
            with borrow_guest_buffers(self.guest.uc, vectors, size, UC_PROT_READ) as views, host_socket(file) as sock:
                if views is not None and len(views) > 1:
                    sent = sock.sendmsg(views, (), 0, self.address(address, length)) if address else sock.sendmsg(views)
                else:
                    data = views[0] if views else self.read_payload(vectors)
                    sent = sock.sendto(data, self.address(address, length)) if address else sock.send(data)
            if stream and sent:
                if held:
                    stream.peer.pending.append((stream.sent, stream.sent + sent, held))
                    held = ()
                stream.sent += sent
            return sent
        except BlockingIOError:
            if file.device.nonblocking or flags & 0x40:
                raise
            raise SocketWait(fd, file, select.POLLOUT, lambda: resume(*arguments))
        finally:
            if held:
                rights.discard(self.guest, held)

    def receive(self, fd, pointer, count, flags=0, address=0, length=0):
        file = self.guest.descriptor(fd)
        if isinstance(file.device, SeqPacket):
            return file.device.receive(self, fd, [(pointer, count)], flags,
                                       lambda: self.receive(fd, pointer, count, flags, address, length),
                                       address=address, addrlen=length)
        if isinstance(file.device, RouteSocket):
            data = self.route_packet(file.device, flags)
            if data is None:
                return -11
            self.write_address(address, length, 16, (0, 0))
            if count:
                self.guest.uc.mem_write(pointer, data[:count])
            return len(data) if flags & 0x20 else min(count, len(data))
        try:
            vectors = ((pointer, min(MAX_IO, count)),) if count else ()
            received, data, sender, _ = self.receive_buffers(fd, vectors, flags, not address)
        except SocketWait:
            raise SocketWait(fd, file, select.POLLIN, lambda: self.receive(fd, pointer, count, flags, address, length))
        if sender is not None:
            self.write_address(address, length, file.device.family, sender)
        if data:
            self.guest.uc.mem_write(pointer, data)
        return received

    def receive_buffers(self, fd, vectors, flags, direct, ancillary=None):
        file = self.socket_file(fd)
        if isinstance(file.device, UnixStream) and file.device.remote is None:
            raise OSError(errno.ENOTCONN, "socket")
        if flags & ~(2 | 0x40):  # MSG_PEEK | MSG_DONTWAIT
            raise OSError(errno.ENOTSUP, "socket message flags")
        size = sum(count for _, count in vectors)
        stream = file.device if isinstance(file.device, PairStream) else None
        if stream and stream.pending:
            start, end, held = stream.pending[0]
            # 最多取到本批資料末端，避免一次讀取跨過兩批控制訊息。
            size = min(size, end - stream.consumed)
            direct = False
        limit = size if direct and hasattr(socket.socket, "recvmsg_into") else 0
        host_flags = socket.MSG_PEEK if flags & 2 else 0
        # Darwin 即使控制區為空也可能配置 SCM_RIGHTS 描述符。接住本機 socket
        # 的控制訊息才能釋放它們；IP socket 沿用原本的資料路徑。
        control_size = 65536 if file.device.family == 1 and not isinstance(file.device, UnixStream) else 0
        try:
            with borrow_guest_buffers(self.guest.uc, vectors, limit, UC_PROT_WRITE) as views, host_socket(file) as sock:
                if views:
                    received, controls, returned, sender = sock.recvmsg_into(views, control_size, host_flags)
                    data = None
                else:
                    data, controls, returned, sender = sock.recvmsg(size, control_size, host_flags)
                    received = len(data)
            for level, kind, payload in controls:
                if (level, kind) == (socket.SOL_SOCKET, socket.SCM_RIGHTS):
                    for (descriptor,) in struct.iter_unpack("=i", payload[:len(payload) // 4 * 4]):
                        os.close(descriptor)
            message_flags = 0x20 if returned & socket.MSG_TRUNC else 0
            if controls or returned & socket.MSG_CTRUNC:
                message_flags |= 0x08
            if stream and received:
                position = stream.consumed + received
                if stream.pending and position > start:
                    if ancillary is not None:
                        ptr, cap, _, cloexec = ancillary
                        ancillary[2], truncated = rights.deliver(self.guest, held, ptr, cap, cloexec)
                        message_flags |= truncated
                    if not flags & 2:
                        stream.pending.popleft()
                        rights.discard(self.guest, held)
                if not flags & 2:
                    stream.consumed = position
            return received, data, sender, message_flags
        except BlockingIOError:
            if file.device.nonblocking or flags & 0x40:
                raise
            raise SocketWait(fd, file, select.POLLIN, None)

    def route_records(self, kind, seq, port, family=0, only_index=0):
        if kind == 26:  # RTM_GETROUTE
            self.refresh_routes()
            for af, gateway in self.gateways.items():
                if family in (0, af):
                    info = struct.pack("<8BI", af, 0, 0, 0, 254, 2, 0, 1, 0)
                    yield message(24, seq, port, info + attribute(4, struct.pack("<I", 2)) + attribute(5, gateway))
            connected = {(af, ipaddress.ip_network((address, prefix), strict=False)) for af, address, prefix in self.wired}
            for af, subnet in sorted(connected):
                if family in (0, af):
                    info = struct.pack("<8BI", af, subnet.prefixlen, 0, 0, 254, 2, 253, 1, 0)
                    yield message(24, seq, port, info + attribute(1, subnet.network_address.packed)
                                  + attribute(4, struct.pack("<I", 2)))
            return
        for index, name, device, flags, addresses in self.links():
            if only_index and index != only_index:
                continue
            if kind == 18:  # RTM_GETLINK
                info = struct.pack("<BBHiII", 0, 0, device, index, flags, 0)
                mac = b"\x02\0\0\0\0\x02" if index == 2 else b"\0" * 6
                yield message(16, seq, port, info + attribute(3, name.encode() + b"\0") + attribute(1, mac))
            elif kind == 22:  # RTM_GETADDR
                for af, address, prefix in addresses:
                    if family not in (0, af):
                        continue
                    scope = 254 if index == 1 else 253 if af == 10 and address.startswith(b"\xfe\x80") else 0
                    info = struct.pack("<BBBBI", af, prefix, 0x80, scope, index)
                    yield message(20, seq, port, info + attribute(1, address) + attribute(2, address))

    def route_ready(self, route):
        if route.groups:
            links = self.links()
            if links != route.links:
                route.links = links
                route.replies.extend(self.route_records(18, 0, 0))
        return bool(route.replies)

    def route_packet(self, route, flags):
        if not self.route_ready(route):
            return None
        return route.replies[0] if flags & 2 else route.replies.popleft()

    def route_request(self, route, data):
        if len(data) < 17 or len(route.replies) >= 64:
            return -22
        length, kind, flags, seq, port = struct.unpack_from("<IHHII", data)
        if length < 17 or length > len(data) or kind not in (18, 22, 26) or not flags & 1:
            return -95
        index = struct.unpack_from("<I", data, 20)[0] if kind in (18, 22) and length >= 24 else 0
        route.replies.extend(self.route_records(kind, seq, port or route.port, data[16], index))
        route.replies.append(message(3, seq, port or route.port, b"\0" * 4))
        return length
