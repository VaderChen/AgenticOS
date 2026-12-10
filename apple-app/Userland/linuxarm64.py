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
import socket
import stat
import struct
import sys
import time
from collections import deque
from dataclasses import dataclass, replace
from itertools import count
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_HOOK_INTR, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn.arm64_const import (UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_TPIDR_EL0,
                                UC_ARM64_REG_X0, UC_ARM64_REG_X8)

from venus import MesaRuntime, VenusSocket, SOCKET as VENUS_SOCKET
from elf_image import PROGRAM, map_image
from devices import Framebuffer, InputDevice
from graphics_service import FRAME_REQUEST, GraphicsSocket, GraphicsTransfer, OrbAnimation
from native_memory import (DIRECT_IO_MIN, HOST_PAGE_SIZE, NativeMemory, RegisterBatch, apple_acceleration,
                           borrow_guest_buffers, enable_linux_clocks, linux_clock_calls, ram_view,
                           snapshot_private_pages)
from network import InterfaceSocket, LinuxNetwork, RouteSocket, SocketState, SocketWait, linux_errno, poll_host
from sound import CONTROL, PcmStream, SoundCard, SoundControl
from signals import SIGILL, SignalState
from terminal import PTS, PtyEnd, TerminalContext, TerminalTable
from guest_shell import install_shell


PAGE = 4096
MAX_FILE_IO = 16 * 1024 * 1024
O_NONBLOCK = 0x800
O_CLOEXEC = 0x80000
F_SETNOSIGPIPE = getattr(fcntl, "F_SETNOSIGPIPE", 73)
LEADER_PID = 2  # PID 1 保留給 Linux init 的識別，桌面程序使用獨立 PID。
STACK = 0x7FFFFF0000
STACK_SIZE = 1024 * 1024
GRAPHICS_WORKERS = frozenset(f"/opt/agenticos/graphics/{name}" for name in ("board-vulkan", "vulkan-gnu", "vulkan-musl"))
BOOT_CLOCK = getattr(time, "CLOCK_BOOTTIME", getattr(time, "CLOCK_MONOTONIC_RAW", time.CLOCK_MONOTONIC))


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
    cloexec: bool = False

    def copy(self, *, cloexec=None):
        file = replace(self, host=os.dup(self.host) if self.host >= 0 else -1,
                       cloexec=self.cloexec if cloexec is None else cloexec)
        if isinstance(file.device, PtyEnd):
            file.device.retain()
        return file


@dataclass
class PipeEnd:
    access: int
    nonblocking: bool


@dataclass
class Backing:
    """持有 Unicorn 外部配置的宿主記憶體。"""
    mapping: object | None
    address: int
    base: int
    references: int = 1
    owns_mapping: bool = True
    shared_on_fork: bool = True
    venus_memory: bool = False

    def release(self):
        self.references -= 1
        if not self.references and self.mapping is not None:
            if self.owns_mapping:
                self.mapping.close()
            self.mapping = None


@dataclass
class PollWait:
    array: int
    count: int
    generation: int
    host: dict


@dataclass
class ChildExit:
    status: int
    sid: int
    group: int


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
    child_wait: tuple | None = None
    frame_completion: int | None = None
    cwd: str | None = None
    signal_mask: int = 0
    signal_stack: tuple = (0, 2, 0)
    signal_actions: dict | None = None
    terminal: TerminalContext | None = None


