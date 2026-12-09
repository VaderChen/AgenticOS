"""在 Apple 使用者空間執行 AArch64 Linux ELF。"""

from __future__ import annotations

import argparse
import errno
import fcntl
import json
import ctypes
import mmap as host_mmap
import os
import posixpath
import select
import stat
import struct
import sys
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_HOOK_INTR, UC_MODE_ARM
from unicorn.arm64_const import (UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_TPIDR_EL0,
                                UC_ARM64_REG_X0, UC_ARM64_REG_X8)

from venus import MesaRuntime, VenusSocket, SOCKET as VENUS_SOCKET
from elf_image import PROGRAM, map_image
from devices import Framebuffer, InputDevice
from graphics_service import FRAME_REQUEST, GraphicsSocket, GraphicsTransfer, OrbAnimation
from native_memory import NativeMemory, RegisterBatch, apple_acceleration
from network import InterfaceSocket, LinuxNetwork, RouteSocket, SocketState, SocketWait, linux_errno, poll_host


PAGE = 4096
STACK = 0x7FFFFF0000
STACK_SIZE = 1024 * 1024
GRAPHICS_WORKERS = frozenset(f"/opt/agenticos/graphics/{name}" for name in ("board-vulkan", "vulkan-gnu", "vulkan-musl"))


def page_up(value):
    return (value + PAGE - 1) & -PAGE


def signed(value, width=64):
    mask = (1 << width) - 1
    sign = 1 << (width - 1)
    return ((value & mask) ^ sign) - sign


@dataclass
class File:
    path: str
    host: int
    offset: int = 0
    entries: list | None = None
    device: object | None = None


@dataclass
class PollWait:
    array: int
    count: int
    generation: int
    host: dict


@dataclass
class Thread:
    tid: int
    context: object = None
    clear_tid: int = 0
    waiting: int = 0
    runnable_at: float = 0
    vfork_parent: Thread | None = None
    vfork_child: int = 0
    descriptors: dict[int, File] | None = None
    poll: PollWait | None = None
    socket_wait: SocketWait | None = None


