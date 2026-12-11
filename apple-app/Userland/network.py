"""把 Linux 網路描述元接到 Darwin socket，並以 rtnetlink 提供 eth0。"""

import ctypes
import errno
import ipaddress
import os
import select
import socket
import stat
import struct
import time

from venus import VenusSocket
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
        if family == 1 and kind == 1 and protocol == 0 and self.guest.mesa.library:
            endpoint = VenusSocket()
            return self.guest.new_fd(self.file_type("venus-socket", -1, device=endpoint, cloexec=cloexec))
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
        with host_socket(self.socket_file(fd)) as sock:
            sock.listen(min(backlog, socket.SOMAXCONN))
        return 0

    def accept(self, fd, pointer, length, *_):
        return self.accept4(fd, pointer, length, 0)

    def accept4(self, fd, pointer, length, flags, *_):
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
        if isinstance(file.device, RouteSocket) and not peer:
            self.write_address(pointer, length, 16, (file.device.port, file.device.groups))
        else:
            with host_socket(self.socket_file(fd)) as sock:
                self.write_address(pointer, length, file.device.family, sock.getpeername() if peer else sock.getsockname())
        return 0

    def options(self, fd, level, option, pointer, size, get):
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
        if not name or not hasattr(socket, name):
            return -92
        host_level = {1: socket.SOL_SOCKET, 0: socket.IPPROTO_IP, 6: socket.IPPROTO_TCP, 41: socket.IPPROTO_IPV6}[level]
        with host_socket(file) as sock:
            if get:
                length, = self.guest.get(size, "<I")
                value = sock.getsockopt(host_level, getattr(socket, name))
                packed = struct.pack("<i", linux_errno(value) if option == 4 and level == 1 else value)
                self.guest.uc.mem_write(pointer, packed[:length])
                self.guest.put(size, "<I", min(4, length))
            elif size >= 4:
                value, = self.guest.get(pointer, "<i")
                sock.setsockopt(host_level, getattr(socket, name), value)
            else:
                return -22
        return 0

    def shutdown(self, fd, how, *_):
        endpoint = self.guest.descriptor(fd).device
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
        name, vectors = self.vectors(pointer)
        size, = self.guest.get(pointer + 8, "<I")
        return self.send_buffers(fd, vectors, flags, name, size, self.sendmsg, (fd, pointer, flags))

    def recvmsg(self, fd, pointer, flags, *_):
        endpoint = self.guest.descriptor(fd).device
        if isinstance(endpoint, VenusSocket):
            return endpoint.receive_handle(self.guest, pointer, self.file_type)
        # recvmsg 的控制區是可用容量，即使發送端沒有附描述符也可以提供。
        # 通用 socket 的宿主描述符不屬於客體描述符表；接收時關閉並回報 MSG_CTRUNC。
        cloexec = flags & 0x40000000  # Linux MSG_CMSG_CLOEXEC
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
                received, data, sender, message_flags = self.receive_buffers(fd, vectors, flags & ~cloexec, direct)
                returned_size = received
        except SocketWait:
            raise SocketWait(fd, file, select.POLLIN, lambda: self.recvmsg(fd, pointer, flags))
        if sender is not None and name:
            self.write_address(name, pointer + 8, file.device.family, sender)
        elif not name:
            self.guest.put(pointer + 8, "<I", 0)
        self.guest.put(pointer + 40, "<Qi", 0, message_flags | cloexec)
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

    def send_buffers(self, fd, vectors, flags, address, length, resume, arguments):
        file = self.guest.descriptor(fd)
        if isinstance(file.device, RouteSocket):
            return self.route_request(file.device, self.read_payload(vectors))
        if not isinstance(file.device, SocketState):
            raise OSError(errno.ENOTSOCK, "socket")
        if flags & ~(0x40 | 0x4000):  # MSG_DONTWAIT | MSG_NOSIGNAL
            return -95
        size = sum(count for _, count in vectors)
        if len(vectors) > 1 and not hasattr(socket.socket, "sendmsg"):
            size = 0
        try:
            with borrow_guest_buffers(self.guest.uc, vectors, size, UC_PROT_READ) as views, host_socket(file) as sock:
                if views is not None and len(views) > 1:
                    return sock.sendmsg(views, (), 0, self.address(address, length)) if address else sock.sendmsg(views)
                data = views[0] if views else self.read_payload(vectors)
                return sock.sendto(data, self.address(address, length)) if address else sock.send(data)
        except BlockingIOError:
            if file.device.nonblocking or flags & 0x40:
                raise
            raise SocketWait(fd, file, select.POLLOUT, lambda: resume(*arguments))

    def receive(self, fd, pointer, count, flags=0, address=0, length=0):
        file = self.guest.descriptor(fd)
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

    def receive_buffers(self, fd, vectors, flags, direct):
        file = self.socket_file(fd)
        if flags & ~(2 | 0x40):  # MSG_PEEK | MSG_DONTWAIT
            raise OSError(errno.ENOTSUP, "socket message flags")
        size = sum(count for _, count in vectors)
        limit = size if direct and hasattr(socket.socket, "recvmsg_into") else 0
        host_flags = socket.MSG_PEEK if flags & 2 else 0
        # Darwin 即使控制區為空也可能配置 SCM_RIGHTS 描述符。接住本機 socket
        # 的控制訊息才能釋放它們；IP socket 沿用原本的資料路徑。
        control_size = 65536 if file.device.family == 1 else 0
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