class LinuxProcess:
    def __init__(self, root, profile, trace=False, width=1024, height=768, *, control=0, wire=1, diagnostics=None,
                 present=None, graphics=None, surface=0, parent=None, pid=LEADER_PID, ppid=1):
        self.pid, self.ppid = pid, ppid
        self.processes = parent.processes if parent else {}
        self.exited_children = parent.exited_children if parent else {}
        self.identifiers = parent.identifiers if parent else count(LEADER_PID + 1)
        self.root = parent.root if parent else root.resolve(strict=True)
        self.profile = parent.profile if parent else profile.resolve(strict=True)
        self.lock = None
        if parent is None:
            self.lock = (self.profile / "desktop.lock").open("ab")
            fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        self.trace = trace
        self.control = control
        self.wire = wire
        self.diagnostics = diagnostics if diagnostics is not None else sys.stderr
        self.cwd = "/opt/agenticos"
        self.executable_path = parent.executable_path if parent else ""
        self.app_library = None
        self.app_library_input = bytearray()
        self.app_library_output = bytearray()
        self.app_library_language = None
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.uc.hook_add(UC_HOOK_INTR, self.interrupt)
        if enable_linux_clocks is not None and not trace and os.getenv("AGENTICOS_PYTHON_CLOCK") != "1":
            enable_linux_clocks(self.uc._uch)
        self.framebuffer = parent.framebuffer if parent else Framebuffer(
            self.profile / "framebuffer.bin", width, height, present, surface)
        self.overlap_frame_snapshot = False
        self.frame_snapshot_pending = False
        self.events = parent.events if parent else InputDevice(width, height)
        self.native_memory = NativeMemory()
        self.syscall_registers = RegisterBatch((UC_ARM64_REG_X8, *range(UC_ARM64_REG_X0, UC_ARM64_REG_X0 + 6)))
        self.graphics_callbacks = graphics
        self.graphics = graphics[0] if graphics else None
        self.native_orb = OrbAnimation(self, graphics[1]) if graphics else None
        self.native_damage = graphics[2] if graphics and len(graphics) > 2 else None
        self.native_orb_mask = graphics[3] if graphics and len(graphics) > 3 else None
        self.allocate_graphics = graphics[4] if graphics and len(graphics) > 4 else None
        self.graphics_transfer = None
        self.graphics_children = {}
        self.descriptors = {0: File("/dev/stdin", -1), 1: File("/dev/stdout", -1), 2: File("/dev/stderr", -1)}
        self.devices = {"/dev/fb0": self.framebuffer, "/dev/graphics/fb0": self.framebuffer,
                        "/dev/input/event0": self.events}
        self.mesa = parent.mesa if parent else MesaRuntime(Path(__file__).resolve().parent, self.diagnostics)
        self.host_mappings = []
        self.direct_file_maps = 0
        self.direct_file_map_bytes = 0
        self.network = LinuxNetwork(self, File)
        self.audio = parent.audio if parent else SoundCard(Path(__file__).resolve().parent)
        self.terminals = parent.terminals if parent else TerminalTable(File)
        self.tty_context = replace(parent.terminal_context) if parent else TerminalContext(pid, pid)
        self.pending_signals = set()
        self.message_input = bytearray()
        self.serial_consumed = 0
        self.enter_after = deque()
        self.poll_generation = 0
        self.control_input = bytearray()
        self.status = None
        self.exit_signal = 0
        self.threads = [Thread(pid)]
        self.thread = self.threads[0]
        self.next_address = 0x40000000
        self.break_base = 0
        self.break_end = 0
        self.stopped = None
        self.pending_exec = None
        self.signals = SignalState(self, STACK)
        self.calls = {17: self.getcwd, 23: self.dup, 24: self.dup3, 25: self.fcntl, 29: self.ioctl, 32: self.flock,
                      34: self.mkdirat, 35: self.unlinkat, 38: self.renameat, 46: self.ftruncate, 48: self.access,
                      49: self.chdir, 50: self.fchdir, 55: self.fchown, 56: self.openat, 57: self.close, 59: self.pipe2,
                      61: self.getdents,
                      62: self.seek, 63: self.read, 64: self.write, 65: self.readv, 66: self.writev,
                      67: self.pread, 68: self.pwrite, 73: self.ppoll, 78: self.readlinkat, 79: self.statat,
                      80: self.fstat, 82: self.sync, 83: self.sync, 93: self.exit, 94: self.exit_group,
                      96: self.set_tid_address, 98: self.futex, 99: self.set_robust_list,
                      101: self.nanosleep, 113: self.clock_gettime, 114: self.clock_getres, 115: self.clock_nanosleep,
                      124: self.yield_thread, 129: self.kill, 132: self.signals.altstack, 134: self.signals.action,
                      135: self.signals.mask, 139: self.signals.sigreturn, 142: self.reboot, 144: self.setuid,
                      146: self.setuid, 154: self.setpgid,
                      155: self.getpgid, 156: self.getsid, 157: self.setsid, 160: self.uname,
                      163: self.getrlimit, 167: self.prctl, 169: self.gettimeofday,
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
        if parent is None:
            self.processes[pid] = self

    def load(self, binary, arguments, environment=None, executable=None):
        if executable is None:
            try:
                executable = "/" + binary.relative_to(self.root).as_posix()
            except ValueError:
                executable = arguments[0]
        self.executable_path = executable
        if binary.stat().st_size > 128 * 1024 * 1024:
            raise ValueError("ELF 主程式超出大小限制")
        data = binary.read_bytes()
        image = map_image(self.uc, data, 0x10000000, 0x40000000)
        linker = None
        # 只有 glibc 動態程式需要準備隨附的載入器與圖形元件。
        mesa = self.mesa.install(self) if image.interpreter == "/lib/ld-linux-aarch64.so.1" else None
        if image.interpreter:
            linker_path = self.host_path(mesa + "/lib/ld-linux-aarch64.so.1" if mesa else image.interpreter)
            if linker_path.stat().st_size > 128 * 1024 * 1024:
                raise ValueError("ELF 動態連結器超出大小限制")
            linker = map_image(self.uc, linker_path.read_bytes(), 0x100000000, STACK - STACK_SIZE)
            if linker.interpreter:
                raise ValueError("動態連結器不可再指定另一個連結器")
        acceleration = apple_acceleration(data)
        # 已核對的桌面會在翻頁執行緒返回前保留 fbdev 內容。
        self.overlap_frame_snapshot = (self.pid == LEADER_PID and bool(acceleration)
                                       and arguments[0] == "/opt/agenticos/agenticos-desktop")
        if self.native_orb:
            self.native_orb.install(acceleration)
        if "bulkMemory" in acceleration:
            self.native_memory.install(self.uc, acceleration["bulkMemory"])
        if "edgeSlot" in acceleration and os.getenv("AGENTICOS_INTERPRETED_EDGE_SLOT") != "1":
            self.native_memory.install_edge_slot(self.uc, acceleration["edgeSlot"])
        if "edgeClear" in acceleration and os.getenv("AGENTICOS_INTERPRETED_EDGE_CLEAR") != "1":
            self.native_memory.install_edge_clear(self.uc, acceleration["edgeClear"])
        if os.getenv("AGENTICOS_INTERPRETED_GLYPH_ROW") != "1":
            if "glyphSpan" in acceleration:
                self.native_memory.install_glyph_span(self.uc, acceleration["glyphSpan"])
            if "glyphRow" in acceleration:
                self.native_memory.install_glyph_row(self.uc, acceleration["glyphRow"])
            if "boldGlyphRow" in acceleration:
                self.native_memory.install_glyph_row(self.uc, acceleration["boldGlyphRow"], "bold_glyph_row")
        if os.getenv("AGENTICOS_INTERPRETED_FONT_RASTER") != "1":
            if "fontBitmap" in acceleration and os.getenv("AGENTICOS_INTERPRETED_FONT_BITMAP") != "1":
                self.native_memory.install_font_bitmap(self.uc, acceleration["fontBitmap"])
            if "fontRaster" in acceleration:
                self.native_memory.install_native_subroutine(self.uc, acceleration["fontRaster"], "font_raster")
        if "iconStroke" in acceleration and os.getenv("AGENTICOS_INTERPRETED_ICON_STROKE") != "1":
            self.native_memory.install_native_subroutine(self.uc, acceleration["iconStroke"], "icon_stroke")
        if "rectangleFill" in acceleration:
            self.native_memory.install_rectangle(self.uc, acceleration["rectangleFill"])
        if "glowFill" in acceleration and os.getenv("AGENTICOS_INTERPRETED_GLOW_FILL") != "1":
            self.native_memory.install_rectangle(self.uc, acceleration["glowFill"], "glow_fill")
        if os.getenv("AGENTICOS_INTERPRETED_RECTANGLE") != "1":
            for index, loop in enumerate(acceleration.get("vectorRows", ())):
                self.native_memory.install_rectangle(self.uc, loop, f"vector_rows_{index}")
        if os.getenv("AGENTICOS_INTERPRETED_DESKTOP_BLEND") != "1":
            if "statusFill" in acceleration:
                self.native_memory.install_rectangle(self.uc, acceleration["statusFill"], "status_fill")
            if "coverageBlend" in acceleration:
                tail = acceleration.get("coverageTail") if os.getenv("AGENTICOS_INTERPRETED_COVERAGE_TAIL") != "1" else None
                self.native_memory.install_coverage(self.uc, acceleration["coverageBlend"], tail=tail)
                if "coverageEntry" in acceleration and os.getenv("AGENTICOS_INTERPRETED_COVERAGE_ENTRY") != "1":
                    self.native_memory.install_coverage_entry(self.uc, acceleration["coverageEntry"])
        if ("damage" in acceleration and self.native_damage is not None and
                os.getenv("AGENTICOS_INTERPRETED_DAMAGE") != "1"):
            self.native_memory.install_damage(self.uc, acceleration["damage"], self.native_damage)
        if ("orbMask" in acceleration and self.native_orb_mask is not None and
                os.getenv("AGENTICOS_INTERPRETED_ORB_MASK") != "1"):
            self.native_memory.install_orb_mask(self.uc, acceleration["orbMask"], self.native_orb_mask)
        self.break_base = self.break_end = image.end
        self.uc.mem_map(STACK - STACK_SIZE, STACK_SIZE, 3)
        self.uc.mem_map(STACK, PAGE, 5)
        self.put(STACK, "<II", 0xd2801168, 0xd4000001)  # mov x8, #139; svc #0
        pointer = STACK

        def push(data):
            nonlocal pointer
            pointer -= len(data)
            self.uc.mem_write(pointer, data)
            return pointer

        argv = [push(os.fsencode(arg) + b"\0") for arg in arguments]
        # OpenSSL 使用保守能力遮罩，避免在客體 SIGILL 尚未完整支援時探測選配指令。
        variables = list(environment) if environment is not None else [
            "HOME=/root", "PATH=/usr/local/bin:/usr/bin:/bin:/sbin", "LANG=C.UTF-8", "TERM=linux", "OPENSSL_armcap=0"]
        if mesa:
            defaults = {"LD_LIBRARY_PATH": mesa + "/lib", "VK_DRIVER_FILES": mesa + "/virtio_icd.json",
                        "__EGL_VENDOR_LIBRARY_FILENAMES": mesa + "/egl_vendor.json",
                        "LIBGL_DRIVERS_PATH": mesa + "/dri", "MESA_LOADER_DRIVER_OVERRIDE": "zink",
                        "GALLIUM_DRIVER": "zink", "VN_DEBUG": "vtest", "VTEST_SOCKET_NAME": VENUS_SOCKET,
                        "EGL_PLATFORM": "surfaceless"}
            if self.host_path(mesa + "/panel-wsi").is_file():
                defaults["AGENTICOS_PANEL_WSI"] = "1"
            names = {entry.partition("=")[0] for entry in variables}
            variables.extend(f"{key}={value}" for key, value in defaults.items() if key not in names)
        env = [push(os.fsencode(var) + b"\0") for var in variables]
        random = push(os.urandom(16))
        platform = push(b"aarch64\0")
        execfn = push(os.fsencode(executable) + b"\0") if executable else argv[0]
        aux = (3, image.phdr, 4, PROGRAM.size, 5, image.phnum, 6, PAGE, 7, linker.base if linker else 0, 9, image.entry, 11, 1000, 12, 1000, 13, 1000, 14, 1000,
               15, platform, 16, 3, 17, 100, 23, 0, 25, random, 26, 0, 31, execfn, 0, 0)
        words = (len(argv), *argv, 0, *env, 0, *aux)
        pointer = (pointer - len(words) * 8) & -16
        self.put(pointer, f"<{len(words)}Q", *words)
        self.uc.reg_write(UC_ARM64_REG_SP, pointer)
        self.uc.reg_write(UC_ARM64_REG_PC, linker.entry if linker else image.entry)
        self.thread.context = self.uc.context_save()

    def interrupt(self, uc, kind, _data):
        if kind != 2:
            pc = uc.reg_read(UC_ARM64_REG_PC)
            if kind == 1:
                try:
                    if self.signals.deliver(SIGILL, 1, pc):
                        return
                except UcError:
                    self.exit_signal = 11
                else:
                    self.exit_signal = SIGILL
            self.stopped = f"ARM64 exception {kind} at {pc:#x}"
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

    def string(self, address, limit=4096):
        result = bytearray()
        while len(result) < limit:
            count = min(PAGE - (address % PAGE), limit - len(result))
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
        base = self.working_directory if signed(dirfd, 32) == -100 else self.descriptor(dirfd).path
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

    @property
    def working_directory(self):
        return self.thread.cwd if self.thread.cwd is not None else self.cwd

    @property
    def terminal_context(self):
        return self.thread.terminal if self.thread and self.thread.terminal else self.tty_context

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
        path = os.fsencode(self.working_directory) + b"\0"
        if count < len(path):
            return -34
        self.uc.mem_write(output, path)
        return len(path)

    def chdir(self, address, *_):
        path = self.path(-100, address)
        if not stat.S_ISDIR(self.host_path(path).stat().st_mode):
            return -errno.ENOTDIR
        self.change_directory(path)
        return 0

    def fchdir(self, fd, *_):
        file = self.descriptor(fd)
        if not stat.S_ISDIR(self.file_stat(file).st_mode):
            return -errno.ENOTDIR
        self.change_directory(file.path)
        return 0

    def change_directory(self, path):
        if self.thread.vfork_parent:
            self.thread.cwd = path
        else:
            self.cwd = path

    def access(self, fd, address, mode, *_):
        path = self.path(fd, address)
        if path == "/run/agenticos-profile-frames" and os.getenv("AGENTICOS_PROFILE_DESKTOP") == "1":
            return 0
        if self.graphics and path in GRAPHICS_WORKERS:
            return 0
        if self.audio.node(path) is not None or self.audio.stat(path):
            return -30 if mode & 2 and path.startswith("/proc/") else 0
        if path == PTS[:-1] or self.terminals.info(path, self):
            return 0
        if self.network.node(path) is not None:
            return -30 if mode & 2 else 0
        return 0 if path in self.devices or os.access(self.host_path(path), mode) else -2

    def openat(self, fd, address, flags, mode, *_):
        path = self.path(fd, address)
        cloexec = bool(flags & O_CLOEXEC)
        if path == PTS[:-1]:
            if flags & 3:
                return -errno.EISDIR
            return self.new_fd(File(path, -1, entries=self.terminals.entries(), cloexec=cloexec))
        if self.terminals.info(path, self):
            if flags & 0x10000:
                return -errno.ENOTDIR
            return self.terminals.open(self, path, flags)
        if path in self.devices:
            if self.trace:
                print(f"open {path}", file=self.diagnostics)
            return self.new_fd(File(path, -1, device=self.devices[path], cloexec=cloexec))
        if self.audio.stat(path):
            if flags & 0x10000:
                return -errno.ENOTDIR
            device = self.audio.open(path, flags)
            try:
                return self.new_fd(File(path, device.reader, device=device, cloexec=cloexec))
            except OSError:
                device.close()
                os.close(device.reader)
                raise
        node = self.audio.node(path)
        if isinstance(node, SoundControl) and flags & 0x10000:
            return -errno.ENOTDIR
        if isinstance(node, SoundControl):
            return self.new_fd(File(path, -1, device=node, cloexec=cloexec))
        if node is None:
            node = self.network.node(path)
        if node is not None:
            if flags & (3 | 0x40 | 0x200):
                return -30
            if isinstance(node, tuple):
                return self.new_fd(File(path, -1, entries=node, cloexec=cloexec))
            if flags & 0x10000:
                return -20
            return self.new_fd(File(path, -1, device=node, cloexec=cloexec))
        host = "/dev/null" if path == "/dev/null" else self.host_path(path)
        mapped = (flags & 3) | os.O_CLOEXEC
        for abi, local in ((0x40, os.O_CREAT), (0x80, os.O_EXCL), (0x200, os.O_TRUNC), (0x400, os.O_APPEND),
                           (0x800, os.O_NONBLOCK), (0x10000, os.O_DIRECTORY), (0x20000, os.O_NOFOLLOW)):
            if flags & abi:
                mapped |= local
        opened = os.open(host, mapped, mode & 0o777)
        try:
            return self.new_fd(File(path, opened, cloexec=cloexec))
        except OSError:
            os.close(opened)
            raise

    def close(self, fd, *_):
        self.descriptor(fd)
        self.close_file(self.files.pop(fd))
        return 0

    def close_file(self, file):
        if isinstance(file.device, PtyEnd):
            file.device.release(self)
        if isinstance(file.device, (VenusSocket, PcmStream)) or file.path == "graphics-client":
            if not any(other.device is file.device and other.path == file.path
                       for process in self.processes.values() for table in process.descriptor_tables()
                       for other in table.values()):
                if file.path == "graphics-client":
                    file.device.closed = True
                else:
                    file.device.close()
        if file.host >= 0:
            os.close(file.host)

    def descriptor_tables(self):
        tables = {id(self.descriptors): self.descriptors}
        for thread in self.threads:
            if thread.descriptors is not None:
                tables[id(thread.descriptors)] = thread.descriptors
        return tables.values()

    def dup(self, fd, *_):
        return self.duplicate(fd, 0, False)

    def duplicate(self, fd, minimum, cloexec):
        file = self.descriptor(fd).copy(cloexec=cloexec)
        try:
            return self.new_fd(file, minimum)
        except OSError:
            self.close_file(file)
            raise

    def dup3(self, fd, target, flags, *_):
        file = self.descriptor(fd)
        if target >= 1024:
            return -9
        if fd == target or flags & ~O_CLOEXEC:
            return -22
        previous = self.files.get(target)
        self.files[target] = file.copy(cloexec=bool(flags & O_CLOEXEC))
        if previous is not None:
            self.close_file(previous)
        return target

    def pipe2(self, output, flags, *_):
        if flags & ~(O_CLOEXEC | O_NONBLOCK):
            return -22
        if len(self.files) > 1022:
            return -24
        read_end, write_end = os.pipe()
        try:
            os.set_blocking(read_end, False)
            os.set_blocking(write_end, False)
            fcntl.fcntl(write_end, F_SETNOSIGPIPE, 1)
        except OSError:
            os.close(read_end)
            os.close(write_end)
            raise
        cloexec = bool(flags & O_CLOEXEC)
        nonblocking = bool(flags & O_NONBLOCK)
        reader = self.new_fd(File("pipe", read_end, device=PipeEnd(0, nonblocking), cloexec=cloexec))
        writer = self.new_fd(File("pipe", write_end, device=PipeEnd(1, nonblocking), cloexec=cloexec))
        try:
            self.put(output, "<ii", reader, writer)
        except (UcError, OSError):
            self.close(reader)
            self.close(writer)
            raise
        return 0

    def fcntl(self, fd, operation, value, *_):
        file = self.descriptor(fd)
        if operation in (0, 1030):
            if value >= 1024:
                return -errno.EINVAL
            return self.duplicate(fd, value, operation == 1030)
        if operation == 1:
            return int(file.cloexec)
        if operation == 2:
            file.cloexec = bool(value & 1)
            return 0
        if isinstance(file.device, (SocketState, PipeEnd, PtyEnd)):
            if operation == 3:
                access = file.device.access if isinstance(file.device, (PipeEnd, PtyEnd)) else 2
                return access | (O_NONBLOCK if file.device.nonblocking else 0)
            if operation == 4:
                file.device.nonblocking = bool(value & O_NONBLOCK)
                return 0
        if isinstance(file.device, PcmStream):
            if operation == 3:
                return file.device.flags
            if operation == 4:
                file.device.flags = (file.device.flags & 3) | (value & 0x800)
                return 0
        if operation in (3, 4):
            return 0
        return -22

    def ioctl(self, fd, operation, argument, *_):
        file = self.descriptor(fd)
        operation &= 0xffffffff
        if file.device is self.framebuffer and operation in (self.framebuffer.shared_present, self.framebuffer.fifo_present):
            return self.present_shared_frame(fd, file, argument, operation == self.framebuffer.fifo_present)
        if file.device is self.framebuffer and operation == self.framebuffer.pan_display:
            overlap = (self.overlap_frame_snapshot and not self.frame_snapshot_pending
                       and self.thread.tid != self.pid)
            completion = self.framebuffer.flip(overlap)
            if completion is not None:
                self.thread.frame_completion = completion
                self.frame_snapshot_pending = True
                self.uc.emu_stop()
            return 0
        if isinstance(file.device, PtyEnd):
            return file.device.ioctl(self, operation, argument)
        if isinstance(file.device, (SoundControl, PcmStream)):
            return file.device.ioctl(self, fd, file, operation, argument)
        if isinstance(file.device, (SocketState, InterfaceSocket)):
            return self.network.ioctl(operation, argument)
        if file.device is None or isinstance(file.device, (bytes, RouteSocket, PipeEnd)):
            return -25
        value = file.device.ioctl(operation, argument)
        if value:
            self.uc.mem_write(argument, bytes(value))
        request = operation & 0xff
        return len(value) if file.device is self.events and (request == 6 or 0x20 <= request < 0x40) else 0

    def present_shared_frame(self, fd, file, argument, fifo, deadline=None):
        address, width, height, stride, reserved = self.get(argument, "<QIIII")
        if (width, height) != (self.framebuffer.width, self.framebuffer.height) or reserved:
            return -errno.EINVAL
        row_bytes = self.framebuffer.stride
        if address & 3 or stride & 3 or not row_bytes <= stride <= 65536:
            return -errno.EINVAL
        size = (height - 1) * stride + row_bytes
        stop = address + size
        for backing, spans in self.host_mappings:
            if not backing.venus_memory or not any(start <= address and stop <= end for start, end in spans):
                continue
            offset = address - backing.base
            if offset + size > len(backing.mapping):
                return -errno.EFAULT
            readable = any(start <= address and stop <= last + 1 and protection & UC_PROT_READ
                           for start, last, protection in self.uc.mem_regions())
            if not readable:
                return -errno.EFAULT
            page = offset & -HOST_PAGE_SIZE
            length = (offset - page + size + HOST_PAGE_SIZE - 1) & -HOST_PAGE_SIZE
            result = self.framebuffer.flip_shared(backing.address + page, length, offset - page, stride, fifo)
            if result < 0:
                raise OSError(-result, "Venus fbdev")
            if fifo and result > 0:
                now = time.monotonic()
                if deadline is None:
                    deadline = now + 1
                if now >= deadline:
                    raise OSError(errno.ETIMEDOUT, "Venus fbdev")
                raise SocketWait(fd, file, select.POLLIN,
                                 lambda: self.present_shared_frame(fd, file, argument, fifo, deadline),
                                 host=result, deadline=deadline)
            return 0
        return -errno.EFAULT

    def flock(self, fd, operation, *_):
        file = self.descriptor(fd)
        if operation not in (1, 2, 4, 5, 6, 8):
            return -22
        fcntl.flock(file.host, operation | fcntl.LOCK_NB)
        return 0

    def fchown(self, fd, uid, gid, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, PtyEnd) and uid in (1000, 0xffffffff) and gid in (5, 1000, 0xffffffff):
            return 0
        return -errno.EPERM

    def seek(self, fd, offset, whence, *_):
        return os.lseek(self.descriptor(fd).host, signed(offset), whence)

    def read_data(self, file, count):
        if isinstance(file.device, PtyEnd):
            return file.device.read(count)
        if isinstance(file.device, VenusSocket):
            return file.device.read(count)
        if file.device is self.events:
            return self.events.read(count)
        if isinstance(file.device, (SoundControl, PcmStream)):
            raise OSError(errno.EBADF, "ALSA PCM")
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

    def direct_file_io(self, host, vectors, length, *, write=False, offset=None):
        if ram_view is None or length < DIRECT_IO_MIN:
            return None
        command = "writev" if write else "readv"
        transfer = getattr(os, command if offset is None else "p" + command, None)
        if transfer is None:
            return None
        permission = UC_PROT_READ if write else UC_PROT_WRITE
        with borrow_guest_buffers(self.uc, vectors, length, permission) as buffers:
            if buffers:
                return transfer(host, buffers) if offset is None else transfer(host, buffers, offset)
        return None

    def read(self, fd, pointer, count, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, RouteSocket)):
            return self.network.receive(fd, pointer, count)
        count = min(count, MAX_FILE_IO)
        if file.host >= 0 and file.device is None and count >= DIRECT_IO_MIN:
            transferred = self.direct_file_io(file.host, ((pointer, count),), count)
            if transferred is not None:
                return transferred
        try:
            data = self.read_data(file, count)
        except BlockingIOError:
            if not isinstance(file.device, (PipeEnd, PtyEnd)) or file.device.nonblocking:
                raise
            raise SocketWait(fd, file, select.POLLIN, lambda: self.read(fd, pointer, count))
        if data:
            self.uc.mem_write(pointer, bytes(data))
        return len(data)

    def write(self, fd, pointer, count, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, RouteSocket)):
            return self.network.send(fd, pointer, count)
        count = min(count, MAX_FILE_IO)
        if file.host >= 0 and file.device is None and count >= DIRECT_IO_MIN:
            transferred = self.direct_file_io(file.host, ((pointer, count),), count, write=True)
            if transferred is not None:
                return transferred
        data = self.uc.mem_read(pointer, count)
        if isinstance(file.device, VenusSocket):
            return file.device.write(data)
        if file.host < 0 and file.path == "/dev/stdout":
            return os.write(self.wire, data)
        if file.host < 0 and file.path == "/dev/stderr":
            return os.write(self.diagnostics.fileno(), data)
        try:
            if isinstance(file.device, PtyEnd):
                return file.device.write(self, bytes(data))
            return os.write(file.host, data)
        except BlockingIOError:
            if not isinstance(file.device, (PipeEnd, PtyEnd)) or file.device.nonblocking:
                raise
            events = select.POLLIN if isinstance(file.device, PtyEnd) else select.POLLOUT
            raise SocketWait(fd, file, events, lambda: self.write(fd, pointer, count))

    def readv(self, fd, vector, count, *_):
        return self.vector_io(self.read, fd, vector, count)

    def writev(self, fd, vector, count, *_):
        return self.vector_io(self.write, fd, vector, count, write=True)

    def vector_io(self, fn, fd, vector, count, *, write=False):
        if count > 1024:
            return -22
        if ram_view is not None and count > 1:
            file = self.files.get(fd)
            if file and file.host >= 0 and file.device is None:
                transferred = self.direct_file_vectors(file.host, vector, count, write)
                if transferred is not None:
                    return transferred
        total = 0
        for n in range(count):
            pointer, size = self.get(vector + n * 16, "<QQ")
            if not size:
                continue
            try:
                actual = fn(fd, pointer, size)
            except SocketWait as wait:
                if total:
                    break
                raise SocketWait(fd, wait.file, wait.events,
                                 lambda: self.vector_io(fn, fd, vector, count, write=write))
            except OSError:
                if total:
                    break
                raise
            total += actual
            if actual < size:
                break
        return total

    def direct_file_vectors(self, host, vector, count, write):
        try:
            layout = self.uc.mem_read(vector, count * 16)
        except UcError:
            return None
        vectors = [(address, length) for address, length in struct.iter_unpack("<QQ", layout) if length]
        size = sum(length for _, length in vectors)
        if not DIRECT_IO_MIN <= size <= MAX_FILE_IO:
            return None
        if not write and any(address < vector + count * 16 and address + length > vector
                             for address, length in vectors):
            return None
        # 只合併一般檔案的 I/O。管線與裝置沿用既有的分段處理。
        if not stat.S_ISREG(os.fstat(host).st_mode):
            return None
        return self.direct_file_io(host, vectors, size, write=write)

    def pread(self, fd, pointer, count, offset, *_):
        file = self.descriptor(fd)
        count, offset = min(count, MAX_FILE_IO), signed(offset)
        if file.host >= 0 and file.device is None and count >= DIRECT_IO_MIN:
            transferred = self.direct_file_io(file.host, ((pointer, count),), count, offset=offset)
            if transferred is not None:
                return transferred
        data = os.pread(file.host, count, offset)
        if data:
            self.uc.mem_write(pointer, data)
        return len(data)

    def pwrite(self, fd, pointer, count, offset, *_):
        file = self.descriptor(fd)
        count, offset = min(count, MAX_FILE_IO), signed(offset)
        if file.host >= 0 and file.device is None and count >= DIRECT_IO_MIN:
            transferred = self.direct_file_io(file.host, ((pointer, count),), count, write=True, offset=offset)
            if transferred is not None:
                return transferred
        data = self.uc.mem_read(pointer, count)
        return os.pwrite(file.host, data, offset)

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
        terminal = self.terminals.info(path, self)
        if terminal is not None:
            return terminal
        if path == PTS[:-1]:
            return self.file_stat(File(path, -1, entries=self.terminals.entries()))
        node = self.audio.node(path)
        sound_info = self.audio.stat(path)
        if sound_info is not None:
            return sound_info
        if isinstance(node, SoundControl):
            return node.info
        if node is None:
            node = self.network.node(path)
        if isinstance(node, bytes):
            return self.file_stat(File(path, -1, device=node))
        if isinstance(node, tuple):
            return self.file_stat(File(path, -1, entries=node))
        if path in self.devices:
            return self.file_stat(File(path, -1, device=self.devices[path]))
        return os.stat(self.host_path(path), follow_symlinks=not flags & 0x100)

    def file_stat(self, file):
        if isinstance(file.device, (SoundControl, PcmStream, PtyEnd)):
            return file.device.info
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

    def readlinkat(self, fd, name, destination, count, *_):
        if count == 0:
            return -errno.EINVAL
        path = self.path(fd, name)
        if path in ("/proc/self/exe", f"/proc/{self.pid}/exe") and self.executable_path:
            target = os.fsencode(self.executable_path)
        elif path == "/proc/asound/AgenticOS" and self.audio.node(CONTROL) is not None:
            target = b"card0"
        else:
            parent, leaf = posixpath.split(path)
            target = os.fsencode(os.readlink(self.host_path(parent) / leaf))
        target = target[:count]
        if target:
            self.uc.mem_write(destination, target)
        return len(target)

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

    def map_private_file(self, host, length, offset):
        # 使用匿名記憶體保留客體的私有副本。宿主檔案截短時不會讓 App 收到 SIGBUS。
        memory = host_mmap.mmap(-1, length, flags=host_mmap.MAP_PRIVATE,
                                prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
        try:
            with memoryview(memory) as output:
                size = os.preadv(host, (output,), offset)
        except BaseException:
            memory.close()
            raise
        return memory, size

    def mmap(self, address, length, protection, flags, fd, offset):
        if not 0 < length <= 256 * 1024 * 1024:
            return -22
        requested = length
        length = page_up(length)
        fixed = flags & (0x10 | 0x100000)
        if fixed and (address % PAGE or address < PAGE or address + length > 1 << 48):
            return -22
        if not flags & 0x20 and (offset % PAGE or offset >= 1 << 63):
            return -22
        file = None if flags & 0x20 else self.descriptor(fd)
        if file and isinstance(file.device, PtyEnd):
            return -errno.ENODEV
        pcm = file.device.map_buffer(offset, length, flags, protection) if file and isinstance(file.device, PcmStream) else None
        shared = file is not None and file.path == "venus-memory" and flags & 1
        if shared and (offset or requested > os.fstat(file.host).st_size):
            return -22
        overlaps = []
        if fixed:
            overlaps = [(lo, hi) for lo, hi, _ in self.uc.mem_regions() if lo < address + length and hi >= address]
            if overlaps and flags & 0x100000:
                return -errno.EEXIST
        else:
            address = self.next_address
            for lo, hi, _ in sorted(self.uc.mem_regions()):
                if address + length <= lo:
                    break
                if address <= hi:
                    address = page_up(hi + 1)
        data = memory = None
        if file and file.host >= 0 and not shared and pcm is None:
            font = offset == 0 and protection == UC_PROT_READ and file.path in self.native_memory.approved_fonts
            if ((flags & 3) == 2 and length >= DIRECT_IO_MIN and not font and file.device is None
                    and hasattr(os, "preadv") and os.getenv("AGENTICOS_COPIED_FILE_MAPPING") != "1"
                    and stat.S_ISREG(os.fstat(file.host).st_mode)):
                memory, size = self.map_private_file(file.host, length, offset)
            else:
                data = os.pread(file.host, length, offset)
        if overlaps:
            if file and data is None and memory is None and not shared and pcm is None:
                return -errno.EINVAL
            try:
                self.munmap(address, length)
            except BaseException:
                if memory is not None:
                    memory.close()
                raise
        if flags & 0x20:
            if flags & 1:
                mapping = host_mmap.mmap(-1, length, flags=host_mmap.MAP_SHARED,
                                         prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
                self.map_backing(address, length, protection, mapping)
            else:
                self.uc.mem_map(address, length, protection & 7)
        else:
            if pcm is not None:
                self.map_backing(address, length, protection, pcm, owns_mapping=False)
            elif file.device is self.framebuffer and offset == 0 and length <= self.framebuffer.mapping_size:
                self.map_backing(address, length, protection, None, self.framebuffer.address)
                if self.native_orb:
                    self.native_orb.map(address, length, self.framebuffer.address, True)
                print(f"fbdev mmap {self.framebuffer.width}x{self.framebuffer.height}", file=self.diagnostics, flush=True)
            elif isinstance(file.device, GraphicsTransfer) and offset == 0 and flags & 1:
                transfer = file.device
                location = transfer.map(length)
                if not location:
                    return -22
                self.map_backing(address, length, protection, transfer, location)
                if self.native_orb:
                    self.native_orb.map(address, length, location, False)
            elif shared:
                mapping = host_mmap.mmap(file.host, requested, flags=host_mmap.MAP_SHARED,
                                         prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
                self.map_backing(address, length, protection, mapping, venus_memory=True)
            elif memory is not None:
                self.map_backing(address, length, protection, memory, shared_on_fork=False)
                self.direct_file_maps += 1
                self.direct_file_map_bytes += size
            elif file.host >= 0:
                self.uc.mem_map(address, length, protection & 7)
                if data:
                    self.uc.mem_write(address, data)
                    if offset == 0 and protection == 1 and flags & 2:
                        self.native_memory.register_font(file.path, address, data)
            else:
                return -19
        if not fixed:
            self.next_address = address + length + PAGE
        return address

    def map_backing(self, address, length, protection, mapping, location=None, *,
                    owns_mapping=True, shared_on_fork=True, venus_memory=False):
        try:
            if location is None:
                location = ctypes.addressof(ctypes.c_ubyte.from_buffer(mapping))
            self.uc.mem_map_ptr(address, length, protection & 7, location)
        except Exception:
            if mapping is not None and owns_mapping:
                mapping.close()
            raise
        self.host_mappings.append((Backing(mapping, location, address, owns_mapping=owns_mapping,
                                          shared_on_fork=shared_on_fork, venus_memory=venus_memory),
                                   [(address, address + length)]))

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
        for mapping, spans in self.host_mappings:
            spans = [(a, b) for lo, hi in spans for a, b in ((lo, min(hi, address)), (max(lo, stop), hi)) if a < b]
            if spans:
                remaining.append((mapping, spans))
            else:
                mapping.release()
        self.host_mappings = remaining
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
        transfer = GraphicsTransfer(self.allocate_graphics)
        fd = self.new_fd(File("graphics-transfer", -1, device=transfer, cloexec=True))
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
        socket_type = kind & ~(O_CLOEXEC | O_NONBLOCK)
        cloexec = bool(kind & O_CLOEXEC)
        nonblocking = bool(kind & O_NONBLOCK)
        if (family, socket_type, protocol) == (1, 1, 0):
            first, second = socket.socketpair()
            opened = []
            with first, second:
                try:
                    for endpoint in (first, second):
                        opened.append(self.network.register(endpoint, SocketState(family, 1, 0, nonblocking), cloexec))
                    self.put(output, "<ii", *opened)
                except BaseException:
                    for descriptor in opened:
                        self.close(descriptor)
                    raise
            return 0
        transfer = self.graphics_transfer
        if not transfer or not transfer.address or (family, socket_type, protocol) != (1, 5, 0):
            return -97
        if len(self.files) > 1022:
            return -24
        connection = GraphicsSocket(transfer, self.graphics)
        client = self.new_fd(File("graphics-client", -1, device=connection, cloexec=cloexec))
        worker = self.new_fd(File("graphics-worker", -1, device=connection, cloexec=cloexec))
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
        pid = signed(pid, 32)
        connection = self.graphics_children.get(pid)
        if connection:
            if signal == 9:
                connection.closed = True
            return 0 if signal in (0, 9) else -22
        if signal > 64:
            return -errno.EINVAL
        if pid > 0:
            process = self.processes.get(pid)
            targets = [process] if process and process.status is None else []
        elif pid == -1:
            targets = [process for process in self.processes.values()
                       if process is not self and process.status is None]
        else:
            group = -pid if pid else self.terminal_context.group
            targets = self.process_group(group)
        if not targets:
            return -errno.ESRCH
        if signal:
            for process in targets:
                process.queue_signal(signal)
            if self.status is not None:
                self.uc.emu_stop()
        return 0

    def process_group(self, group):
        return [process for process in self.processes.values()
                if process.status is None and process.terminal_context.group == group]

    def group_exists(self, group, sid):
        return (any(process.terminal_context.sid == sid for process in self.process_group(group)) or
                any(record.sid == sid and record.group == group for record in self.exited_children.values()))

    def terminal_signal(self, group, signal):
        if group:
            for process in self.process_group(group):
                process.queue_signal(signal)

    def queue_signal(self, number):
        if self.status is not None:
            return
        action = self.signals.actions.get(number)
        handler = action[0] if action else 0
        if handler == 1 or (not handler and number in (17, 18, 23, 28)):
            return
        if number == 9:
            self.exit_signal, self.status = number, 128 + number
        else:
            self.pending_signals.add(number)

    def setsid(self, *_):
        pid = self.getpid()
        context = self.terminal_context
        if context.group == pid:
            return -errno.EPERM
        context.sid = context.group = pid
        context.terminal = None
        return pid

    def getpgid(self, pid, *_):
        process = self.processes.get(signed(pid, 32)) if pid else self
        return process.terminal_context.group if process else -errno.ESRCH

    def getsid(self, pid, *_):
        process = self.processes.get(signed(pid, 32)) if pid else self
        return process.terminal_context.sid if process else -errno.ESRCH

    def setpgid(self, pid, group, *_):
        pid = signed(pid, 32) or self.getpid()
        group = signed(group, 32) or pid
        if group < 0:
            return -errno.EINVAL
        process = self if pid == self.getpid() else self.processes.get(pid)
        if not process or (process is not self and process.ppid != self.pid):
            return -errno.ESRCH
        context = process.terminal_context
        if context.sid != self.terminal_context.sid or context.sid == pid:
            return -errno.EPERM
        if group != pid and not self.group_exists(group, context.sid):
            return -errno.EPERM
        context.group = group
        return 0

    def prctl(self, command, value, *_):
        if command == 1 and value <= 64:  # PR_SET_PDEATHSIG
            self.terminal_context.parent_signal = value
            return 0
        if command == 2:  # PR_GET_PDEATHSIG
            self.put(value, "<i", self.terminal_context.parent_signal)
            return 0
        return -errno.EINVAL

    def put_clock(self, address, fmt, *values):
        payload = struct.pack(fmt, *values)
        end = address + len(payload)
        if ram_view is None or not ram_view(self.uc._uch, address, len(payload), UC_PROT_WRITE):
            cursor = address
            for start, last, permissions in sorted(self.uc.mem_regions()):
                if last < cursor:
                    continue
                if start > cursor or not permissions & UC_PROT_WRITE:
                    break
                cursor = last + 1
                if cursor >= end:
                    break
            if cursor < end:
                raise OSError(errno.EFAULT, "Linux clock")
        self.uc.mem_write(address, payload)

    @staticmethod
    def clock_stamp(clock):
        if clock in (0, 5, 8):
            return time.time_ns()
        if clock in (7, 9):
            return time.clock_gettime_ns(BOOT_CLOCK)
        return time.monotonic_ns()

    def clock_gettime(self, clock, output, *_):
        clock = signed(clock, 32)
        if not 0 <= clock <= 9:
            return -errno.EINVAL
        self.put_clock(output, "<qq", *divmod(self.clock_stamp(clock), 1_000_000_000))
        return 0

    def clock_getres(self, clock, output, *_):
        if not 0 <= signed(clock, 32) <= 9:
            return -errno.EINVAL
        if output:
            self.put_clock(output, "<qq", 0, 1)
        return 0

    def gettimeofday(self, output, zone, *_):
        if output:
            self.put_clock(output, "<qq", *divmod(time.time_ns() // 1000, 1_000_000))
        if zone:
            self.put_clock(zone, "<ii", 0, 0)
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

    def set_robust_list(self, *_):
        return 0

    def getpid(self, *_):
        return self.thread.tid if self.thread.vfork_parent else self.pid

    def getppid(self, *_):
        return self.pid if self.thread.vfork_parent else self.ppid

    def getuid(self, *_):
        return 1000

    def setuid(self, uid, *_):
        return 0 if uid == 1000 else -errno.EPERM

    def gettid(self, *_):
        return self.thread.tid

    def set_tid_address(self, address, *_):
        self.thread.clear_tid = address
        return self.thread.tid

    def clone(self, flags, stack, parent_tid, tls, child_tid, *_):
        if not stack and flags & ~(0x1000000 | 0x200000) == 17:
            # 現有圖形工作程序仍沿用 Apple GPU 服務。
            for file in self.files.values():
                if file.path == "graphics-worker" and not file.device.pid and file.device.transfer.address:
                    pid = next(self.identifiers)
                    file.device.start(pid)
                    self.graphics_children[pid] = file.device
                    self.poll_generation += 1
                    return pid
            return self.fork(flags, child_tid)
        vfork = flags == 0x4111  # CLONE_VM | CLONE_VFORK | SIGCHLD
        if not (flags & 0x10000 or vfork) or (not stack and not vfork) or len(self.threads) >= 32:
            return -38
        if self.thread.vfork_parent:
            return -38
        if vfork and len(self.processes) >= 32:
            return -errno.EAGAIN
        tid = next(self.identifiers)
        parent = self.uc.context_save()
        self.uc.reg_write(UC_ARM64_REG_X0, 0)
        if stack:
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
        thread.signal_mask = self.thread.signal_mask
        if vfork:
            thread.descriptors = self.copy_descriptors()
            thread.vfork_parent = self.thread
            thread.cwd = self.working_directory
            thread.signal_stack = self.thread.signal_stack
            thread.signal_actions = self.signals.dispositions().copy()
            thread.terminal = replace(self.terminal_context, parent_signal=0)
            self.thread.vfork_child = tid
            self.uc.emu_stop()
        self.threads.append(thread)
        return tid

    def copy_descriptors(self):
        copied = {}
        try:
            for number, file in self.files.items():
                copied[number] = file.copy()
        except OSError:
            for file in copied.values():
                self.close_file(file)
            raise
        return copied

    def new_process(self, pid, ppid, *, graphics=None):
        child = LinuxProcess(self.root, self.profile, self.trace, control=self.control, wire=self.wire,
                             diagnostics=self.diagnostics, graphics=graphics, parent=self, pid=pid, ppid=ppid)
        child.cwd = self.working_directory
        return child

    def fork(self, flags, child_tid):
        if self.thread.vfork_parent:
            return -errno.ENOSYS
        if len(self.processes) >= 32:
            return -errno.EAGAIN
        pid = next(self.identifiers)
        child = self.new_process(pid, self.pid)
        child.tty_context.parent_signal = 0
        snapshot = os.getenv("AGENTICOS_COPIED_FORK") != "1"
        snapshot_bytes = 0
        try:
            # fork 保留私有記憶體當下的內容，共用映射維持同一份 Apple 記憶體。
            shared = []
            for backing, spans in self.host_mappings:
                if not backing.shared_on_fork:
                    continue
                backing.references += 1
                child.host_mappings.append((backing, spans.copy()))
                shared.extend((lo, hi, backing) for lo, hi in spans)
            shared.sort()
            for start, last, protection in self.uc.mem_regions():
                cursor = start
                for lo, hi, backing in shared:
                    first, stop = max(start, lo), min(last + 1, hi)
                    if first >= stop:
                        continue
                    snapshot_bytes += child.copy_memory(self.uc, cursor, first, protection, snapshot)
                    child.uc.mem_map_ptr(first, stop - first, protection, backing.address + first - backing.base)
                    cursor = stop
                snapshot_bytes += child.copy_memory(self.uc, cursor, last + 1, protection, snapshot)
            child.uc.context_restore(self.uc.context_save())
            child.uc.reg_write(UC_ARM64_REG_X0, 0)
            if flags & 0x1000000:
                child.put(child_tid, "<I", pid)
            if flags & 0x200000:
                child.thread.clear_tid = child_tid
            child.thread.context = child.uc.context_save()
            child.next_address, child.break_base, child.break_end = self.next_address, self.break_base, self.break_end
            child.signals.actions = self.signals.actions.copy()
            child.thread.signal_mask = self.thread.signal_mask
            child.thread.signal_stack = self.thread.signal_stack
            child.descriptors = self.copy_descriptors()
        except (UcError, OSError):
            child.close_process()
            raise
        self.processes[pid] = child
        if self.trace or os.getenv("AGENTICOS_PROFILE_FORK") == "1":
            print(f"linux_fork_memory snapshot_bytes={snapshot_bytes}", file=self.diagnostics, flush=True)
        self.uc.emu_stop()
        return pid

    def copy_memory(self, source, start, stop, protection, snapshot):
        if start >= stop:
            return 0
        length = stop - start
        # 新映射尚未執行。暫時允許寫入，再套回父程序原有的客體權限。
        initial = protection
        if snapshot and protection & UC_PROT_READ and length >= 4 * HOST_PAGE_SIZE:
            initial = (protection | UC_PROT_WRITE) & ~UC_PROT_EXEC
        self.uc.mem_map(start, length, initial)
        copied = 0
        for address in range(start, stop, 128 * 1024 * 1024):
            end = min(address + 128 * 1024 * 1024, stop)
            amount = (end - address) // HOST_PAGE_SIZE * HOST_PAGE_SIZE
            if snapshot and initial & UC_PROT_WRITE and snapshot_private_pages(source, self.uc, address, amount):
                copied += amount
                address += amount
            for offset in range(address, end, 1024 * 1024):
                self.uc.mem_write(offset, bytes(source.mem_read(offset, min(1024 * 1024, end - offset))))
        if initial != protection:
            self.uc.mem_protect(start, length, protection)
        return copied

    def exec_strings(self, address, budget):
        strings = []
        while address and budget >= 8:
            pointer, = self.get(address, "<Q")
            budget -= 8
            if not pointer:
                break
            try:
                value = self.string(pointer, min(32 * PAGE, budget))
            except OSError as error:
                if error.errno == errno.ENAMETOOLONG:
                    raise OSError(errno.E2BIG, "execve") from error
                raise
            strings.append(value)
            budget -= len(os.fsencode(value)) + 1
            address += 8
        else:
            if address:
                raise OSError(errno.E2BIG, "execve")
        return strings, budget

    def executable(self, path, arguments):
        for _ in range(5):
            binary = self.host_path(path)
            mode = binary.stat().st_mode
            if not stat.S_ISREG(mode) or not mode & 0o111:
                raise OSError(errno.EACCES, "execve")
            with binary.open("rb") as source:
                header = source.read(256)
            if not header.startswith(b"#!"):
                return binary, arguments
            line, separator, _ = header[2:].partition(b"\n")
            interpreter = line.strip(b" \t")
            fields = interpreter.split(None, 1)
            if not fields or not fields[0].startswith(b"/") or b"\0" in interpreter:
                raise OSError(errno.ENOEXEC, "execve shebang")
            if not separator and len(header) == 256 and line.endswith(fields[0]):
                raise OSError(errno.ENOEXEC, "execve shebang")
            interpreter = [os.fsdecode(field) for field in fields]
            arguments = interpreter + [path] + arguments[1:]
            path = interpreter[0]
        raise OSError(errno.ELOOP, "execve shebang")

    def execve(self, address, argv, env, *_):
        path = self.path(-100, address)
        # 這個環境沒有 Linux init。電源命令只關閉此相容層工作階段。
        if self.thread.vfork_parent and path == "/sbin/poweroff":
            return self.poweroff()
        arguments, bytes_left = self.exec_strings(argv, STACK_SIZE - 64 * 1024)
        environment, _ = self.exec_strings(env, bytes_left)
        binary, arguments = self.executable(path, arguments or [""])
        is_child = self.thread.vfork_parent is not None
        pid, ppid = (self.thread.tid, self.pid) if is_child else (self.pid, self.ppid)
        graphics = self.graphics_callbacks if not is_child else None
        process = self.new_process(pid, ppid, graphics=graphics)
        try:
            process.load(binary, arguments, environment, path)
        except (ValueError, OSError, UcError) as error:
            process.close_process()
            if isinstance(error, OSError):
                raise
            return -errno.ENOEXEC
        self.pending_exec = process
        self.uc.emu_stop()
        return 0

    def commit_exec(self):
        process = self.pending_exec
        self.pending_exec = None
        inherited = self.files
        for fd in [number for number, file in inherited.items() if file.cloexec]:
            self.close(fd)
        process.descriptors = inherited.copy()
        inherited.clear()
        caller = self.thread
        process.signals.actions = {sig: action for sig, action in self.signals.dispositions().items()
                                   if action[0] == 1}
        process.thread.signal_mask = caller.signal_mask
        if caller.vfork_parent:
            self.threads.remove(caller)
            caller.vfork_parent.vfork_child = 0
            self.processes[process.pid] = process
        else:
            process.message_input, process.control_input = self.message_input, self.control_input
            process.enter_after, process.serial_consumed = self.enter_after, self.serial_consumed
            self.processes[process.pid] = process
            self.close_process()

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
        self.processes[LEADER_PID].status = 0
        self.uc.emu_stop()
        return 0

    def wait4(self, pid, status, options, usage, *_):
        pid = signed(pid, 32)
        if options & ~(1 | 2 | 8) or pid < -1:
            return -errno.EINVAL
        child, code, pending = self.child_status(pid)
        if child is None:
            if not pending:
                return -errno.ECHILD
            if not options & 1:
                self.thread.child_wait = (pid, status, options, usage)
                self.uc.emu_stop()
            return 0
        if status:
            self.put(status, "<i", code)
        if usage:
            self.uc.mem_write(usage, bytes(144))
        if child in self.graphics_children:
            del self.graphics_children[child]
        else:
            del self.exited_children[self.pid, child]
        return child

    def child_status(self, pid):
        for (parent, child), record in self.exited_children.items():
            if parent == self.pid and (pid <= 0 or child == pid):
                return child, record.status, False
        pending = False
        for child, connection in self.graphics_children.items():
            if pid <= 0 or child == pid:
                if connection.closed:
                    return child, 0, False
                pending = True
        pending |= any(process.ppid == self.pid and (pid <= 0 or process.pid == pid)
                       for process in self.processes.values())
        pending |= any(thread.vfork_parent and (pid <= 0 or thread.tid == pid) for thread in self.threads)
        return None, 0, pending

    def exit(self, code, *_):
        if self.thread.vfork_parent:
            parent = self.thread.vfork_parent
            for fd in list(self.files):
                self.close(fd)
            parent.vfork_child = 0
            tty = self.terminal_context
            self.exited_children[self.pid, self.thread.tid] = ChildExit((code & 255) << 8, tty.sid, tty.group)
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
            delay -= self.clock_stamp(clock)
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
            elif isinstance(file.device, PcmStream):
                returned = file.device.poll(file, events)
            elif isinstance(file.device, PtyEnd):
                returned = file.device.poll(events)
            elif isinstance(file.device, (SocketState, PipeEnd)) or file.path == "venus-fence":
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
            if file is not None and isinstance(file.device, (PcmStream, PtyEnd)):
                descriptors[file.host] = select.POLLIN
            elif file is not None and (isinstance(file.device, (SocketState, PipeEnd)) or file.path == "venus-fence"):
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

    def display_message(self, kind, text):
        payload = text.encode()
        os.write(self.wire, struct.pack("<2sBH", b"\xa5\x5a", kind, len(payload)) + payload)

    def start_app_library(self):
        if len(self.processes) >= 32:
            raise OSError("Linux process limit reached")
        entry = "/opt/agenticos/agenticos"
        pid = next(self.identifiers)
        worker = self.new_process(pid, 1)
        host, endpoint = socket.socketpair()
        try:
            with endpoint:
                fd = worker.network.register(endpoint, SocketState(1, 1, 0, False), False)
            worker.descriptors[0] = worker.descriptors.pop(fd)
            worker.load(worker.host_path(entry), [entry, "--apple-app-library"])
            host.setblocking(False)
        except (OSError, UcError, ValueError):
            host.close()
            worker.close_process()
            raise
        self.processes[pid] = worker
        self.app_library = host
        self.app_library_language = None

    def post_app_library(self, kind, text, language):
        payload = text.encode()
        if len(payload) > (32768 if kind == 15 else 16384):
            return
        try:
            if self.app_library is None:
                self.start_app_library()
            if len(self.app_library_input) + len(payload) > 131072:
                raise OSError("application library queue full")
            if self.app_library_language != language:
                encoded = language.encode()
                self.app_library_input.extend(struct.pack("<2sBH", b"\xa5\x5a", ord("G"), len(encoded)) + encoded)
                self.app_library_language = language
            self.app_library_input.extend(struct.pack("<2sBH", b"\xa5\x5a", kind, len(payload)) + payload)
        except (OSError, UcError, ValueError) as error:
            print(f"app library: {error}", file=self.diagnostics, flush=True)
            self.display_message(ord("S"), "app_error")

    def poll_app_library(self, wait_host):
        if self.app_library is None:
            return
        try:
            if self.app_library_input:
                try:
                    written = self.app_library.send(self.app_library_input)
                    del self.app_library_input[:written]
                except BlockingIOError:
                    pass
            try:
                reply = self.app_library.recv(65536)
            except BlockingIOError:
                reply = None
            if reply:
                self.app_library_output.extend(reply)
                while len(self.app_library_output) >= 5:
                    magic, _, length = struct.unpack_from("<2sBH", self.app_library_output)
                    if magic != b"\xa5\x5a" or length > 16384:
                        raise OSError("invalid application library frame")
                    end = 5 + length
                    if len(self.app_library_output) < end:
                        break
                    self.message_input.extend(self.app_library_output[:end])
                    del self.app_library_output[:end]
                    self.poll_generation += 1
            if reply == b"":
                raise EOFError
            wait_host[self.app_library.fileno()] = select.POLLIN | (select.POLLOUT if self.app_library_input else 0)
        except (OSError, EOFError):
            self.app_library.close()
            self.app_library = None
            self.app_library_input.clear()
            self.app_library_output.clear()

    def read_control(self):
        try:
            data = os.read(self.control, 32768)
        except BlockingIOError:
            return
        if not data:
            self.poweroff()
            return
        self.control_input.extend(data)
        if b"\n" not in data:
            return
        lines = self.control_input.split(b"\n")
        self.control_input = lines.pop()
        for line in lines:
            message = json.loads(line)
            kind, *values = message
            if kind in ("pointer", "key", "scroll", "frame", "frames", "text-enter"):
                self.poll_generation += 1
            if kind == "pointer":
                self.events.pointer(*values)
            elif kind == "key":
                self.events.report([(1, int(values[0]), int(values[1]))])
            elif kind == "scroll":
                self.events.report([(2, 8, int(values[0]))])
            elif kind in ("frame", "frames", "text-enter"):
                frames = values[0] if kind == "frames" else [values if kind == "frame" else ("V", values[0])]
                for frame_type, text in frames:
                    payload = text.encode()
                    if len(frame_type) == 1 and frame_type.isascii() and len(payload) <= 16384:
                        self.message_input.extend(struct.pack("<2scH", b"\xa5\x5a", frame_type.encode(), len(payload)))
                        self.message_input.extend(payload)
                        if kind == "text-enter":
                            # 先讓桌面讀完字元，再由 evdev 送出 Enter。
                            self.enter_after.append(self.serial_consumed + len(self.message_input))
            elif kind == "exit":
                self.poweroff()
            elif kind == "app-library":
                self.post_app_library(*values)
            elif kind == "diagnostic":
                print(str(values[0])[:512], file=self.diagnostics, flush=True)
            elif kind == "display-refresh":
                refresh = int(values[0])
                if 1_000 <= refresh <= 240_000 and self.framebuffer.refresh != refresh:
                    self.framebuffer.refresh = refresh
                    print(f"display_refresh_millihertz={refresh}", file=self.diagnostics, flush=True)

    def step(self, wait_host):
        ran = False
        wake_at = float("inf")
        for thread in self.threads.copy():
            if thread.vfork_child:
                continue
            self.thread = thread
            if thread.frame_completion is not None:
                fd = thread.frame_completion
                try:
                    os.read(fd, 1)
                except BlockingIOError:
                    wait_host[fd] = select.POLLIN
                    continue
                thread.frame_completion = None
                self.frame_snapshot_pending = False
            if self.pending_signals and self.dispatch_signal(thread):
                ran = True
                if self.status is not None:
                    break
                continue
            child_wait = thread.child_wait
            if child_wait:
                child, _, pending = self.child_status(child_wait[0])
                if child is None and pending:
                    continue
            socket_wait = thread.socket_wait
            if socket_wait and not socket_wait.ready(self.files):
                fd = socket_wait.host
                wait_host[fd] = wait_host.get(fd, 0) | socket_wait.events
                wake_at = min(wake_at, socket_wait.deadline)
                continue
            now = time.monotonic()
            poll = thread.poll
            input_arrived = poll and poll.generation != self.poll_generation
            if thread.runnable_at > now and not input_arrived and not (poll and poll.host):
                wake_at = min(wake_at, thread.runnable_at)
                continue
            self.uc.context_restore(thread.context)
            if child_wait:
                thread.child_wait = None
                result = self.invoke(self.wait4, *child_wait)
                self.uc.reg_write(UC_ARM64_REG_X0, result & ((1 << 64) - 1))
            if socket_wait:
                thread.socket_wait = None
                result = self.invoke(socket_wait.resume) if self.files.get(socket_wait.fd) is socket_wait.file else -9
                if thread.socket_wait:
                    fd = thread.socket_wait.host
                    wait_host[fd] = wait_host.get(fd, 0) | thread.socket_wait.events
                    wake_at = min(wake_at, thread.socket_wait.deadline)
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
            if self.pending_exec:
                self.commit_exec()
                break
            if self.status is not None or self.stopped:
                break
        return ran, wake_at

    def dispatch_signal(self, thread):
        number = next((sig for sig in sorted(self.pending_signals)
                       if not thread.signal_mask & (1 << (sig - 1))), None)
        if number is None:
            return False
        self.pending_signals.remove(number)
        if thread.socket_wait or thread.poll or thread.child_wait or thread.waiting or thread.runnable_at:
            self.uc.context_restore(thread.context)
            self.uc.reg_write(UC_ARM64_REG_X0, (1 << 64) - errno.EINTR)
            thread.socket_wait = thread.poll = thread.child_wait = None
            thread.waiting = thread.runnable_at = 0
        else:
            self.uc.context_restore(thread.context)
        try:
            if self.signals.deliver(number, 128):
                self.uc.context_update(thread.context)
                return True
        except UcError:
            number = 11
        self.exit_signal, self.status = number, 128 + number
        return True

    def run(self):
        os.set_blocking(self.control, False)
        while True:
            leader = self.processes[LEADER_PID]
            if leader.stopped:
                raise RuntimeError(leader.stopped)
            if leader.status is not None:
                return leader.status
            leader.read_control()
            if leader.status is not None:
                return leader.status
            ran = False
            wait_host = {}
            wake_at = self.mesa.service_fences(wait_host)
            leader.poll_app_library(wait_host)
            for process in tuple(self.processes.values()):
                # 快照未完成時，只讓已核對翻頁協定的桌面執行緒繼續執行。
                if process is not leader and leader.frame_snapshot_pending:
                    continue
                if process.status is None:
                    try:
                        stepped, deadline = process.step(wait_host)
                    except UcError:
                        if process.pid == LEADER_PID:
                            raise
                        process.exit_signal = 11
                        process.status = 139
                    else:
                        ran |= stepped
                        wake_at = min(wake_at, deadline)
                if process.pid != LEADER_PID and (process.status is not None or process.stopped):
                    self.retire(process)
                    ran = True
            if not ran:
                delay = None if wake_at == float("inf") else max(0, wake_at - time.monotonic())
                if wait_host:
                    timeout = -1 if delay is None else min(2**31 - 1, int(delay * 1000 + 0.999))
                    poll_host({**wait_host, self.control: select.POLLIN}, timeout)
                else:
                    select.select([self.control], [], [], delay)

    def retire(self, process):
        pid = process.pid
        if process.stopped:
            print(f"PID {pid}: {process.stopped}", file=self.diagnostics, flush=True)
        code = process.exit_signal or (11 if process.stopped else (process.status & 255) << 8)
        process.close_process()
        del self.processes[pid]
        if process.ppid in self.processes:
            tty = process.terminal_context
            self.exited_children[process.ppid, pid] = ChildExit(code, tty.sid, tty.group)
            self.processes[process.ppid].queue_signal(17)
        for child in self.processes.values():
            if child.ppid == pid:
                child.ppid = 1
                if child.terminal_context.parent_signal:
                    child.queue_signal(child.terminal_context.parent_signal)
        for parent, child in list(self.exited_children):
            if parent == pid:
                del self.exited_children[parent, child]

    def close_process(self):
        if self.uc is None:
            return
        for table in self.descriptor_tables():
            while table:
                _, file = table.popitem()
                self.close_file(file)
        self.threads.clear()
        self.thread = None
        if self.native_orb:
            self.native_orb.close()
        self.native_memory.close(self.uc, self.diagnostics)
        if linux_clock_calls is not None and os.getenv("AGENTICOS_PROFILE_CLOCK") == "1":
            print(f"linux_native_clock pid={self.pid} calls={linux_clock_calls(self.uc._uch)}",
                  file=self.diagnostics, flush=True)
        self.uc = None
        if os.getenv("AGENTICOS_PROFILE_FILE_MAPPING") == "1":
            print(f"linux_file_mmap pid={self.pid} direct_maps={self.direct_file_maps} "
                  f"direct_bytes={self.direct_file_map_bytes}", file=self.diagnostics, flush=True)
        for backing, _ in self.host_mappings:
            backing.release()
        self.host_mappings.clear()
        self.graphics = None
        self.allocate_graphics = None
        self.graphics_transfer = None
        self.native_orb = None
        self.native_orb_mask = None
        self.graphics_children.clear()
        self.calls.clear()
        if self.pending_exec:
            self.pending_exec.close_process()
            self.pending_exec = None

    def shutdown(self):
        if self.app_library is not None:
            self.app_library.close()
        for process in tuple(self.processes.values()):
            process.close_process()
        self.processes.clear()
        self.exited_children.clear()
        if self.framebuffer.memory is not None:
            self.framebuffer.memory.close()
        if self.lock is not None:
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


def run_embedded(root, profile, control, wire, log, present, graphics, width, height, surface=0):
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
                                   present=present, graphics=graphics, width=width, height=height, surface=surface)
            install_shell(process, Path(__file__).with_name("GuestShell"))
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

    root = Path(target).resolve()

    def guest_member(member, destination):
        if member.issym() and member.linkname.startswith("/"):
            # Linux 的絕對連結從該環境的根目錄起算。父目錄本身也可能是連結。
            parent = (root / member.name.lstrip("/")).parent.resolve()
            prefix = os.path.relpath(root, parent)
            member = member.replace(linkname=posixpath.join(prefix, member.linkname.lstrip("/")))
        return tarfile.data_filter(member, destination)

    with tarfile.open(archive, "r:gz") as release:
        release.extractall(root, filter=guest_member)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--width", type=int, default=1024)
    parser.add_argument("--height", type=int, default=768)
    parser.add_argument("--apple-host", action="store_true")
    parser.add_argument("--trace", action="store_true")
    parser.add_argument("arguments", nargs="+")
    args = parser.parse_args()
    if not (0 < args.width <= 4096 and 0 < args.height <= 4096 and args.width * args.height <= 4096 * 2160):
        parser.error("framebuffer 解析度超出支援範圍")
    print(f"display_framebuffer width={args.width} height={args.height}", file=sys.stderr)
    process = LinuxProcess(args.root, args.profile, args.trace, width=args.width, height=args.height)
    process.framebuffer.apple_host = args.apple_host
    source = process.host_path(args.arguments[0])
    try:
        if args.arguments[0] == "/opt/agenticos/agenticos-desktop":
            install_shell(process, Path(__file__).with_name("GuestShell"))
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