class LinuxProcess:
    def __init__(self, root, profile, trace=False, width=1024, height=768, *, control=0, wire=1, diagnostics=None,
                 present=None, graphics=None):
        self.root = root.resolve(strict=True)
        self.profile = profile.resolve(strict=True)
        self.lock = (self.profile / "desktop.lock").open("ab")
        fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        self.trace = trace
        self.control = control
        self.wire = wire
        self.diagnostics = diagnostics if diagnostics is not None else sys.stderr
        self.cwd = "/opt/agenticos"
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.uc.hook_add(UC_HOOK_INTR, self.interrupt)
        self.framebuffer = Framebuffer(self.profile / "framebuffer.bin", width, height, present)
        self.events = InputDevice(width, height)
        self.native_memory = NativeMemory()
        self.syscall_registers = RegisterBatch((UC_ARM64_REG_X8, *range(UC_ARM64_REG_X0, UC_ARM64_REG_X0 + 6)))
        self.graphics = graphics[0] if graphics else None
        self.native_orb = OrbAnimation(self, graphics[1]) if graphics else None
        self.native_damage = graphics[2] if graphics and len(graphics) > 2 else None
        self.native_orb_mask = graphics[3] if graphics and len(graphics) > 3 else None
        self.graphics_transfer = None
        self.graphics_children = {}
        self.descriptors = {0: File("/dev/stdin", -1), 1: File("/dev/stdout", -1), 2: File("/dev/stderr", -1)}
        self.exited_children = {}
        self.devices = {"/dev/fb0": self.framebuffer, "/dev/graphics/fb0": self.framebuffer,
                        "/dev/input/event0": self.events}
        self.mesa = MesaRuntime(Path(__file__).resolve().parent)
        self.shared_maps = []
        self.network = LinuxNetwork(self, File)
        self.message_input = bytearray()
        self.serial_consumed = 0
        self.enter_after = deque()
        self.poll_generation = 0
        self.control_input = bytearray()
        self.status = None
        self.threads = [Thread(1)]
        self.next_tid = 2
        self.thread = self.threads[0]
        self.next_address = 0x40000000
        self.break_base = 0
        self.break_end = 0
        self.stopped = None
        self.calls = {17: self.getcwd, 23: self.dup, 24: self.dup3, 25: self.fcntl, 29: self.ioctl, 32: self.flock,
                      34: self.mkdirat, 35: self.unlinkat, 38: self.renameat, 46: self.ftruncate, 48: self.access,
                      49: self.chdir, 56: self.openat, 57: self.close, 59: self.pipe2, 61: self.getdents,
                      62: self.seek, 63: self.read, 64: self.write, 65: self.readv, 66: self.writev,
                      67: self.pread, 68: self.pwrite, 73: self.ppoll, 79: self.statat,
                      80: self.fstat, 82: self.sync, 83: self.sync, 93: self.exit, 94: self.exit_group,
                      96: self.set_tid_address, 98: self.futex, 99: self.set_robust_list,
                      101: self.nanosleep, 113: self.clock_gettime, 114: self.clock_getres, 115: self.clock_nanosleep,
                      124: self.yield_thread, 129: self.kill, 132: self.sigaltstack, 134: self.sigaction,
                      135: self.sigmask, 142: self.reboot, 160: self.uname, 163: self.getrlimit, 169: self.gettimeofday,
                      172: self.getpid, 173: self.getppid, 174: self.getuid, 175: self.getuid,
                      176: self.getuid, 177: self.getuid, 178: self.gettid, 179: self.sysinfo,
                      185: self.missing, 198: self.network.new_socket, 199: self.socketpair,
                      200: self.network.bind, 201: self.network.listen, 202: self.network.accept,
                      203: self.network.connect, 204: self.getsockname, 205: self.getpeername,
                      206: self.sendto, 207: self.recvfrom, 208: self.setsockopt, 209: self.getsockopt,
                      210: self.network.shutdown, 211: self.network.sendmsg, 212: self.network.recvmsg,
                      214: self.brk, 215: self.munmap,
                      220: self.clone, 221: self.execve, 222: self.mmap, 226: self.mprotect, 232: self.mincore,
                      233: self.madvise, 260: self.wait4, 261: self.prlimit, 278: self.getrandom, 279: self.memfd_create,
                      242: self.network.accept4, 291: self.statx, 439: self.access}

    def load(self, binary, arguments):
        if binary.stat().st_size > 128 * 1024 * 1024:
            raise ValueError("ELF 主程式超出大小限制")
        data = binary.read_bytes()
        image = map_image(self.uc, data, 0x10000000, 0x40000000)
        linker = None
        drivers = self.mesa.install(self)
        mesa = drivers if image.interpreter == "/lib/ld-linux-aarch64.so.1" else None
        if image.interpreter:
            linker_path = self.host_path(mesa + "/lib/ld-linux-aarch64.so.1" if mesa else image.interpreter)
            if linker_path.stat().st_size > 128 * 1024 * 1024:
                raise ValueError("ELF 動態連結器超出大小限制")
            linker = map_image(self.uc, linker_path.read_bytes(), 0x100000000, STACK - STACK_SIZE)
            if linker.interpreter:
                raise ValueError("動態連結器不可再指定另一個連結器")
        acceleration = apple_acceleration(data)
        if self.native_orb:
            self.native_orb.install(acceleration)
        if "bulkMemory" in acceleration:
            self.native_memory.install(self.uc, acceleration["bulkMemory"])
        if "edgeClear" in acceleration and os.getenv("AGENTICOS_INTERPRETED_EDGE_CLEAR") != "1":
            self.native_memory.install_edge_clear(self.uc, acceleration["edgeClear"])
        if "glyphRow" in acceleration and os.getenv("AGENTICOS_INTERPRETED_GLYPH_ROW") != "1":
            self.native_memory.install_glyph_row(self.uc, acceleration["glyphRow"])
        if "rectangleFill" in acceleration:
            self.native_memory.install_rectangle(self.uc, acceleration["rectangleFill"])
        if "glowFill" in acceleration and os.getenv("AGENTICOS_INTERPRETED_GLOW_FILL") != "1":
            self.native_memory.install_rectangle(self.uc, acceleration["glowFill"], "glow_fill")
        if os.getenv("AGENTICOS_INTERPRETED_DESKTOP_BLEND") != "1":
            if "statusFill" in acceleration:
                self.native_memory.install_rectangle(self.uc, acceleration["statusFill"], "status_fill")
            if "coverageBlend" in acceleration:
                self.native_memory.install_coverage(self.uc, acceleration["coverageBlend"])
        if ("damage" in acceleration and self.native_damage is not None and
                os.getenv("AGENTICOS_INTERPRETED_DAMAGE") != "1"):
            self.native_memory.install_damage(self.uc, acceleration["damage"], self.native_damage)
        if ("orbMask" in acceleration and self.native_orb_mask is not None and
                os.getenv("AGENTICOS_INTERPRETED_ORB_MASK") != "1"):
            self.native_memory.install_orb_mask(self.uc, acceleration["orbMask"], self.native_orb_mask)
        self.break_base = self.break_end = image.end
        self.uc.mem_map(STACK - STACK_SIZE, STACK_SIZE, 3)
        pointer = STACK

        def push(data):
            nonlocal pointer
            pointer -= len(data)
            self.uc.mem_write(pointer, data)
            return pointer

        argv = [push(arg.encode() + b"\0") for arg in arguments]
        # OpenSSL 使用保守能力遮罩，避免在客體 SIGILL 尚未完整支援時探測選配指令。
        env = [push(var + b"\0") for var in (b"HOME=/root", b"PATH=/usr/local/bin:/usr/bin:/bin:/sbin",
                                               b"LANG=C.UTF-8", b"TERM=linux", b"OPENSSL_armcap=0")]
        if mesa:
            variables = {"LD_LIBRARY_PATH": mesa + "/lib", "VK_DRIVER_FILES": mesa + "/virtio_icd.json",
                         "__EGL_VENDOR_LIBRARY_FILENAMES": mesa + "/egl_vendor.json",
                         "LIBGL_DRIVERS_PATH": mesa + "/dri", "MESA_LOADER_DRIVER_OVERRIDE": "zink",
                         "GALLIUM_DRIVER": "zink", "VN_DEBUG": "vtest", "VTEST_SOCKET_NAME": VENUS_SOCKET,
                         "EGL_PLATFORM": "surfaceless"}
            env.extend(push(f"{key}={value}\0".encode()) for key, value in variables.items())
        random = push(os.urandom(16))
        platform = push(b"aarch64\0")
        aux = (3, image.phdr, 4, PROGRAM.size, 5, image.phnum, 6, PAGE, 7, linker.base if linker else 0, 9, image.entry, 11, 1000, 12, 1000, 13, 1000, 14, 1000,
               15, platform, 16, 3, 17, 100, 23, 0, 25, random, 26, 0, 31, argv[0], 0, 0)
        words = (len(argv), *argv, 0, *env, 0, *aux)
        pointer = (pointer - len(words) * 8) & -16
        self.put(pointer, f"<{len(words)}Q", *words)
        self.uc.reg_write(UC_ARM64_REG_SP, pointer)
        self.uc.reg_write(UC_ARM64_REG_PC, linker.entry if linker else image.entry)
        self.thread.context = self.uc.context_save()

    def interrupt(self, uc, kind, _data):
        if kind != 2:
            self.stopped = f"ARM64 exception {kind} at {uc.reg_read(UC_ARM64_REG_PC):#x}"
            uc.emu_stop()
            return
        operation, *args = self.syscall_registers.read(uc)
        call = self.calls.get(operation, self.unsupported)
        result = self.invoke(call, *args)
        if self.trace:
            print(f"{self.thread.tid} {operation} {call.__name__}({', '.join(hex(v) for v in args)}) = {result}", file=self.diagnostics)
        uc.reg_write(UC_ARM64_REG_X0, result & ((1 << 64) - 1))

    def invoke(self, call, *args):
        try:
            return call(*args)
        except SocketWait as wait:
            self.thread.socket_wait = wait
            self.uc.emu_stop()
            return 0
        except UcError:
            return -errno.EFAULT
        except OSError as error:
            return -linux_errno(error.errno or errno.EIO)

    def put(self, address, fmt, *values):
        self.uc.mem_write(address, struct.pack(fmt, *values))

    def get(self, address, fmt):
        return struct.unpack(fmt, self.uc.mem_read(address, struct.calcsize(fmt)))

    def string(self, address):
        result = bytearray()
        while len(result) < 4096:
            count = min(PAGE - (address % PAGE), 4096 - len(result))
            data = self.uc.mem_read(address, count)
            end = data.find(b"\0")
            if end >= 0:
                return os.fsdecode(bytes(result + data[:end]))
            result.extend(data)
            address += count
        raise OSError(errno.ENAMETOOLONG, "guest path")

    def path(self, dirfd, pointer):
        path = self.string(pointer)
        if not path:
            raise OSError(errno.ENOENT, "guest path")
        if path.startswith("/"):
            return "/" + posixpath.normpath(path).lstrip("/")
        base = self.cwd if signed(dirfd, 32) == -100 else self.descriptor(dirfd).path
        return "/" + posixpath.normpath(posixpath.join(base, path)).lstrip("/")

    def host_path(self, path):
        host = (self.root / path.lstrip("/")).resolve()
        if not host.is_relative_to(self.root):
            raise OSError(errno.EACCES, "guest root")
        return host

    def descriptor(self, fd):
        if fd not in self.files:
            raise OSError(errno.EBADF, "guest descriptor")
        return self.files[fd]

    @property
    def files(self):
        return self.thread.descriptors if self.thread.descriptors is not None else self.descriptors

    def new_fd(self, file, minimum=0):
        fd = next((n for n in range(minimum, 1024) if n not in self.files), None)
        if fd is None:
            raise OSError(errno.EMFILE, "guest descriptors")
        self.files[fd] = file
        return fd

    def unsupported(self, *_):
        return -38

    def missing(self, *_):
        return -2

    def getcwd(self, output, count, *_):
        path = self.cwd.encode() + b"\0"
        if count < len(path):
            return -34
        self.uc.mem_write(output, path)
        return len(path)

    def chdir(self, address, *_):
        path = self.path(-100, address)
        if not self.host_path(path).is_dir():
            return -2
        self.cwd = path
        return 0

    def access(self, fd, address, mode, *_):
        path = self.path(fd, address)
        if path == "/run/agenticos-profile-frames" and os.getenv("AGENTICOS_PROFILE_DESKTOP") == "1":
            return 0
        if self.graphics and path in GRAPHICS_WORKERS:
            return 0
        if self.network.node(path) is not None:
            return -30 if mode & 2 else 0
        return 0 if path in self.devices or os.access(self.host_path(path), mode) else -2

    def openat(self, fd, address, flags, mode, *_):
        path = self.path(fd, address)
        if path in self.devices:
            if self.trace:
                print(f"open {path}", file=self.diagnostics)
            return self.new_fd(File(path, -1, device=self.devices[path]))
        node = self.network.node(path)
        if node is not None:
            if flags & (3 | 0x40 | 0x200):
                return -30
            if isinstance(node, tuple):
                return self.new_fd(File(path, -1, entries=node))
            if flags & 0x10000:
                return -20
            return self.new_fd(File(path, -1, device=node))
        host = "/dev/null" if path == "/dev/null" else self.host_path(path)
        mapped = (flags & 3) | os.O_CLOEXEC
        for abi, local in ((0x40, os.O_CREAT), (0x80, os.O_EXCL), (0x200, os.O_TRUNC), (0x400, os.O_APPEND),
                           (0x800, os.O_NONBLOCK), (0x10000, os.O_DIRECTORY), (0x20000, os.O_NOFOLLOW)):
            if flags & abi:
                mapped |= local
        return self.new_fd(File(path, os.open(host, mapped, mode & 0o777)))

    def close(self, fd, *_):
        file = self.descriptor(fd)
        del self.files[fd]
        if isinstance(file.device, VenusSocket) and not any(
                other.device is file.device for table in self.descriptor_tables() for other in table.values()):
            file.device.close()
        if file.path == "graphics-client":
            file.device.closed = True
        if file.host >= 0:
            os.close(file.host)
        return 0

    def descriptor_tables(self):
        tables = {id(self.descriptors): self.descriptors}
        for thread in self.threads:
            if thread.descriptors is not None:
                tables[id(thread.descriptors)] = thread.descriptors
        return tables.values()

    def dup(self, fd, *_):
        file = self.descriptor(fd)
        host = os.dup(file.host) if file.host >= 0 else -1
        return self.new_fd(File(file.path, host, file.offset, file.entries, file.device))

    def dup3(self, fd, target, flags, *_):
        file = self.descriptor(fd)
        if target >= 1024:
            return -9
        if fd == target or flags & ~0x80000:
            return -22
        host = os.dup(file.host) if file.host >= 0 else -1
        if target in self.files:
            self.close(target)
        self.files[target] = File(file.path, host, file.offset, file.entries, file.device)
        return target

    def pipe2(self, output, flags, *_):
        if flags & ~(0x80000 | 0x800):
            return -22
        if len(self.files) > 1022:
            return -24
        read_end, write_end = os.pipe()
        reader = self.new_fd(File("pipe", read_end))
        writer = self.new_fd(File("pipe", write_end))
        try:
            if flags & 0x800:
                os.set_blocking(read_end, False)
                os.set_blocking(write_end, False)
            self.put(output, "<ii", reader, writer)
        except (UcError, OSError):
            self.close(reader)
            self.close(writer)
            raise
        return 0

    def fcntl(self, fd, operation, value, *_):
        file = self.descriptor(fd)
        if operation in (0, 1030):
            host = os.dup(file.host) if file.host >= 0 else -1
            return self.new_fd(File(file.path, host, file.offset, file.entries, file.device), value)
        if isinstance(file.device, SocketState):
            if operation == 3:
                return 2 | (0x800 if file.device.nonblocking else 0)
            if operation == 4:
                file.device.nonblocking = bool(value & 0x800)
                return 0
        if operation in (1, 2, 3, 4):
            return 0
        return -22

    def ioctl(self, fd, operation, argument, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, InterfaceSocket)):
            return self.network.ioctl(operation, argument)
        if file.device is None or isinstance(file.device, (bytes, RouteSocket)):
            return -25
        value = file.device.ioctl(operation, argument)
        if value:
            self.uc.mem_write(argument, bytes(value))
        request = operation & 0xff
        return len(value) if file.device is self.events and (request == 6 or 0x20 <= request < 0x40) else 0

    def flock(self, fd, operation, *_):
        file = self.descriptor(fd)
        if operation not in (1, 2, 4, 5, 6, 8):
            return -22
        fcntl.flock(file.host, operation | fcntl.LOCK_NB)
        return 0

    def seek(self, fd, offset, whence, *_):
        return os.lseek(self.descriptor(fd).host, signed(offset), whence)

    def read_data(self, fd, count):
        file = self.descriptor(fd)
        count = min(count, 16 * 1024 * 1024)
        if isinstance(file.device, VenusSocket):
            return file.device.read(count)
        if file.device is self.events:
            return self.events.read(count)
        if isinstance(file.device, bytes):
            result = file.device[file.offset:file.offset + count]
            file.offset += len(result)
            return result
        if file.host < 0 and file.path == "/dev/stdin":
            if not self.message_input:
                raise BlockingIOError(errno.EAGAIN, "UART")
            result = self.message_input[:count]
            del self.message_input[:count]
            self.serial_consumed += len(result)
            while self.enter_after and self.enter_after[0] <= self.serial_consumed:
                self.enter_after.popleft()
                self.events.report([(1, 28, 1)])
                self.events.report([(1, 28, 0)])
                self.poll_generation += 1
            return result
        return os.read(file.host, count)

    def read(self, fd, pointer, count, *_):
        if isinstance(self.descriptor(fd).device, (SocketState, RouteSocket)):
            return self.network.receive(fd, pointer, count)
        data = self.read_data(fd, count)
        if data:
            self.uc.mem_write(pointer, bytes(data))
        return len(data)

    def write(self, fd, pointer, count, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, RouteSocket)):
            return self.network.send(fd, pointer, count)
        data = self.uc.mem_read(pointer, min(count, 16 * 1024 * 1024))
        if isinstance(file.device, VenusSocket):
            return file.device.write(data)
        if file.host < 0 and file.path == "/dev/stdout":
            return os.write(self.wire, data)
        if file.host < 0 and file.path == "/dev/stderr":
            return os.write(self.diagnostics.fileno(), data)
        return os.write(file.host, data)

    def readv(self, fd, vector, count, *_):
        return self.vector_io(self.read, fd, vector, count)

    def writev(self, fd, vector, count, *_):
        return self.vector_io(self.write, fd, vector, count)

    def vector_io(self, fn, fd, vector, count):
        if count > 1024:
            return -22
        total = 0
        for n in range(count):
            pointer, size = self.get(vector + n * 16, "<QQ")
            if not size:
                continue
            actual = fn(fd, pointer, size)
            total += actual
            if actual < size:
                break
        return total

    def pread(self, fd, pointer, count, offset, *_):
        data = os.pread(self.descriptor(fd).host, min(count, 16 * 1024 * 1024), signed(offset))
        if data:
            self.uc.mem_write(pointer, data)
        return len(data)

    def pwrite(self, fd, pointer, count, offset, *_):
        data = self.uc.mem_read(pointer, min(count, 16 * 1024 * 1024))
        return os.pwrite(self.descriptor(fd).host, data, signed(offset))

    def sync(self, fd, *_):
        os.fsync(self.descriptor(fd).host)
        return 0

    def mkdirat(self, fd, address, mode, *_):
        self.host_path(self.path(fd, address)).mkdir(mode=mode & 0o777)
        return 0

    def unlinkat(self, fd, address, flags, *_):
        path = self.host_path(self.path(fd, address))
        path.rmdir() if flags & 0x200 else path.unlink()
        return 0

    def renameat(self, oldfd, oldname, newfd, newname, *_):
        os.replace(self.host_path(self.path(oldfd, oldname)), self.host_path(self.path(newfd, newname)))
        return 0

    def getdents(self, fd, destination, capacity, *_):
        file = self.descriptor(fd)
        if file.entries is None:
            host = self.host_path(file.path)
            file.entries = [(entry.name, entry.stat(follow_symlinks=False).st_mode, entry.inode()) for entry in os.scandir(host)]
            file.entries.extend((name.rsplit("/", 1)[1], stat.S_IFCHR, 0x8000 + n)
                                for n, name in enumerate(self.devices) if posixpath.dirname(name) == file.path)
        result = bytearray()
        while file.offset < len(file.entries):
            name, mode, inode = file.entries[file.offset]
            name = os.fsencode(name) + b"\0"
            size = (19 + len(name) + 7) & -8
            if len(result) + size > capacity:
                break
            file.offset += 1
            result.extend(struct.pack("<QQHB", inode, file.offset, size, stat.S_IFMT(mode) >> 12))
            result.extend(name.ljust(size - 19, b"\0"))
        if result:
            self.uc.mem_write(destination, bytes(result))
        return len(result)

    def path_stat(self, fd, name, flags):
        if flags & 0x1000 and not self.string(name):
            return self.file_stat(self.descriptor(fd))
        path = self.path(fd, name)
        node = self.network.node(path)
        if isinstance(node, bytes):
            return self.file_stat(File(path, -1, device=node))
        if isinstance(node, tuple):
            return self.file_stat(File(path, -1, entries=node))
        if path in self.devices:
            return self.file_stat(File(path, -1, device=self.devices[path]))
        return os.stat(self.host_path(path), follow_symlinks=not flags & 0x100)

    def file_stat(self, file):
        if file.host >= 0:
            return os.fstat(file.host)
        if isinstance(file.device, bytes):
            return os.stat_result((stat.S_IFREG | 0o444, 0x9000, 0, 1, 1000, 1000, len(file.device), 0, 0, 0))
        if isinstance(file.entries, tuple):
            return os.stat_result((stat.S_IFDIR | 0o555, 0x9000, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if isinstance(file.device, (RouteSocket, InterfaceSocket)):
            return os.stat_result((stat.S_IFSOCK | 0o600, 0x9000, 0, 1, 1000, 1000, 0, 0, 0, 0))
        inode = list(self.devices).index(file.path) + 0x8000 if file.path in self.devices else 0x8004
        return os.stat_result((stat.S_IFCHR | 0o660, inode, 0, 1, 1000, 1000, 0, 0, 0, 0))

    def stat_result(self, info, destination):
        writable = bytearray(128)
        struct.pack_into("<QQIIIIQQqiIqqQqQqQ", writable, 0, info.st_dev, info.st_ino, info.st_mode,
                         info.st_nlink, info.st_uid, info.st_gid, getattr(info, "st_rdev", 0) or 0, 0,
                         info.st_size, PAGE, 0, getattr(info, "st_blocks", 0) or 0,
                         int(info.st_atime), 0, int(info.st_mtime), 0, int(info.st_ctime), 0)
        self.uc.mem_write(destination, bytes(writable))
        return 0

    def statat(self, fd, name, destination, flags, *_):
        return self.stat_result(self.path_stat(fd, name, flags), destination)

    def fstat(self, fd, destination, *_):
        return self.stat_result(self.file_stat(self.descriptor(fd)), destination)

    def statx(self, fd, name, flags, mask, output, *_):
        info = self.path_stat(fd, name, flags)
        result = bytearray(256)
        struct.pack_into("<IIQIIIHHQQQ", result, 0, 0x7ff, PAGE, 0, info.st_nlink, info.st_uid,
                         info.st_gid, info.st_mode, 0, info.st_ino, info.st_size, getattr(info, "st_blocks", 0) or 0)
        for position, stamp in ((64, info.st_atime), (96, info.st_ctime), (112, info.st_mtime)):
            struct.pack_into("<qI", result, position, int(stamp), 0)
        self.uc.mem_write(output, bytes(result))
        return 0

    def brk(self, address, *_):
        if not self.break_base <= address <= self.break_base + 128 * 1024 * 1024:
            return self.break_end
        end, old = page_up(address), page_up(self.break_end)
        if end > old:
            self.uc.mem_map(old, end - old, 3)
        elif end < old:
            self.uc.mem_unmap(end, old - end)
        self.break_end = address
        return address

    def mmap(self, address, length, protection, flags, fd, offset):
        if not 0 < length <= 256 * 1024 * 1024:
            return -22
        requested = length
        length = page_up(length)
        fixed = flags & (0x10 | 0x100000)
        if fixed and (address % PAGE or address < PAGE or address + length > 1 << 48):
            return -22
        if not flags & 0x20 and offset % PAGE:
            return -22
        file = None if flags & 0x20 else self.descriptor(fd)
        shared = file is not None and file.path == "venus-memory" and flags & 1
        if shared and (offset or requested > os.fstat(file.host).st_size):
            return -22
        data = os.pread(file.host, length, offset) if file and file.host >= 0 and not shared else None
        if fixed:
            overlaps = [(lo, hi) for lo, hi, _ in self.uc.mem_regions() if lo < address + length and hi >= address]
            if overlaps:
                if flags & 0x100000:
                    return -errno.EEXIST
                if file and data is None and not shared:
                    return -errno.EINVAL
                self.munmap(address, length)
        else:
            address = self.next_address
            for lo, hi, _ in sorted(self.uc.mem_regions()):
                if address + length <= lo:
                    break
                if address <= hi:
                    address = page_up(hi + 1)
            self.next_address = address + length + PAGE
        if flags & 0x20:
            self.uc.mem_map(address, length, protection & 7)
        else:
            if file.device is self.framebuffer and offset == 0 and length <= self.framebuffer.mapping_size:
                self.uc.mem_map_ptr(address, length, protection & 7, self.framebuffer.address)
                if self.native_orb:
                    self.native_orb.map(address, length, self.framebuffer.address, True)
                print(f"fbdev mmap {self.framebuffer.width}x{self.framebuffer.height}", file=self.diagnostics, flush=True)
            elif isinstance(file.device, GraphicsTransfer) and offset == 0 and flags & 1:
                transfer = file.device
                location = transfer.map(length)
                if not location:
                    return -22
                try:
                    self.uc.mem_map_ptr(address, length, protection & 7, location)
                except UcError:
                    transfer.close()
                    raise
                self.shared_maps.append((transfer, [(address, address + length)]))
                if self.native_orb:
                    self.native_orb.map(address, length, location, False)
            elif shared:
                mapping = host_mmap.mmap(file.host, requested, flags=host_mmap.MAP_SHARED,
                                         prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
                try:
                    pointer = ctypes.addressof(ctypes.c_ubyte.from_buffer(mapping))
                    self.uc.mem_map_ptr(address, length, protection & 7, pointer)
                except Exception:
                    mapping.close()
                    raise
                self.shared_maps.append((mapping, [(address, address + length)]))
            elif file.host >= 0:
                self.uc.mem_map(address, length, protection & 7)
                if data:
                    self.uc.mem_write(address, data)
            else:
                return -19
        return address

    def munmap(self, address, length, *_):
        if not length or address % PAGE or address + length > 1 << 48:
            return -22
        length = page_up(length)
        for lo, hi, _ in list(self.uc.mem_regions()):
            start, end = max(address, lo), min(address + length, hi + 1)
            if start < end:
                self.uc.mem_unmap(start, end - start)
        remaining = []
        stop = address + length
        for mapping, spans in self.shared_maps:
            spans = [(a, b) for lo, hi in spans for a, b in ((lo, min(hi, address)), (max(lo, stop), hi)) if a < b]
            if spans:
                remaining.append((mapping, spans))
            else:
                mapping.close()
        self.shared_maps = remaining
        if self.native_orb:
            self.native_orb.unmap(address, length)
        return 0

    def mprotect(self, address, length, protection, *_):
        self.uc.mem_protect(address, page_up(length), protection & 7)
        return 0

    def mincore(self, address, length, output, *_):
        if length > 256 * 1024 * 1024:
            return -22
        self.uc.mem_write(output, b"\1" * (page_up(length) // PAGE))
        return 0

    def madvise(self, *_):
        return 0

    def getsockname(self, fd, pointer, length, *_):
        return self.network.name(fd, pointer, length)

    def getpeername(self, fd, pointer, length, *_):
        return self.network.name(fd, pointer, length, peer=True)

    def setsockopt(self, fd, level, option, pointer, size, *_):
        return self.network.options(fd, level, option, pointer, size, get=False)

    def getsockopt(self, fd, level, option, pointer, size, *_):
        return self.network.options(fd, level, option, pointer, size, get=True)

    def memfd_create(self, name, flags, *_):
        if not self.graphics or self.string(name) != "agenticos-frame" or flags != 1:
            return -38
        transfer = GraphicsTransfer()
        fd = self.new_fd(File("graphics-transfer", -1, device=transfer))
        self.graphics_transfer = transfer
        return fd

    def ftruncate(self, fd, size, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, GraphicsTransfer):
            return file.device.resize(size)
        if file.host < 0:
            return -22
        os.ftruncate(file.host, signed(size))
        return 0

    def socketpair(self, family, kind, protocol, output, *_):
        transfer = self.graphics_transfer
        if not transfer or not transfer.address or (family, kind & ~0x80000, protocol) != (1, 5, 0):
            return -97
        if len(self.files) > 1022:
            return -24
        connection = GraphicsSocket(transfer, self.graphics)
        client = self.new_fd(File("graphics-client", -1, device=connection))
        worker = self.new_fd(File("graphics-worker", -1, device=connection))
        try:
            self.put(output, "<ii", client, worker)
        except UcError:
            self.close(client)
            self.close(worker)
            raise
        return 0

    def sendto(self, fd, source, count, flags, address, _length):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, RouteSocket)):
            return self.network.send(fd, source, count, flags, address, _length)
        if file.path != "graphics-client" or address:
            return -88
        if count != FRAME_REQUEST.size:
            return -22
        sent = file.device.send(bytes(self.uc.mem_read(source, count)))
        if sent > 0:
            self.poll_generation += 1
        return sent

    def recvfrom(self, fd, output, count, flags, address, _length):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, RouteSocket)):
            return self.network.receive(fd, output, count, flags, address, _length)
        if file.path != "graphics-client" or address:
            return -88
        result, data = file.device.receive(count, flags)
        if data:
            self.uc.mem_write(output, data)
        return result

    def kill(self, pid, signal, *_):
        connection = self.graphics_children.get(pid)
        if not connection:
            return -3
        if signal == 9:
            connection.closed = True
        return 0 if signal in (0, 9) else -22

    def clock_gettime(self, clock, output, *_):
        stamp = time.time_ns() if clock in (0, 5) else time.monotonic_ns()
        self.put(output, "<qq", *divmod(stamp, 1_000_000_000))
        return 0

    def clock_getres(self, clock, output, *_):
        if output:
            self.put(output, "<qq", 0, 1)
        return 0

    def gettimeofday(self, output, zone, *_):
        if output:
            self.put(output, "<qq", *divmod(time.time_ns() // 1000, 1_000_000))
        if zone:
            self.put(zone, "<ii", 0, 0)
        return 0

    def uname(self, output, *_):
        fields = (b"Linux", b"agenticos", b"6.12.0", b"AgenticOS Apple userland", b"aarch64", b"(none)")
        self.uc.mem_write(output, b"".join(part.ljust(65, b"\0") for part in fields))
        return 0

    def getrandom(self, output, count, *_):
        count = min(count, 256 * 1024)
        if count:
            self.uc.mem_write(output, os.urandom(count))
        return count

    def sysinfo(self, output, *_):
        result = bytearray(112)
        struct.pack_into("<q", result, 0, int(time.monotonic()))
        struct.pack_into("<QQ", result, 32, 1024 ** 3, 800 * 1024 ** 2)
        struct.pack_into("<H", result, 80, len(self.threads))
        struct.pack_into("<I", result, 104, 1)
        self.uc.mem_write(output, bytes(result))
        return 0

    def getrlimit(self, resource, output, *_):
        size = STACK_SIZE if resource == 3 else 1024 if resource == 7 else (1 << 64) - 1
        self.put(output, "<QQ", size, size)
        return 0

    def prlimit(self, pid, resource, new, old, *_):
        if old:
            return self.getrlimit(resource, old)
        return 0 if not new else -1

    def sigaltstack(self, new, old, *_):
        if old:
            self.put(old, "<QIIQ", 0, 2, 0, 0)
        return 0

    def sigaction(self, number, new, old, size, *_):
        if old:
            self.uc.mem_write(old, bytes(32))
        return 0

    def sigmask(self, how, new, old, size, *_):
        if old:
            self.put(old, "<Q", 0)
        return 0

    def set_robust_list(self, *_):
        return 0

    def getpid(self, *_):
        return self.thread.tid if self.thread.vfork_parent else 1

    def getppid(self, *_):
        return 1 if self.thread.vfork_parent else 0

    def getuid(self, *_):
        return 1000

    def gettid(self, *_):
        return self.thread.tid

    def set_tid_address(self, address, *_):
        self.thread.clear_tid = address
        return self.thread.tid

    def clone(self, flags, stack, parent_tid, tls, child_tid, *_):
        if flags == 17 and not stack:  # fork 的子程序由 App 內的圖形服務接手。
            for file in self.files.values():
                if file.path == "graphics-worker" and not file.device.pid and file.device.transfer.address:
                    pid = self.next_tid
                    self.next_tid += 1
                    file.device.start(pid)
                    self.graphics_children[pid] = file.device
                    self.poll_generation += 1
                    return pid
        vfork = flags == 0x4111  # CLONE_VM | CLONE_VFORK | SIGCHLD
        if not (flags & 0x10000 or vfork) or not stack or len(self.threads) >= 32:
            return -38
        if self.thread.vfork_parent:
            return -38
        tid = self.next_tid
        self.next_tid += 1
        parent = self.uc.context_save()
        self.uc.reg_write(UC_ARM64_REG_X0, 0)
        self.uc.reg_write(UC_ARM64_REG_SP, stack)
        if flags & 0x80000:
            self.uc.reg_write(UC_ARM64_REG_TPIDR_EL0, tls)
        child = self.uc.context_save()
        self.uc.context_restore(parent)
        if flags & 0x100000:
            self.put(parent_tid, "<I", tid)
        if flags & 0x1000000:
            self.put(child_tid, "<I", tid)
        thread = Thread(tid, child, child_tid if flags & 0x200000 else 0)
        if vfork:
            thread.descriptors = {}
            try:
                for fd, file in self.files.items():
                    host = os.dup(file.host) if file.host >= 0 else -1
                    thread.descriptors[fd] = File(file.path, host, file.offset, file.entries, file.device)
            except OSError:
                for file in thread.descriptors.values():
                    if file.host >= 0:
                        os.close(file.host)
                raise
            thread.vfork_parent = self.thread
            self.thread.vfork_child = tid
            self.uc.emu_stop()
        self.threads.append(thread)
        return tid

    def execve(self, address, _argv, _env, *_):
        path = self.path(-100, address)
        # 這個環境沒有 Linux init。電源命令只關閉此相容層工作階段。
        if self.thread.vfork_parent and path == "/sbin/poweroff":
            return self.poweroff()
        return -38

    def reboot(self, magic, magic2, command, *_):
        if magic & 0xffffffff != 0xfee1dead or magic2 not in (672274793, 85072278, 369367448, 537993216):
            return -22
        return self.poweroff() if command == 0x4321fedc else -38

    def poweroff(self):
        for file in self.descriptors.values():
            if (file.host >= 0 and fcntl.fcntl(file.host, fcntl.F_GETFL) & os.O_ACCMODE
                    and stat.S_ISREG(os.fstat(file.host).st_mode)):
                os.fsync(file.host)
        print("linux_session_poweroff", file=self.diagnostics, flush=True)
        self.status = 0
        self.uc.emu_stop()
        return 0

    def wait4(self, pid, status, options, usage, *_):
        connection = self.graphics_children.get(pid)
        if connection:
            if not connection.closed:
                return 0 if options & 1 else -11
            if status:
                self.put(status, "<i", 0)
            if usage:
                self.uc.mem_write(usage, bytes(144))
            del self.graphics_children[pid]
            return pid
        key = (self.thread.tid, pid)
        if key not in self.exited_children:
            return -10
        if status:
            self.put(status, "<i", self.exited_children[key])
        if usage:
            self.uc.mem_write(usage, bytes(144))
        del self.exited_children[key]
        return pid

    def exit(self, code, *_):
        if self.thread.vfork_parent:
            parent = self.thread.vfork_parent
            for fd in list(self.files):
                self.close(fd)
            parent.vfork_child = 0
            self.exited_children[parent.tid, self.thread.tid] = (code & 255) << 8
        if self.thread.clear_tid:
            self.put(self.thread.clear_tid, "<I", 0)
            self.wake(self.thread.clear_tid, 1)
        self.threads.remove(self.thread)
        if not self.threads:
            self.status = code & 255
        self.uc.emu_stop()
        return 0

    def exit_group(self, code, *_):
        if self.thread.vfork_parent:
            return self.exit(code)
        self.status = code & 255
        self.uc.emu_stop()
        return 0

    def wake(self, address, limit):
        waiting = [thread for thread in self.threads if thread.waiting == address][:limit]
        for thread in waiting:
            thread.waiting = 0
            thread.runnable_at = 0
        return len(waiting)

    def futex(self, address, operation, value, timeout, _, bitset):
        kind = operation & 127
        if kind in (1, 10):
            return self.wake(address, value)
        if kind in (0, 9):
            if self.get(address, "<I")[0] != value:
                return -11
            when = float("inf")
            if timeout:
                secs, ns = self.get(timeout, "<qq")
                when = secs + ns / 1_000_000_000
                if kind == 0:
                    when += time.monotonic()
                elif operation & 256:
                    when += time.monotonic() - time.time()
            self.thread.waiting = address
            self.thread.runnable_at = when
            self.uc.emu_stop()
            return 0
        return -38

    def yield_thread(self, *_):
        self.uc.emu_stop()
        return 0

    def nanosleep(self, request, remainder, *_):
        return self.clock_nanosleep(1, 0, request, remainder)

    def clock_nanosleep(self, clock, flags, request, remainder, *_):
        if clock not in (0, 1, 7) or flags not in (0, 1):
            return -22
        seconds, nanos = self.get(request, "<qq")
        if seconds < 0 or not 0 <= nanos < 1_000_000_000:
            return -22
        delay = seconds * 1_000_000_000 + nanos
        if flags:
            delay -= time.time_ns() if clock == 0 else time.monotonic_ns()
        self.thread.runnable_at = time.monotonic() + max(0, delay) / 1_000_000_000
        self.uc.emu_stop()
        return 0

    def poll_ready(self, array, count):
        ready = 0
        pollfds = self.uc.mem_read(array, count * 8) if count else bytearray()
        host_events = poll_host(self.host_poll_fds(pollfds))
        changed = False
        for slot, (fd, events, previous) in enumerate(struct.iter_unpack("<ihh", pollfds)):
            returned = 0
            file = self.files.get(fd)
            if fd == 0 and self.message_input:
                returned = events & 1
            elif file is None:
                returned = 32 if fd >= 0 else 0
            elif file.device is self.events and self.events.pending:
                returned = events & 1
            elif isinstance(file.device, GraphicsSocket):
                socket = file.device
                returned = (events & 1 if socket.replies else 0) | (16 if socket.closed else 0)
            elif isinstance(file.device, RouteSocket):
                returned = events & (5 if self.network.route_ready(file.device) else 4)
            elif isinstance(file.device, VenusSocket):
                returned = (events & 1 if file.device.output or file.device.handles else 0) | (events & 4)
                if file.device.closed:
                    returned |= 16
            elif isinstance(file.device, SocketState) or file.path == "venus-fence":
                returned = host_events.get(file.host, 0) & (events | 56)
            if returned != previous:
                struct.pack_into("<h", pollfds, slot * 8 + 6, returned)
                changed = True
            ready += bool(returned)
        if changed:
            self.uc.mem_write(array, bytes(pollfds))
        return ready

    def host_poll_fds(self, pollfds):
        descriptors = {}
        for fd, events, _ in struct.iter_unpack("<ihh", pollfds):
            file = self.files.get(fd)
            if file is not None and (isinstance(file.device, SocketState) or file.path == "venus-fence"):
                descriptors[file.host] = descriptors.get(file.host, 0) | events
        return descriptors

    def ppoll(self, array, count, timeout, *_):
        if count > 1024:
            return -22
        deadline = float("inf")
        delay = None
        if timeout:
            secs, nanos = self.get(timeout, "<qq")
            if secs < 0 or not 0 <= nanos < 1_000_000_000:
                return -22
            delay = secs + nanos / 1_000_000_000
            deadline = time.monotonic() + delay
        ready = self.poll_ready(array, count)
        if not ready and delay != 0:
            host = self.host_poll_fds(self.uc.mem_read(array, count * 8)) if count else {}
            self.thread.poll = PollWait(array, count, self.poll_generation, host)
            self.thread.runnable_at = deadline
            self.uc.emu_stop()
        return ready

    def read_control(self):
        try:
            data = os.read(self.control, 32768)
        except BlockingIOError:
            return
        if not data:
            self.status = 0
            return
        self.control_input.extend(data)
        while b"\n" in self.control_input:
            line, _, remainder = self.control_input.partition(b"\n")
            self.control_input = remainder
            message = json.loads(line)
            kind, *values = message
            if kind in ("pointer", "key", "scroll", "frame", "text-enter"):
                self.poll_generation += 1
            if kind == "pointer":
                self.events.pointer(*values)
            elif kind == "key":
                self.events.report([(1, int(values[0]), int(values[1]))])
            elif kind == "scroll":
                self.events.report([(2, 8, int(values[0]))])
            elif kind in ("frame", "text-enter"):
                frame_type, text = values if kind == "frame" else ("V", values[0])
                data = text.encode()
                if len(frame_type) == 1 and frame_type.isascii() and len(data) <= 16384:
                    self.message_input.extend(struct.pack("<2scH", b"\xa5\x5a", frame_type.encode(), len(data)) + data)
                    if kind == "text-enter":
                        # 先讓桌面讀完字元，再由 evdev 送出 Enter。
                        self.enter_after.append(self.serial_consumed + len(self.message_input))
            elif kind == "exit":
                self.status = 0
            elif kind == "diagnostic":
                print(str(values[0])[:512], file=self.diagnostics, flush=True)
            elif kind == "display-refresh":
                refresh = int(values[0])
                if 1_000 <= refresh <= 240_000 and self.framebuffer.refresh != refresh:
                    self.framebuffer.refresh = refresh
                    print(f"display_refresh_millihertz={refresh}", file=self.diagnostics, flush=True)

    def run(self):
        os.set_blocking(self.control, False)
        while self.status is None and not self.stopped:
            self.read_control()
            if self.status is not None:
                break
            ran = False
            wake_at = float("inf")
            wait_host = {}
            for thread in self.threads.copy():
                if thread.vfork_child:
                    continue
                self.thread = thread
                socket_wait = thread.socket_wait
                if socket_wait and not socket_wait.ready(self.files):
                    fd = socket_wait.file.host
                    wait_host[fd] = wait_host.get(fd, 0) | socket_wait.events
                    continue
                now = time.monotonic()
                poll = thread.poll
                input_arrived = poll and poll.generation != self.poll_generation
                if thread.runnable_at > now and not input_arrived and not (poll and poll.host):
                    wake_at = min(wake_at, thread.runnable_at)
                    continue
                self.uc.context_restore(thread.context)
                if socket_wait:
                    thread.socket_wait = None
                    result = self.invoke(socket_wait.resume) if self.files.get(socket_wait.fd) is socket_wait.file else -9
                    if thread.socket_wait:
                        fd = thread.socket_wait.file.host
                        wait_host[fd] = wait_host.get(fd, 0) | thread.socket_wait.events
                        continue
                    self.uc.reg_write(UC_ARM64_REG_X0, result & ((1 << 64) - 1))
                if poll:
                    try:
                        ready = self.poll_ready(poll.array, poll.count)
                    except UcError:
                        ready = -14
                    if not ready and thread.runnable_at > now:
                        poll.generation = self.poll_generation
                        poll.host = self.host_poll_fds(self.uc.mem_read(poll.array, poll.count * 8)) if poll.count else {}
                        for fd, events in poll.host.items():
                            wait_host[fd] = wait_host.get(fd, 0) | events
                        wake_at = min(wake_at, thread.runnable_at)
                        continue
                    thread.poll = None
                    thread.runnable_at = 0
                    self.uc.reg_write(UC_ARM64_REG_X0, ready & ((1 << 64) - 1))
                if thread.waiting:
                    thread.waiting = 0
                    self.uc.reg_write(UC_ARM64_REG_X0, (1 << 64) - 110)
                self.uc.emu_start(self.uc.reg_read(UC_ARM64_REG_PC), 0, count=80000)
                self.uc.context_update(thread.context)
                ran = True
                if self.status is not None or self.stopped:
                    break
            if not ran:
                delay = None if wake_at == float("inf") else max(0, wake_at - time.monotonic())
                if wait_host:
                    timeout = -1 if delay is None else min(2**31 - 1, int(delay * 1000 + 0.999))
                    poll_host({**wait_host, self.control: select.POLLIN}, timeout)
                else:
                    select.select([self.control], [], [], delay)
        if self.stopped:
            raise RuntimeError(self.stopped)
        return self.status

    def shutdown(self):
        for table in self.descriptor_tables():
            for file in table.values():
                if isinstance(file.device, VenusSocket):
                    file.device.close()
                if file.host >= 0:
                    os.close(file.host)
            table.clear()
        self.threads.clear()
        self.thread = None
        if self.native_orb:
            self.native_orb.close()
        self.native_memory.close(self.uc, self.diagnostics)
        self.uc = None
        for mapping, _ in self.shared_maps:
            mapping.close()
        self.shared_maps.clear()
        self.graphics = None
        self.native_orb = None
        self.native_orb_mask = None
        self.graphics_children.clear()
        self.framebuffer.memory.close()
        self.lock.close()


def run_mesa_smoke(folder, executable, control, output, diagnostics):
    # 測試程式和客體可寫區均與已安裝的 AgenticOS 環境隔離。
    root = folder / "linux"
    root.mkdir()
    (root / "tmp").mkdir()
    probe = LinuxProcess(root, folder, control=control, wire=output, diagnostics=diagnostics, width=64, height=64)
    try:
        probe.load(executable, ["/opt/agenticos/mesa-smoke"])
        return probe.run()
    finally:
        probe.shutdown()


def run_embedded(root, profile, control, wire, log, present, graphics, width, height):
    import traceback

    with os.fdopen(os.dup(log), "w", encoding="utf-8", buffering=1) as diagnostics:
        process = None
        try:
            if os.getenv("AGENTICOS_MESA_SMOKE") == "1":
                import tempfile
                executable = Path(tempfile.gettempdir()) / "agenticos-mesa-smoke.elf"
                with tempfile.TemporaryDirectory() as folder:
                    status = run_mesa_smoke(Path(folder), executable, control, log, diagnostics)
                    print(f"mesa_smoke status={status}", file=diagnostics)
                    if status:
                        return status
            process = LinuxProcess(Path(root), Path(profile), control=control, wire=wire, diagnostics=diagnostics,
                                   present=present, graphics=graphics, width=width, height=height)
            print(f"display_framebuffer width={width} height={height}", file=diagnostics)
            entry = "/opt/agenticos/agenticos-desktop"
            process.load(process.host_path(entry), [entry, "/var/lib/agenticos/system-volume.img"])
            return process.run()
        except Exception:
            traceback.print_exc(file=diagnostics)
            return 126
        finally:
            if process is not None:
                process.shutdown()


def unpack_embedded(archive, target):
    import tarfile

    with tarfile.open(archive, "r:gz") as release:
        release.extractall(target, filter="data")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--width", type=int, default=1024)
    parser.add_argument("--height", type=int, default=768)
    parser.add_argument("--trace", action="store_true")
    parser.add_argument("arguments", nargs="+")
    args = parser.parse_args()
    if not (0 < args.width <= 4096 and 0 < args.height <= 4096 and args.width * args.height <= 4096 * 2160):
        parser.error("framebuffer 解析度超出支援範圍")
    print(f"display_framebuffer width={args.width} height={args.height}", file=sys.stderr)
    process = LinuxProcess(args.root, args.profile, args.trace, width=args.width, height=args.height)
    source = process.host_path(args.arguments[0])
    try:
        process.load(source, args.arguments)
        return process.run()
    except UcError as error:
        address = process.uc.reg_read(UC_ARM64_REG_PC)
        print(f"ARM64 {address:#x}: {error}", file=sys.stderr)
        return 126
    finally:
        process.shutdown()


if __name__ == "__main__":
    sys.exit(main())
