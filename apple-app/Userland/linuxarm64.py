"""在 Apple 使用者空間執行 AArch64 Linux ELF。"""

from __future__ import annotations

import argparse
from bisect import bisect_left, bisect_right
import errno
import fcntl
import json
import linux_seccomp
from weakref import WeakValueDictionary, proxy
from record_locks import RecordLocks
from guest_identity import prepare_guest
from file_views import FileViews
from event_poll import EventPoll, EventWait
from pid_namespace import NEWPID, PidNamespace
from user_namespace import MAP_NAMES, NEWUSER, OVERFLOW, MapFile, UserNamespace
import ctypes
import guest_xattrs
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
from dataclasses import dataclass, field, replace
from contextlib import ExitStack
from functools import lru_cache, partial
from itertools import count
from pathlib import Path

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_HOOK_INTR, UC_MODE_ARM, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE
from unicorn.arm64_const import (UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_TPIDR_EL0,
                                UC_ARM64_REG_X0, UC_ARM64_REG_X8)

from venus import MesaRuntime, VenusSocket, SOCKET as VENUS_SOCKET
from elf_image import PROGRAM, map_file, map_image
from devices import Framebuffer, InputDevice
from graphics_service import FRAME_REQUEST, GraphicsSocket, GraphicsTransfer, OrbAnimation
from native_memory import (DIRECT_IO_MIN, HOST_PAGE_SIZE, NativeMemory, RegisterBatch, accelerated_executable,
                           borrow_guest_buffers, copy_image_segment, enable_linux_clocks, linux_clock_calls, ram_view,
                           discard_private_pages, map_unlinked_shared_file, memory_regions, private_residency,
                           FileSnapshot, private_segment, snapshot_file, snapshot_private_pages)
from network import PairStream, UnixStream, unix_name_for_path, InterfaceSocket, LinuxNetwork, RouteSocket, PacketBudget, SeqPacket, SocketState, SocketWait, host_poller, linux_errno, poll_host
from audio_routes import SPATIAL_CONFIG, SpatialSnapshot
from sound import CONTROL, PcmStream, SoundCard, SoundControl
from signals import SIGILL, UNCATCHABLE, SignalState
from terminal import FIONBIO, PTS, PtyEnd, TerminalContext, TerminalTable
from guest_shell import install_shell
from guest_video import VideoDevice
from host_metrics import cpu_stat, memory_info
from external_volumes import ExternalVolumes, MOUNT_TABLES


PAGE = 4096
STATX_BASIC_STATS = 0x7ff
STATX_BTIME = 0x800
SLICE_INSTRUCTIONS = 80_000
APPLE_TOOL_FRAME = 0x8A
MAX_FILE_IO = 16 * 1024 * 1024
O_NONBLOCK = 0x800
O_CLOEXEC = 0x80000
# Linux arm64 的目錄及禁止跟隨旗標與 x86 不同。
O_DIRECTORY = 1 << 14
O_NOFOLLOW = 1 << 15
O_PATH = 1 << 21
F_SETNOSIGPIPE = getattr(fcntl, "F_SETNOSIGPIPE", 73)
CAP_SYS_CHROOT = 1 << 18
CAP_SYS_ADMIN = 1 << 21
LEADER_PID = 2  # PID 1 保留給 Linux init 的識別，桌面程序使用獨立 PID。
STACK = 0x7FFFFF0000
STACK_SIZE = 1024 * 1024
GRAPHICS_WORKERS = frozenset(f"/opt/agenticos/graphics/{name}" for name in ("board-vulkan", "vulkan-gnu", "vulkan-musl"))
BOOT_CLOCK = getattr(time, "CLOCK_BOOTTIME", getattr(time, "CLOCK_MONOTONIC_RAW", time.CLOCK_MONOTONIC))


# Darwin 的 sys/fcntl.h 定義。部分內嵌 Python 沒有匯出此旗標。
_O_SYMLINK = getattr(os, "O_SYMLINK", 0x00200000)
_O_EVTONLY = getattr(os, "O_EVTONLY", 0x00008000)
_NOFOLLOW_ANY = getattr(os, "O_NOFOLLOW_ANY", 0x20000000) if sys.platform in ("darwin", "ios") else 0


def _plain_guest_path(candidate):
    """由核心逐層拒絕符號連結，只檢查本次查詢，不快取檔案系統狀態。"""
    if not _NOFOLLOW_ANY or ".." in candidate.parts:
        return False
    try:
        parent = os.open(candidate.parent, os.O_RDONLY | os.O_DIRECTORY | _NOFOLLOW_ANY)
        try:
            info = os.stat(candidate.name, dir_fd=parent, follow_symlinks=False)
        finally:
            os.close(parent)
    except FileNotFoundError:
        # 沒有連結且目錄或葉節點尚未建立，與 resolve(strict=False) 一致。
        return True
    except (OSError, NotImplementedError):
        return False
    return not stat.S_ISLNK(info.st_mode)


def device_time_zone(path=Path("/etc/localtime"), native=None):
    if native is not None:
        zone, seconds, data = native
    else:
        seconds, zone, data = time.localtime().tm_gmtoff, "", b""
        try:
            zone = str(path.resolve()).partition("/zoneinfo/")[2]
            data = path.read_bytes()
        except (OSError, RuntimeError):
            pass
    rule = ""
    if data.startswith(b"TZif") and data.endswith(b"\n"):
        footer = data[:-1].rsplit(b"\n", 1)[-1]
        if footer.isascii() and len(footer) <= 255 and footer.decode().isprintable():
            rule = footer.decode()
    if not rule:
        # POSIX TZ 的符號與 UTC 偏移相反。保留半小時和四分之一小時的時區。
        hours, rest = divmod(abs(seconds), 3600)
        rule = f"UTC{'-' if seconds > 0 else '+'}{hours}:{rest // 60:02}:{rest % 60:02}"
    result = ["TZ=" + rule]
    if zone and zone.isascii() and len(zone) <= 127 and all(
            part and all(c.isalnum() or c in '_+-' for c in part) for part in zone.split('/')):
        result.append("AGENTICOS_DEVICE_ZONE=" + zone)
    return result


def page_up(value):
    return (value + PAGE - 1) & -PAGE


def signed(value, width=64):
    mask = (1 << width) - 1
    sign = 1 << (width - 1)
    return ((value & mask) ^ sign) - sign


_descriptor_inodes = count(0x100000)

# Linux renameat2 的 RENAME_NOREPLACE 與 Darwin 的 RENAME_EXCL 數值不同。
# 由檔案系統一次完成排他更名。先檢查再呼叫 rename 可能覆寫同時建立的項目。
_darwin = sys.platform in ("darwin", "ios")
_rename_exclusive = getattr(ctypes.CDLL(None, use_errno=True), "renameatx_np" if _darwin else "renameat2", None)
if _rename_exclusive is not None:
    _rename_exclusive.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    _rename_exclusive.restype = ctypes.c_int


def rename_entry(old, new, exclusive, oldfd=None, newfd=None):
    if not exclusive:
        os.rename(old, new, src_dir_fd=oldfd, dst_dir_fd=newfd)
        return
    if _rename_exclusive is None:
        raise OSError(errno.ENOSYS, "檔案系統未提供排他更名")
    cwd, flag = (-2, 4) if _darwin else (-100, 1)
    if _rename_exclusive(cwd if oldfd is None else oldfd, os.fsencode(old),
                         cwd if newfd is None else newfd, os.fsencode(new), flag) != 0:
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))


@dataclass
class File:
    path: str
    host: int
    offset: int = 0
    entries: list | None = None
    device: object | None = None
    cloexec: bool = False
    volume: object | None = None
    mount_generation: int = -1
    # 在客體內識別同一個開啟的物件，dup 與 fork 的副本沿用此號碼。
    proc_inode: int = field(default_factory=_descriptor_inodes.__next__)

    copies: WeakValueDictionary | None = field(default=None, compare=False, repr=False)

    def live_copies(self):
        if self.copies is None:
            self.copies = WeakValueDictionary()
            self.copies[id(self)] = self
        return self.copies

    @property
    def desktop_stdin(self):
        return self.host < 0 and self.path == "/dev/stdin"

    @property
    def desktop_stdout(self):
        return self.host < 0 and self.path == "/dev/stdout"

    def copy(self, *, cloexec=None):
        copies = self.live_copies()
        file = replace(self, host=os.dup(self.host) if self.host >= 0 else -1,
                       cloexec=self.cloexec if cloexec is None else cloexec)
        copies[id(file)] = file
        if isinstance(file.device, (SeqPacket, UnixStream, PairStream)):
            file.device.references += 1
        elif isinstance(file.device, PtyEnd):
            file.device.retain()
        elif isinstance(file.device, PipeEnd):
            file.device.references[file.device.access] += 1
        return file


@dataclass(frozen=True)
class ProcFDLink:
    number: int
    file: File

    def target(self):
        if self.file.path.startswith("/") or self.file.path.startswith("anon_inode:["):
            return self.file.path
        if isinstance(self.file.device, PipeEnd):
            return f"pipe:[{self.file.proc_inode}]"
        if isinstance(self.file.device, (SocketState, SeqPacket, RouteSocket, InterfaceSocket, VenusSocket, GraphicsSocket)):
            return f"socket:[{self.file.proc_inode}]"
        return "anon_inode:[agenticos]"


@dataclass
class PipeEnd:
    access: int
    nonblocking: bool
    references: list[int]

    def poll_after_peer_close(self, host, events, returned):
        if self.access == os.O_WRONLY:
            return (returned & ~select.POLLHUP) | select.POLLERR
        # Darwin 即使讀完緩衝區仍可能回報 POLLIN。未讀資料可從原生管線取得。
        returned &= select.POLLNVAL
        if events & select.POLLIN and os.fstat(host).st_size:
            returned |= select.POLLIN
        return returned | select.POLLHUP


@dataclass
class EventCounter:
    value: int
    semaphore: bool
    nonblocking: bool
    maximum = (1 << 64) - 2

    def poll(self):
        # Linux POLLRDNORM 與 POLLWRNORM 的位元值由客體 ABI 定義。
        readable = (select.POLLIN | 0x40) if self.value else 0
        writable = (select.POLLOUT | 0x100) if self.value < self.maximum else 0
        return readable | writable

    def update(self, guest, value):
        previous = self.value
        self.value = value
        # 客體執行緒共用排程器。可讀或可寫狀態改變時，才重查各程序的 poll。
        if previous != value and (not previous or not value or previous == self.maximum or value == self.maximum):
            for process in guest.processes.values():
                process.poll_generation += 1

    def read(self, guest, fd, file, vectors):
        if sum(size for _, size in vectors) < 8:
            return -errno.EINVAL
        if not self.value:
            if self.nonblocking:
                raise BlockingIOError(errno.EAGAIN, "eventfd")
            raise SocketWait(fd, file, 0, lambda: self.read(guest, fd, file, vectors),
                             condition=lambda: self.value != 0)
        amount = 1 if self.semaphore else self.value
        self.update(guest, self.value - amount)
        data = amount.to_bytes(8, "little")
        for pointer, size in vectors:
            if size:
                guest.uc.mem_write(pointer, data[:size])
                data = data[size:]
            if not data:
                break
        return 8

    def write(self, guest, fd, file, amount):
        if amount > self.maximum:
            return -errno.EINVAL
        if self.value > self.maximum - amount:
            if self.nonblocking:
                raise BlockingIOError(errno.EAGAIN, "eventfd")
            raise SocketWait(fd, file, 0, lambda: self.write(guest, fd, file, amount),
                             condition=lambda: self.value <= self.maximum - amount)
        self.update(guest, self.value + amount)
        return 8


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
    metal_import: dict | None = None
    readonly_file: bool = False

    def release(self):
        self.references -= 1
        if not self.references and self.mapping is not None:
            if self.metal_import is not None:
                self.metal_import.clear()
            if self.owns_mapping:
                self.mapping.close()
            self.mapping = None


class DesktopInput:
    def __init__(self):
        self.messages = bytearray()
        self.locale = ''
        self.consumed = 0
        self.enter_after = deque()
        self.generation = 0

    def read(self, count, events):
        if not count:
            return b""
        if not self.messages:
            raise BlockingIOError(errno.EAGAIN, "UART")
        result = self.messages[:count]
        del self.messages[:count]
        self.consumed += len(result)
        while self.enter_after and self.enter_after[0] <= self.consumed:
            self.enter_after.popleft()
            events.report([(1, 28, 1)])
            events.report([(1, 28, 0)])
            self.generation += 1
        return result


def poll_slots(data):
    slots = {}
    # Linux 在進入 ppoll 時複製監看清單。相同條件共用查詢，回傳時計入各欄。
    for slot, (fd, events, _) in enumerate(struct.iter_unpack("<ihh", data)):
        if fd >= 0:
            slots.setdefault((fd, events), []).append(slot)
    return slots


# 只重用小清單的欄位配置。每次查詢仍從目前的描述符表與裝置取得就緒狀態。
cached_poll_slots = lru_cache(maxsize=32)(poll_slots)


class SelectWait:
    """將 ARM64 的三份 fd_set 接到共用的客體事件等候佇列。"""
    def __init__(self, guest, count, pointers, timeout, deadline):
        self.generation = guest.poll_generation
        self.input_generation = guest.desktop_input.generation
        self.original_mask = guest.thread.signal_mask
        self.pointers = pointers
        self.size = ((count + 63) // 64) * 8
        self.timeout = timeout
        self.deadline = deadline
        self.slots = {}
        self.guest = guest
        for group, (pointer, event) in enumerate(zip(pointers, (select.POLLIN, select.POLLOUT, select.POLLPRI))):
            if not pointer or not count:
                continue
            if not guest.mapped_with_permission(pointer, pointer + self.size, UC_PROT_READ):
                raise OSError(errno.EFAULT, "fd_set")
            bits = int.from_bytes(guest.uc.mem_read(pointer, self.size), "little") & ((1 << count) - 1)
            while bits:
                fd = (bits & -bits).bit_length() - 1
                bits &= bits - 1
                guest.descriptor(fd)
                self.slots[fd, event] = ((group, fd),)

    def register(self, descriptors):
        for fd, events in self.host.items():
            descriptors[fd] = descriptors.get(fd, 0) | events

    def update_timeout(self):
        if self.timeout:
            remaining = max(0, int((self.deadline - time.monotonic()) * 1_000_000_000))
            self.guest.put_checked(self.timeout, "<qq", *divmod(remaining, 1_000_000_000))

    def finish(self, uc, results, data):
        sets = [0, 0, 0]
        for ((group, fd),), _ in results:
            sets[group] |= 1 << fd
        try:
            for pointer, bits in zip(self.pointers, sets):
                if pointer and self.size:
                    self.guest.put_checked(pointer, f"<{self.size}s", bits.to_bytes(self.size, "little"))
            self.update_timeout()
        except OSError:
            return -errno.EFAULT
        return len(results)


class PollWait:
    def __init__(self, array, data, generation, input_generation):
        self.array = array
        self.size = len(data)
        self.generation = generation
        self.input_generation = input_generation
        self.host = {}
        self.event_driven = False
        if 8 < self.size <= 64 * 8:
            self.slots = cached_poll_slots(bytes(data))
        else:
            self.slots = poll_slots(data)

    def register(self, descriptors):
        for fd, events in self.host.items():
            descriptors[fd] = descriptors.get(fd, 0) | events

    def finish(self, uc, results, data):
        if not self.size:
            return
        if data is None:
            data = uc.mem_read(self.array, self.size)
        flags = [0] * (self.size // 8)
        for slots, returned in results:
            for slot in slots:
                flags[slot] = returned
        changed = False
        for slot, (_, _, previous) in enumerate(struct.iter_unpack("<ihh", data)):
            if previous != flags[slot]:
                struct.pack_into("<h", data, slot * 8 + 6, flags[slot])
                changed = True
        if changed:
            uc.mem_write(self.array, bytes(data))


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
    cpu_ns: int = 0
    graphics_candidate: GraphicsTransfer | None = None
    graphics_pair: GraphicsSocket | None = None
    filters: tuple = ()
    effective: int = 0
    permitted: int = 0


class LinuxProcess:
    def __init__(self, root, profile, trace=False, width=1024, height=768, *, control=0, wire=1, diagnostics=None,
                 present=None, graphics=None, surface=0, create_surface=None, parent=None, pid=LEADER_PID, ppid=1,
                 primary=False):
        self.pid, self.ppid = pid, ppid
        self.zone_env = parent.zone_env if parent else None
        self.user_ns = parent.user_ns if parent else UserNamespace()
        self.pid_ns = parent.pid_ns if parent else PidNamespace()
        self.sealed_root = parent.sealed_root if parent else False
        self.start_ticks = self.clock_stamp(7) // 10_000_000
        self.cpu_ns = 0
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
        self.app_library_package_end = 0
        self.app_library_output = bytearray()
        self.app_library_language = None
        self.open_webview = parent.open_webview if parent else None
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        # 瀏覽器由 zygote 分出的工作程序會反覆執行排版及繪圖。只為這些
        # 程序增加快取，顯示服務及一般子程序保留原本的容量。
        if parent is not None and not primary:
            capacity = 32 if parent.browser_zygote else 16
            self.uc.ctl_set_tcg_buffer_size(capacity * 1024 * 1024)
        self.browser_zygote = bool(parent and parent.browser_zygote)
        # ctypes 回呼會保留註冊者。只讓程序持有引擎，結束時即可釋放客體位址空間。
        self.interrupt_hook = Uc.hook_add(proxy(self.uc), UC_HOOK_INTR, self.interrupt)
        # 子程序可在 chroot 前安裝依時鐘參數決定的 seccomp 規則。
        # 原生捷徑會在過濾前返回，僅初始程序使用，fork 和 exec 均經過完整檢查。
        self.native_clocks = (enable_linux_clocks is not None and not trace and parent is None
                              and os.getenv("AGENTICOS_PYTHON_CLOCK") != "1")
        if self.native_clocks:
            enable_linux_clocks(self.uc._uch)
        self.framebuffer = parent.framebuffer if parent else Framebuffer(
            self.profile / "framebuffer.bin", width, height, present, surface, create_surface)
        self.display_resize_supported = False
        self.overlap_frame_snapshot = False
        self.frame_snapshot_pending = False
        self.interaction_until = 0.0
        self.events = parent.events if parent else InputDevice(width, height)
        self.native_memory = NativeMemory()
        self.filter_cache = linux_seccomp.DecisionCache()
        self.syscall_registers = RegisterBatch((UC_ARM64_REG_X8, *range(UC_ARM64_REG_X0, UC_ARM64_REG_X0 + 6)))
        self.graphics_callbacks = graphics
        self.graphics = graphics[0] if graphics else None
        self.native_orb = OrbAnimation(self, graphics[1]) if graphics else None
        self.native_damage = graphics[2] if graphics and len(graphics) > 2 else None
        self.native_orb_mask = graphics[3] if graphics and len(graphics) > 3 else None
        self.allocate_graphics = graphics[4] if graphics and len(graphics) > 4 else None
        self.stage_source = graphics[5] if graphics and len(graphics) > 5 else None
        self.graphics_transfer = None
        self.graphics_children = {}
        self.descriptors = {0: File("/dev/stdin", -1), 1: File("/dev/stdout", -1), 2: File("/dev/stderr", -1)}
        self.devices = {"/dev/fb0": self.framebuffer, "/dev/graphics/fb0": self.framebuffer,
                        "/dev/input/event0": self.events, "/dev/urandom": os.urandom}
        self.mesa = parent.mesa if parent else MesaRuntime(Path(__file__).resolve().parent, self.diagnostics)
        self.host_mappings = []
        self.readonly_ranges = []
        # 尚未配置實體頁面的私有匿名保留區，儲存半開的客體位址區間。
        self.reservations = []
        self.private_anonymous = []
        self.shared_ranges = []
        self.data_limit = parent.data_limit if parent else ((1 << 64) - 1,) * 2
        self.direct_file_maps = 0
        self.direct_file_map_bytes = 0
        self.file_views = parent.file_views if parent else FileViews()
        self.shared_files = parent.shared_files if parent else WeakValueDictionary()
        self.record_locks = parent.record_locks if parent else RecordLocks()
        self.unix_names = parent.unix_names if parent else {}
        self.unix_pending = parent.unix_pending if parent else [0]
        self.seqpacket_budget = parent.seqpacket_budget if parent else PacketBudget()
        self.network = LinuxNetwork(self, File)
        self.audio = parent.audio if parent else SoundCard(Path(__file__).resolve().parent, self.profile)
        self.terminals = parent.terminals if parent else TerminalTable(File)
        self.tty_context = replace(parent.terminal_context) if parent else TerminalContext(pid, pid)
        self.pending_signals = set()
        # fork、dup 和 exec 後仍從同一個桌面輸入串流消耗資料。
        self.desktop_input = parent.desktop_input if parent else DesktopInput()
        self.browser_session = parent.browser_session if parent else None
        self.volumes = parent.volumes if parent else ExternalVolumes()
        self.poll_generation = 0
        self.control_input = bytearray()
        self.control_package = None
        self.status = None
        self.exit_signal = 0
        self.threads = [Thread(pid, filters=parent.thread.filters if parent else ())]
        self.thread = self.threads[0]
        self.next_address = 0x40000000
        self.break_base = 0
        self.break_end = 0
        self.stopped = None
        self.pending_exec = None
        self.signals = SignalState(self, STACK)
        self.calls = {5: self.setxattr, 8: self.getxattr, 11: self.listxattr, 14: self.removexattr,
                      17: self.getcwd, 19: self.eventfd2, 20: self.epoll_create1,
                      21: self.epoll_ctl, 22: self.epoll_pwait, 23: self.dup, 24: self.dup3, 25: self.fcntl, 29: self.ioctl, 32: self.flock,
                      34: self.mkdirat, 35: self.unlinkat, 36: self.symlinkat, 37: self.linkat, 38: self.renameat, 39: self.umount,
                      43: self.statfs, 44: self.fstatfs,
                      46: self.ftruncate, 48: self.access,
                      49: self.chdir, 50: self.fchdir, 51: self.chroot, 53: self.unix_chmodat, 55: self.fchown, 56: self.openat, 57: self.close, 59: self.pipe2,
                      61: self.getdents,
                      62: self.seek, 63: self.read, 64: self.write, 65: self.readv, 66: self.writev,
                      67: self.pread, 68: self.pwrite, 72: self.pselect6, 73: self.ppoll, 78: self.readlinkat, 79: self.statat,
                      80: self.fstat, 82: self.sync, 83: self.sync, 93: self.exit, 94: self.exit_group, 95: self.waitid,
                      90: self.capget, 91: self.capset, 96: self.set_tid_address, 97: self.unshare, 98: self.futex, 99: self.set_robust_list,
                      101: self.nanosleep, 113: self.clock_gettime, 114: self.clock_getres, 115: self.clock_nanosleep,
                      120: self.sched_getscheduler, 121: self.sched_getparam,
                      124: self.yield_thread, 129: self.kill, 132: self.signals.altstack, 134: self.signals.action,
                      135: self.signals.mask, 139: self.signals.sigreturn, 142: self.reboot, 144: self.setgid,
                      146: self.setuid, 147: self.setresid, 148: self.getresid,
                      149: self.setresgid, 150: self.getresgid, 154: self.setpgid,
                      155: self.getpgid, 156: self.getsid, 157: self.setsid, 160: self.uname,
                      163: self.getrlimit, 167: self.prctl, 169: self.gettimeofday,
                      172: self.getpid, 173: self.getppid, 174: self.getuid, 175: self.getuid,
                      176: self.getgid, 177: self.getgid, 178: self.gettid, 179: self.sysinfo,
                      185: self.missing, 198: self.network.new_socket, 199: self.socketpair,
                      200: self.network.bind, 201: self.network.listen, 202: self.network.accept,
                      203: self.network.connect, 204: self.getsockname, 205: self.getpeername,
                      206: self.sendto, 207: self.recvfrom, 208: self.setsockopt, 209: self.getsockopt,
                      210: self.network.shutdown, 211: self.network.sendmsg, 212: self.network.recvmsg,
                      214: self.brk, 215: self.munmap,
                      220: self.clone, 221: self.execve, 222: self.mmap, 226: self.mprotect, 232: self.mincore,
                      233: self.madvise, 260: self.wait4, 261: self.prlimit, 278: self.getrandom, 279: self.memfd_create,
                      242: self.network.accept4, 276: self.renameat2, 277: self.seccomp, 291: self.statx, 439: self.access}
        if parent is None:
            self.processes[pid] = self

    def map_program_segment(self, stream, left, length, flags, displacement, offset, size):
        image = private_segment(self.profile, stream.fileno(), os.fstat(stream.fileno()),
                                length, displacement, offset, size, frozen=True)
        if image is None:
            return False
        with image:
            location = ctypes.addressof(ctypes.c_ubyte.from_buffer(image))
            mapping = image.obj
        self.map_backing(left, length, flags, mapping, location, shared_on_fork=False)
        return True

    def load(self, binary, arguments, environment=None, executable=None):
        if executable is None:
            try:
                executable = "/" + binary.relative_to(self.root).as_posix()
            except ValueError:
                executable = arguments[0]
        self.executable_path = executable
        self.browser_zygote = bool(self.browser_session and "--type=zygote" in arguments)
        borrow_memory = borrow_guest_buffers if ram_view is not None else None
        desktop = (self.pid == LEADER_PID and executable == "/opt/agenticos/agenticos-desktop"
                   and arguments[0] == executable)
        with binary.open("rb") as stream, ExitStack() as stack:
            share = frozen = None
            if self.browser_session and executable == "/opt/google/chrome/chrome":
                share = partial(self.browser_session.map_segment, self)
            else:
                info = os.fstat(stream.fileno())
                if info.st_size >= 8 << 20 and stat.S_ISREG(info.st_mode):
                    frozen = snapshot_file(self.profile, stream.fileno(), info, info.st_size)
                    if frozen is not None:
                        stream = stack.enter_context(frozen)
                        share = self.map_program_segment
            data, acceleration = accelerated_executable(stream, desktop=desktop, frozen=frozen is not None)
            if data is None or frozen is not None:
                del data
                image = map_file(self.uc, stream, 0x10000000, 0x40000000, borrow_memory, share)
            else:
                image = map_image(self.uc, data, 0x10000000, 0x40000000, copy_image_segment)
                del data
        linker = None
        # 只有 glibc 動態程式需要準備隨附的載入器與圖形元件。
        mesa = self.mesa.install(self) if image.interpreter == "/lib/ld-linux-aarch64.so.1" else None
        if image.interpreter:
            linker_path = self.host_path(image.interpreter)
            # 精簡環境使用隨附的 glibc。已安裝的發行版使用自己的載入器與函式庫。
            bundled_linker = mesa and (executable in GRAPHICS_WORKERS or not linker_path.is_file())
            if bundled_linker:
                linker_path = self.host_path(mesa + image.interpreter)
            with linker_path.open("rb") as stream:
                linker = map_file(self.uc, stream, 0x100000000, STACK - STACK_SIZE, borrow_memory)
            if linker.interpreter:
                raise ValueError("動態連結器不可再指定另一個連結器")
        # 已核對的桌面會在翻頁執行緒返回前保留 fbdev 內容。
        self.overlap_frame_snapshot = desktop and "desktopSHA256" in acceleration
        if self.native_orb:
            self.native_orb.install(acceleration)
        if "bulkMemory" in acceleration:
            self.native_memory.install(self.uc, acceleration["bulkMemory"])
            if self.stage_source and os.getenv("AGENTICOS_INTERPRETED_SOURCE_ROWS") != "1":
                for loop in acceleration.get("sourceRows", ()):
                    self.native_memory.install_source_loop(self.uc, loop, acceleration["bulkMemory"]["memcpy"], self.stage_source)
            if acceleration.get("panelRows") and os.getenv("AGENTICOS_INTERPRETED_PANEL_ROWS") != "1":
                self.native_memory.install_panel_rows(self.uc, acceleration["panelRows"], acceleration["bulkMemory"]["memcpy"])
        if "edgeSlot" in acceleration and os.getenv("AGENTICOS_INTERPRETED_EDGE_SLOT") != "1":
            self.native_memory.install_edge_slot(self.uc, acceleration["edgeSlot"])
        if "edgeClear" in acceleration and os.getenv("AGENTICOS_INTERPRETED_EDGE_CLEAR") != "1":
            self.native_memory.install_edge_clear(self.uc, acceleration["edgeClear"])
        if os.getenv("AGENTICOS_INTERPRETED_GLYPH_ROW") != "1":
            if "alphaMask" in acceleration:
                self.native_memory.install_native_subroutine(self.uc, acceleration["alphaMask"], "alpha_mask")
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
        if os.getenv("AGENTICOS_INTERPRETED_LAYER_COLORS") != "1":
            if "mixedLayerRow" in acceleration and os.getenv("AGENTICOS_INTERPRETED_MIXED_LAYER") != "1":
                self.native_memory.install_pixel_row(self.uc, acceleration["mixedLayerRow"], "mixed_layer_row",
                                                     "uc_aos_mixed_layer_install")
            for key, name in (("layerRGBRow", "layer_rgb_row"), ("layerRGBARow", "layer_rgba_row")):
                if key in acceleration:
                    self.native_memory.install_pixel_row(self.uc, acceleration[key], name,
                                                         "uc_aos_layer_color_row_install")
        if "scaleRGBRow" in acceleration and os.getenv("AGENTICOS_INTERPRETED_RGB_SCALE") != "1":
            self.native_memory.install_pixel_row(self.uc, acceleration["scaleRGBRow"], "scale_rgb_row",
                                                 "uc_aos_scale_rgb_row_install")
        if "scaleBitmap" in acceleration and os.getenv("AGENTICOS_INTERPRETED_SCALE_BITMAP") != "1":
            self.native_memory.install_native_subroutine(self.uc, acceleration["scaleBitmap"], "scale_bitmap")
        if "reallocCopy" in acceleration and os.getenv("AGENTICOS_INTERPRETED_REALLOC_COPY") != "1":
            self.native_memory.install_pixel_row(self.uc, acceleration["reallocCopy"], "realloc_copy",
                                                 "uc_aos_realloc_copy_install")
        if "imageIndexRow" in acceleration and os.getenv("AGENTICOS_INTERPRETED_IMAGE_INDEX") != "1":
            self.native_memory.install_pixel_row(self.uc, acceleration["imageIndexRow"], "image_index_row",
                                                 "uc_aos_image_index_row_install")
        if os.getenv("AGENTICOS_INTERPRETED_PIXEL_ROWS") != "1":
            for key, name in (("rgbCopyRow", "rgb_copy_row"), ("contiguousIndexRow", "contiguous_index_row")):
                if key in acceleration:
                    self.native_memory.install_pixel_row(self.uc, acceleration[key], name, "uc_aos_pixel_row_install")
        if "videoBlendRow" in acceleration and os.getenv("AGENTICOS_INTERPRETED_VIDEO_BLEND_ROW") != "1":
            self.native_memory.install_native_subroutine(self.uc, acceleration["videoBlendRow"], "video_blend_row")
        if "videoBlendBitmap" in acceleration and os.getenv("AGENTICOS_INTERPRETED_VIDEO_BLEND_BITMAP") != "1":
            self.native_memory.install_native_subroutine(self.uc, acceleration["videoBlendBitmap"], "video_blend_bitmap")
        if "prepareVideoGlass" in acceleration and os.getenv("AGENTICOS_INTERPRETED_VIDEO_GLASS") != "1":
            self.native_memory.install_native_subroutine(self.uc, acceleration["prepareVideoGlass"], "prepare_video_glass")
        if "backdropSamples" in acceleration and os.getenv("AGENTICOS_INTERPRETED_BACKDROP_SAMPLES") != "1":
            self.native_memory.install_pixel_row(self.uc, acceleration["backdropSamples"], "backdrop_samples",
                                                 "uc_aos_backdrop_samples_install")
        if "backdropRow" in acceleration and os.getenv("AGENTICOS_INTERPRETED_BACKDROP") != "1":
            self.native_memory.install_pixel_row(self.uc, acceleration["backdropRow"], "backdrop_row",
                                                 "uc_aos_backdrop_row_install")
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
            if "resolvedCoverage" in acceleration and os.getenv("AGENTICOS_INTERPRETED_RESOLVED_COVERAGE") != "1":
                self.native_memory.install_resolved_coverage(self.uc, acceleration["resolvedCoverage"])
            if "coverageBlend" in acceleration:
                tail = acceleration.get("coverageTail") if os.getenv("AGENTICOS_INTERPRETED_COVERAGE_TAIL") != "1" else None
                self.native_memory.install_coverage(self.uc, acceleration["coverageBlend"], tail=tail)
                if "coverageEntry" in acceleration and os.getenv("AGENTICOS_INTERPRETED_COVERAGE_ENTRY") != "1":
                    self.native_memory.install_coverage_entry(self.uc, acceleration["coverageEntry"])
                if ("boldGlyphEntry" in acceleration and "coverageEntry" in acceleration and
                        os.getenv("AGENTICOS_INTERPRETED_GLYPH_ROW") != "1" and
                        os.getenv("AGENTICOS_INTERPRETED_BOLD_GLYPH_ENTRY") != "1"):
                    self.native_memory.install_coverage_entry(
                        self.uc, {**acceleration["coverageEntry"], **acceleration["boldGlyphEntry"]}, "bold_glyph_entry")
        if ("damage" in acceleration and self.native_damage is not None and
                os.getenv("AGENTICOS_INTERPRETED_DAMAGE") != "1"):
            self.native_memory.install_damage(self.uc, acceleration["damage"], self.native_damage)
            if len(self.graphics_callbacks) > 9:
                self.native_memory.install_layer_row(self.uc, acceleration["damage"], self.graphics_callbacks[9])
        if ("orbMask" in acceleration and self.native_orb_mask is not None and
                os.getenv("AGENTICOS_INTERPRETED_ORB_MASK") != "1"):
            self.native_memory.install_orb_mask(self.uc, acceleration["orbMask"], self.native_orb_mask)
        if desktop:
            profile = "indexed" if self.overlap_frame_snapshot else "matched" if acceleration else "none"
            memory = self.native_memory
            panels = sum(key.startswith("panel_rows_") for key in memory.graphics_hooks)
            print(f"desktop_acceleration profile={profile} panel_rows={panels} "
                  f"native={','.join(sorted(memory.operations)) or 'none'}", file=self.diagnostics, flush=True)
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
        if environment is None:
            variables.extend(self.zone_env or device_time_zone())
        if executable == "/opt/agenticos/agenticos-desktop":
            variables.append("AGENTICOS_VOLUME_PICKER=1")
            if self.graphics:
                variables.append("AGENTICOS_GRAPHICS_TRY_RECEIVE=1")
            pages = ["disks", "processes"]
            if cpu_stat():
                pages.extend(("device", "cores"))
            if memory_info():
                pages.append("memory")
            if self.network.node("/proc/net/dev"):
                pages.append("network")
            if self.host_path("/etc/passwd").is_file() and self.host_path("/etc/group").is_file():
                pages.append("accounts")
            variables.append("AGENTICOS_MONITOR_PAGES= " + " ".join(pages) + " ")
        if self.open_webview and executable == "/opt/agenticos/agenticos-desktop":
            variables.append("AGENTICOS_NATIVE_WALLPAPER=delta-v1")
            variables.append("AGENTICOS_METAL_GIF=1")
            variables.append("AGENTICOS_METAL_SVG=1")
        if mesa:
            defaults = {"VK_DRIVER_FILES": mesa + "/virtio_icd.json",
                        "__EGL_VENDOR_LIBRARY_FILENAMES": mesa + "/egl_vendor.json",
                        "LIBGL_DRIVERS_PATH": mesa + "/dri", "MESA_LOADER_DRIVER_OVERRIDE": "zink",
                        "GALLIUM_DRIVER": "zink", "VN_DEBUG": "vtest", "VTEST_SOCKET_NAME": VENUS_SOCKET,
                        "EGL_PLATFORM": "surfaceless"}
            if bundled_linker:
                defaults["LD_LIBRARY_PATH"] = mesa + "/lib"
            if self.host_path(mesa + "/egl_apple.json").is_file():
                defaults["__EGL_VENDOR_LIBRARY_FILENAMES"] = mesa + "/egl_apple.json:" + mesa + "/egl_vendor.json"
            if self.host_path(mesa + "/panel-wsi").is_file():
                defaults["AGENTICOS_PANEL_WSI"] = "1"
            names = {entry.partition("=")[0] for entry in variables}
            variables.extend(f"{key}={value}" for key, value in defaults.items() if key not in names)
        env = [push(os.fsencode(var) + b"\0") for var in variables]
        random = push(os.urandom(16))
        platform = push(b"aarch64\0")
        execfn = push(os.fsencode(executable) + b"\0") if executable else argv[0]
        aux = (3, image.phdr, 4, PROGRAM.size, 5, image.phnum, 6, PAGE, 7, linker.base if linker else 0, 9, image.entry, 11, self.getuid(), 12, self.getuid(),
               13, self.getgid(), 14, self.getgid(),
               15, platform, 16, 3, 17, 100, 23, 0, 25, random, 26, 0, 31, execfn, 0, 0)
        words = (len(argv), *argv, 0, *env, 0, *aux)
        pointer = (pointer - len(words) * 8) & -16
        self.put(pointer, f"<{len(words)}Q", *words)
        self.uc.reg_write(UC_ARM64_REG_SP, pointer)
        self.uc.reg_write(UC_ARM64_REG_PC, linker.entry if linker else image.entry)
        self.thread.context = self.uc.context_save()

    def syscall_pc(self):
        return self.uc.reg_read(UC_ARM64_REG_PC)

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
        if self.thread.filters:
            verdict = self.filter_cache.lookup(self.thread.filters, operation)
            if verdict is None:
                verdict = linux_seccomp.decide(self.thread.filters, operation, self.syscall_pc, args)
            action, data = verdict & 0xffff0000, verdict & 0xffff
            if action == linux_seccomp.ERRNO:
                uc.reg_write(UC_ARM64_REG_X0, -min(data, 4095) & ((1 << 64) - 1))
                return
            if action != linux_seccomp.ALLOW:
                if action == linux_seccomp.TRAP:
                    pc = self.syscall_pc()
                    try:
                        if self.signals.deliver(31, 1, pc, syscall=operation, error=data):
                            return
                    except UcError:
                        pass
                self.exit_signal, self.status = 31, 159
                uc.emu_stop()
                return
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
            if error.errno in (errno.ENODATA, getattr(errno, "ENOATTR", errno.ENODATA)):
                return -61  # Linux ENODATA
            return -linux_errno(error.errno or errno.EIO)

    def put(self, address, fmt, *values):
        self.uc.mem_write(address, struct.pack(fmt, *values))

    def get(self, address, fmt):
        return struct.unpack(fmt, self.uc.mem_read(address, struct.calcsize(fmt)))

    def mapped_with_permission(self, address, end, permission):
        if not 0 <= address < end <= 1 << 64:
            return False
        # 單一 RAM 區段直接交給引擎核對權限。跨段、特殊映射仍逐段驗證。
        if ram_view is not None and end - address <= 128 << 20 and ram_view(
                self.uc._uch, address, end - address, permission):
            return True
        for start, last, permissions in sorted(memory_regions(self.uc)):
            if last < address:
                continue
            if start > address or permissions & permission != permission:
                return False
            address = last + 1
            if address >= end:
                return True
        return False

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

    def path(self, dirfd, pointer, *, metadata=False):
        path = self.string(pointer)
        if self.sealed_root:
            if metadata and not path.startswith("/") and signed(dirfd, 32) != -100:
                # 已開啟的 proc 目錄仍可列舉本程序的描述元與執行緒。
                directory = self.descriptor(dirfd)
                if directory.host < 0 and isinstance(directory.entries, tuple) and ".." not in path.split("/"):
                    name = posixpath.normpath(posixpath.join(directory.path, path))
                    if directory.path == "/proc" and path == ".":
                        return directory.path
                    if name in ("/proc/self/fd", "/proc/self/task") or (
                            posixpath.dirname(name) == "/proc/self/fd" and posixpath.basename(name).isdecimal()):
                        return name
            raise OSError(errno.ENOENT, "客體檔案系統已隔離")
        if not path:
            raise OSError(errno.ENOENT, "guest path")
        if path.startswith("/"):
            return "/" + posixpath.normpath(path).lstrip("/")
        base = self.working_directory if signed(dirfd, 32) == -100 else self.descriptor(dirfd).path
        return "/" + posixpath.normpath(posixpath.join(base, path)).lstrip("/")

    def host_path(self, path):
        if self.sealed_root:
            raise OSError(errno.EACCES, "客體檔案系統已隔離")
        if self.volumes.lookup(path):
            raise OSError(errno.EACCES, "external volume requires directory descriptor")
        candidate = self.root / path.lstrip("/")
        host = candidate if _plain_guest_path(candidate) else candidate.resolve()
        if not host.is_relative_to(self.root):
            raise OSError(errno.EACCES, "guest root")
        return host

    def host_entry(self, path):
        # unlink、rename、lstat 等操作的是目錄項目，不能解析最後一層符號連結。
        if path == "/":
            raise OSError(errno.EBUSY, "客體根目錄")
        if self.volumes.lookup(path):
            raise OSError(errno.EACCES, "外接磁碟項目")
        parent, leaf = posixpath.split(path)
        return self.host_path(parent) / leaf

    def descriptor(self, fd):
        if fd not in self.files:
            raise OSError(errno.EBADF, "guest descriptor")
        if self.files[fd].volume and self.files[fd].volume.fd < 0:
            raise OSError(errno.ENODEV, "detached volume")
        return self.files[fd]

    def proc_node(self, path):
        if path == "/proc/agenticos-framebuffer":
            surface = self.framebuffer.active
            stats = surface.present(None) if surface.present else None
            result = dict(width=surface.width, height=surface.height,
                          refresh_millihertz=self.framebuffer.refresh, available=isinstance(stats, dict))
            if isinstance(stats, dict):
                result.update(stats)
            return (json.dumps(result, separators=(",", ":")) + "\n").encode()
        if path == "/proc/stat":
            return cpu_stat()
        if path == "/proc/meminfo":
            return memory_info()
        node = self.volumes.table(path)
        return self.proc_process_node(path) if node is None else node

    def proc_process_node(self, path):
        if path == "/proc":
            static_entries = (("self", stat.S_IFLNK, 1), ("stat", stat.S_IFREG, 2),
                              ("meminfo", stat.S_IFREG, 3), (".agenticos-userland", stat.S_IFREG, 4),
                              ("agenticos-framebuffer", stat.S_IFREG, 5))
            processes = tuple((str(self.pid_ns.local(pid)), stat.S_IFDIR, 0x10000 + pid)
                              for pid, process in self.processes.items()
                              if process.status is None and self.pid_ns.contains(process.pid_ns))
            return static_entries + processes
        if path == "/proc/.agenticos-userland":
            return b"AgenticOS\n"
        parts = path.split("/")
        if not 3 <= len(parts) <= 6 or parts[1] != "proc":
            return None
        process = self.proc_process(parts[2])
        if process is None or process.status is not None:
            return None
        if len(parts) == 3:
            return (("stat", stat.S_IFREG, 2), ("status", stat.S_IFREG, 3), ("task", stat.S_IFDIR, 4),
                    ("fd", stat.S_IFDIR, 5), ("fdinfo", stat.S_IFDIR, 6), ("ns", stat.S_IFDIR, 10)) + tuple(
                        (name, stat.S_IFREG, i) for i, name in enumerate(MAP_NAMES, 7))
        if parts[3] == "ns":
            if len(parts) == 4:
                return (("user", stat.S_IFLNK, process.user_ns.inode),
                        ("pid", stat.S_IFLNK, process.pid_ns.inode))
            if len(parts) == 5 and parts[4] == "pid":
                return process.pid_ns
            if len(parts) == 5 and parts[4] == "user":
                return process.user_ns
            raise OSError(errno.ENOENT, "不支援的命名空間")
        if parts[3] in ("fd", "fdinfo"):
            if process is not self:
                raise OSError(errno.EACCES, "另一個程序的描述元")
            links = parts[3] == "fd"
            if len(parts) == 4:
                kind = stat.S_IFLNK if links else stat.S_IFREG
                return tuple((str(n), kind, file.proc_inode) for n, file in sorted(self.files.items()))
            if len(parts) != 5 or not parts[4].isascii() or not parts[4].isdecimal() or len(parts[4]) > 4:
                raise OSError(errno.ENOENT, "客體描述元")
            number = int(parts[4])
            file = self.files.get(number)
            if str(number) != parts[4] or file is None:
                raise OSError(errno.ENOENT, "客體描述元")
            if links:
                return ProcFDLink(number, self.descriptor(number))
            flags = self.fd_status_flags(file) | (O_CLOEXEC if file.cloexec else 0)
            try:
                position = os.lseek(file.host, 0, os.SEEK_CUR) if file.host >= 0 else file.offset
            except OSError:
                position = 0
            return (f"pos:\t{position}\nflags:\t0{flags:o}\nmnt_id:\t{file.volume.id if file.volume else 1}\n"
                    f"ino:\t{self.file_stat(file).st_ino}\n").encode()
        if parts[3] == "task":
            if len(parts) == 4:
                return tuple((str(self.pid_ns.local(thread.tid)), stat.S_IFDIR, 0x20000 + thread.tid) for thread in process.threads)
            thread = next((thread for thread in process.threads if str(self.pid_ns.local(thread.tid)) == parts[4]), None)
            if thread is None:
                return None
            if len(parts) == 5:
                return (("stat", stat.S_IFREG, 2),)
            if parts[5] == "stat":
                return process.proc_stat(self, thread)
            return None
        if len(parts) != 4:
            return None
        if parts[3] == "status":
            # 客體只有一個底層帳號，程序身分須以讀取端的命名空間表示。
            uid, gid = self.getuid(), self.getgid()
            return (f"Pid:\t{self.pid_ns.local(process.pid)}\nPPid:\t{self.visible_pid(process.ppid)}\n"
                    f"Uid:\t{uid}\t{uid}\t{uid}\t{uid}\n"
                    f"Gid:\t{gid}\t{gid}\t{gid}\t{gid}\n").encode()
        if parts[3] in MAP_NAMES:
            if process is not self:
                raise OSError(errno.EACCES, "不能操作其他程序的身分對應")
            return MapFile(self.user_ns, parts[3])
        if parts[3] == "stat":
            return process.proc_stat(self)
        return None

    def fd_status_flags(self, file):
        if isinstance(file.device, EventPoll):
            return os.O_RDWR
        if isinstance(file.device, MapFile):
            return file.device.access
        if isinstance(file.device, (PipeEnd, PtyEnd, GraphicsSocket, SeqPacket, SocketState, EventCounter)):
            access = file.device.access if isinstance(file.device, (PipeEnd, PtyEnd)) else os.O_RDWR
            return access | (O_NONBLOCK if file.device.nonblocking else 0)
        if isinstance(file.device, PcmStream):
            return file.device.flags
        if file.host < 0:
            return os.O_WRONLY if file.path in ("/dev/stdout", "/dev/stderr") else os.O_RDONLY
        host_flags = fcntl.fcntl(file.host, fcntl.F_GETFL)
        flags = host_flags & os.O_ACCMODE
        if host_flags & os.O_APPEND:
            flags |= 0x400
        if host_flags & os.O_NONBLOCK:
            flags |= O_NONBLOCK
        return flags

    def proc_process(self, identity):
        if identity == "self":
            return self
        if len(identity) < 11 and identity.isascii() and identity.isdecimal():
            return self.pid_ns.resolve(int(identity), self.processes)
        return None

    def proc_stat(self, reader, thread=None):
        name = posixpath.basename(self.executable_path).replace("\n", " ")
        now = time.monotonic()
        waiting = all(task.waiting or task.poll or task.socket_wait or task.child_wait or
                      task.vfork_child or task.runnable_at > now for task in ((thread,) if thread else self.threads))
        state = "T" if self.stopped else "S" if waiting else "R"
        fields = [0] * 21  # /proc/PID/stat 第 4 至 24 欄，常駐記憶體用 -1 標示未知。
        fields[0] = reader.visible_pid(self.ppid)
        fields[10] = (thread.cpu_ns if thread else self.cpu_ns) // 10_000_000
        fields[16] = len(self.threads)
        fields[18] = self.start_ticks
        fields[19] = sum(last - start + 1 for start, last, _ in memory_regions(self.uc)) if thread is None else 0
        fields[20] = -1
        return f"{reader.pid_ns.local(thread.tid if thread else self.pid)} ({name}) {state} {' '.join(map(str, fields))}\n".encode()

    def volume_reply(self, token, path="", error=""):
        self.display_message(0x87, json.dumps([token, path, error]))

    def put_statfs(self, destination, info, volume):
        # Linux AArch64 的 struct statfs；Apple 已掛載的空間以使用者空間檔案系統呈現。
        self.put(destination, "<7Q2I7Q", 0x65735546 if volume else 0x858458f6, info.f_bsize,
                 info.f_blocks, info.f_bfree, info.f_bavail, info.f_files, info.f_ffree,
                 volume.id if volume else 1, 0, info.f_namemax, info.f_frsize,
                 int(bool(info.f_flag & os.ST_RDONLY)), 0, 0, 0, 0)
        return 0

    def statfs(self, address, destination, *_):
        path = self.path(-100, address)
        volume = self.volumes.lookup(path)
        if volume:
            volume.stat(path)
        info = os.fstatvfs(volume.fd) if volume else os.statvfs(self.host_path(path))
        return self.put_statfs(destination, info, volume)

    def fstatfs(self, fd, destination, *_):
        file = self.descriptor(fd)
        if file.host < 0:
            return -errno.ENODEV
        return self.put_statfs(destination, os.fstatvfs(file.host), file.volume)

    def umount(self, address, flags, *_):
        path = self.path(-100, address)
        if flags & ~8:  # UMOUNT_NOFOLLOW
            return -errno.EINVAL
        parts = path.split("/")
        if len(parts) == 6 and parts[1:4] == ["proc", "self", "fd"] and parts[4].isdecimal():
            path = posixpath.join(self.descriptor(int(parts[4])).path, parts[5])
        volume = self.volumes.by_path.get(path)
        if not volume:
            return -errno.EINVAL
        for process in self.processes.values():
            if (self.volumes.lookup(process.working_directory) is volume or
                    any(file.volume is volume for table in process.descriptor_tables() for file in table.values())):
                return -errno.EBUSY
        self.volumes.detach(volume.token)
        self.desktop_input.generation += 1
        self.volume_reply(volume.token)
        return 0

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

    def chroot(self, address, *_):
        # 只支援不可逆的空根目錄。禁止以一般路徑、符號連結或外部磁碟替代。
        if (self.sealed_root or not self.thread.effective & CAP_SYS_CHROOT or self.pid_ns.parent is None
                or self.string(address).rstrip("/") != "/proc/self/fdinfo"):
            return -errno.EPERM
        if self.thread.vfork_parent and self.thread.cwd is not None:
            return -errno.EPERM
        if len(self.threads) != 1 + int(self.thread.vfork_parent is not None):
            return -errno.EBUSY
        self.sealed_root = True
        self.cwd = "/"
        return 0

    def chdir(self, address, *_):
        if self.sealed_root:
            return 0 if self.string(address) in ("/", ".") else -errno.ENOENT
        path = self.path(-100, address)
        volume = self.volumes.lookup(path)
        info = volume.stat(path) if volume else self.host_path(path).stat()
        if not stat.S_ISDIR(info.st_mode):
            return -errno.ENOTDIR
        self.change_directory(path)
        return 0

    def fchdir(self, fd, *_):
        if self.sealed_root:
            return -errno.EACCES
        file = self.descriptor(fd)
        if not stat.S_ISDIR(self.file_stat(file).st_mode):
            return -errno.ENOTDIR
        self.change_directory(file.path)
        return 0

    def change_directory(self, path):
        if self.thread.cwd is not None:
            self.thread.cwd = path
        else:
            self.cwd = path

    def access(self, fd, address, mode, *_):
        path = self.path(fd, address)
        endpoint = unix_name_for_path(self, path)
        if endpoint:
            return -errno.EACCES if mode & ~(endpoint.mode >> 6 & 7) else 0
        node = self.proc_node(path)
        if isinstance(node, ProcFDLink):
            flags = self.fd_status_flags(node.file) & 3
            if mode & 2 and flags == os.O_RDONLY or mode & 4 and flags == os.O_WRONLY:
                return -errno.EACCES
            if mode & 1 and not self.file_stat(node.file).st_mode & 0o111:
                return -errno.EACCES
            return 0
        if isinstance(node, MapFile):
            return -errno.EACCES if mode & 1 else 0
        if node is not None:
            return -errno.EROFS if mode & 2 else 0
        volume = self.volumes.lookup(path)
        if volume:
            volume.stat(path)
            with volume.parent(path) as (parent, leaf):
                return 0 if os.access(leaf, mode, dir_fd=parent, follow_symlinks=False) else -errno.EACCES
        if path == "/run/agenticos-profile-frames" and os.getenv("AGENTICOS_PROFILE_DESKTOP") == "1":
            return 0
        if self.graphics and path in GRAPHICS_WORKERS:
            if mode & os.X_OK:
                self.thread.graphics_candidate = self.graphics_transfer
            return 0
        if self.audio.node(path) is not None or self.audio.stat(path):
            return -30 if mode & 2 and path.startswith("/proc/") else 0
        if path == PTS[:-1] or self.terminals.info(path, self):
            return 0
        if self.network.node(path) is not None:
            return -30 if mode & 2 else 0
        return 0 if path in self.devices or os.access(self.host_path(path), mode) else -2

    def audio_node(self, path):
        if path == SPATIAL_CONFIG:
            return self.audio.routes.spatial_snapshot(self.host_entry(path))
        return self.audio.node(path)

    def proc_child(self, path):
        # /proc/self/fd/N/名稱 必須沿用已開啟的目錄。只處理直接子項，避免重新解析宿主路徑。
        if not path.startswith("/proc/self/fd/"):
            return None
        parent, leaf = posixpath.split(path)
        if posixpath.dirname(parent) != "/proc/self/fd":
            return None
        node = self.proc_process_node(parent)
        if not isinstance(node, ProcFDLink) or node.file.host < 0 or not node.file.path.startswith("/"):
            raise OSError(errno.ENOTDIR, "非客體目錄")
        if not stat.S_ISDIR(os.fstat(node.file.host).st_mode):
            raise OSError(errno.ENOTDIR, "非目錄描述符")
        if leaf in ("", ".", ".."):
            raise OSError(errno.EINVAL, "無效的目錄項目")
        return node.file, leaf

    @staticmethod
    def open_flags(flags):
        mapped = (flags & 3) | os.O_CLOEXEC
        for abi, local in ((0x40, os.O_CREAT), (0x80, os.O_EXCL), (0x200, os.O_TRUNC), (0x400, os.O_APPEND),
                           (0x800, os.O_NONBLOCK), (O_DIRECTORY, os.O_DIRECTORY), (O_NOFOLLOW, os.O_NOFOLLOW)):
            if flags & abi:
                mapped |= local
        return mapped

    def openat(self, fd, address, flags, mode, *_):
        if self.sealed_root:
            if flags & (3 | 0x40 | 0x200):
                return -errno.EROFS
            path = self.path(fd, address, metadata=True)
            entries = self.proc_process_node(path)
            if not isinstance(entries, tuple):
                return -errno.EACCES
            return self.new_fd(File(path, -1, entries=entries, cloexec=bool(flags & O_CLOEXEC)))
        path = self.path(fd, address)
        child = self.proc_child(path)
        if child:
            directory, leaf = child
            mapped = self.open_flags(flags) | os.O_NOFOLLOW
            opened = os.open(leaf, mapped | os.O_NONBLOCK, mode & 0o777, dir_fd=directory.host)
            try:
                kind = os.fstat(opened).st_mode
                if not (stat.S_ISREG(kind) or stat.S_ISDIR(kind)):
                    raise OSError(errno.EACCES, "非一般檔案或目錄")
                if not mapped & os.O_NONBLOCK:
                    os.set_blocking(opened, True)
                if mapped & os.O_TRUNC:
                    self.file_views.truncated(opened, 0)
                name = posixpath.join(directory.path, leaf)
                return self.new_fd(File(name, opened, cloexec=bool(flags & O_CLOEXEC), volume=directory.volume))
            except OSError:
                os.close(opened)
                raise
        if unix_name_for_path(self, path, follow=not flags & O_NOFOLLOW):
            return -errno.EEXIST if flags & 0x40 and flags & 0x80 else -errno.ENXIO
        cloexec = bool(flags & O_CLOEXEC)
        if path == PTS[:-1]:
            if flags & 3:
                return -errno.EISDIR
            return self.new_fd(File(path, -1, entries=self.terminals.entries(), cloexec=cloexec))
        if self.terminals.info(path, self):
            if flags & O_DIRECTORY:
                return -errno.ENOTDIR
            return self.terminals.open(self, path, flags)
        if path in self.devices:
            if path == "/dev/urandom":
                if flags & O_DIRECTORY:
                    return -errno.ENOTDIR
                if flags & 3:
                    return -errno.EACCES
            if self.trace:
                print(f"open {path}", file=self.diagnostics)
            return self.new_fd(File(path, -1, device=self.devices[path], cloexec=cloexec))
        if path in VideoDevice.paths:
            if flags & O_DIRECTORY:
                return -errno.ENOTDIR
            decoder = VideoDevice(self.audio.library, path)
            try:
                return self.new_fd(File(path, -1, device=decoder, cloexec=cloexec))
            except OSError:
                decoder.close()
                raise
        if self.audio.stat(path):
            if flags & O_DIRECTORY:
                return -errno.ENOTDIR
            device = self.audio.open(path, flags)
            try:
                return self.new_fd(File(path, device.reader, device=device, cloexec=cloexec))
            except OSError:
                device.close()
                os.close(device.reader)
                raise
        node = self.audio_node(path)
        if isinstance(node, SoundControl) and flags & O_DIRECTORY:
            return -errno.ENOTDIR
        if isinstance(node, SoundControl):
            return self.new_fd(File(path, -1, device=node, cloexec=cloexec))
        if node is None:
            node = self.network.node(path)
        if node is None:
            node = self.proc_node(path)
        if isinstance(node, ProcFDLink):
            if flags & O_NOFOLLOW:
                return -linux_errno(errno.ELOOP)
            file = node.file
            access = self.fd_status_flags(file) & 3
            requested = flags & 3
            if requested != access and access != os.O_RDWR:
                return -errno.EACCES
            if flags & (0x40 | 0x80 | 0x200):  # 經由描述元開啟時不可建立或截短另一個路徑。
                return -errno.EACCES
            if isinstance(file.entries, tuple):
                if requested:
                    return -errno.EISDIR
                return self.new_fd(File(file.path, -1, entries=file.entries, cloexec=cloexec))
            if flags & O_DIRECTORY and not stat.S_ISDIR(self.file_stat(file).st_mode):
                return -errno.ENOTDIR
            if isinstance(file.device, PipeEnd):
                return self.duplicate(node.number, 0, cloexec)
            if file.host < 0 or not file.path.startswith("/"):
                return -errno.ENXIO
            if not (stat.S_ISREG(self.file_stat(file).st_mode) or stat.S_ISDIR(self.file_stat(file).st_mode)):
                return -errno.ENXIO
            path = file.path
            expected = os.fstat(file.host)
            node = None
        else:
            expected = None
        if isinstance(node, MapFile):
            if flags & O_DIRECTORY:
                return -errno.ENOTDIR
            if flags & 3 == 3:
                return -errno.EINVAL
            return self.new_fd(File(path, -1, device=replace(node, access=flags & 3), cloexec=cloexec))
        if node is not None:
            if flags & (3 | 0x40 | 0x200):
                return -30
            if isinstance(node, tuple):
                return self.new_fd(File(path, -1, entries=node, cloexec=cloexec))
            if flags & O_DIRECTORY:
                return -20
            return self.new_fd(File(path, -1, device=node, cloexec=cloexec, mount_generation=self.volumes.generation))
        mapped = self.open_flags(flags)
        volume = self.volumes.lookup(path)
        if volume:
            with volume.parent(path) as (parent, leaf):
                try:
                    kind = os.stat(leaf, dir_fd=parent, follow_symlinks=False).st_mode
                except FileNotFoundError:
                    if not mapped & os.O_CREAT:
                        raise
                else:
                    if stat.S_ISLNK(kind):
                        raise OSError(errno.ELOOP, "volume symlink")
                    if not (stat.S_ISREG(kind) or stat.S_ISDIR(kind)):
                        return -errno.EACCES
                opened = os.open(leaf, mapped | os.O_NOFOLLOW | os.O_NONBLOCK, mode & 0o777, dir_fd=parent)
            kind = os.fstat(opened).st_mode
            if not (stat.S_ISREG(kind) or stat.S_ISDIR(kind)):
                os.close(opened)
                return -errno.EACCES
        else:
            # /dev/null 是固定的虛擬裝置，子程序以 O_NOFOLLOW 開啟時也要使用同一裝置。
            if path == "/dev/null":
                host = "/dev/null"
            elif path != "/" and (mapped & os.O_NOFOLLOW or mapped & os.O_CREAT and mapped & os.O_EXCL):
                host = self.host_entry(path)
            else:
                host = self.host_path(path)
            try:
                opened = os.open(host, mapped, mode & 0o777)
            except OSError as exc:
                # Darwin 的 O_SYMLINK 直接固定連結本身，O_EVTONLY 不提供內容讀寫。
                # 只處理客體要求查詢連結本身的描述元，不改動一般開檔或外部磁碟規則。
                if (exc.errno != errno.ELOOP or sys.platform not in ("darwin", "ios")
                        or flags & (O_PATH | O_NOFOLLOW | O_DIRECTORY) != (O_PATH | O_NOFOLLOW)
                        or mapped & (3 | os.O_CREAT | os.O_TRUNC | os.O_APPEND)):
                    raise
                opened = os.open(host, os.O_CLOEXEC | os.O_NONBLOCK | _O_SYMLINK | _O_EVTONLY)
                try:
                    if not stat.S_ISLNK(os.fstat(opened).st_mode):
                        raise OSError(errno.ESTALE, "目錄項目已更換")
                except OSError:
                    os.close(opened)
                    raise
        try:
            if mapped & os.O_TRUNC:
                self.file_views.truncated(opened, 0)
            if expected and not os.path.samestat(expected, os.fstat(opened)):
                raise OSError(errno.ESTALE, "客體描述元的路徑已更換")
            return self.new_fd(File(path, opened, cloexec=cloexec, volume=volume))
        except OSError:
            os.close(opened)
            raise

    def close(self, fd, *_):
        if fd not in self.files:
            return -errno.EBADF
        self.close_file(self.files.pop(fd))
        return 0

    @staticmethod
    def transferable(file):
        if isinstance(file.device, (PairStream, SeqPacket, PipeEnd, EventCounter)):
            return True
        if file.device is not None or file.host < 0:
            return False
        mode = os.fstat(file.host).st_mode
        return stat.S_ISREG(mode) or (stat.S_ISDIR(mode) and file.volume is None)

    def close_file(self, file, *, queued=False):
        if not queued and self.record_locks.records and file.host >= 0:
            self.record_locks.release(self.internal_pid() if self.thread else self.pid, file.host)
        if file.copies is not None:
            file.copies.pop(id(file), None)
            for process in self.processes.values():
                if process is not self:
                    process.poll_generation += 1
        self.poll_generation += 1
        if isinstance(file.device, (PtyEnd, SeqPacket, UnixStream, PairStream)):
            file.device.release(self)
        elif isinstance(file.device, PipeEnd):
            file.device.references[file.device.access] -= 1
            if not file.device.references[file.device.access]:
                # 另一程序可能只監看 POLLHUP，Darwin 對空事件遮罩不保證喚醒。
                for process in self.processes.values():
                    if process is not self:
                        process.poll_generation += 1
        if isinstance(file.device, (VenusSocket, PcmStream, VideoDevice)) or file.path == "graphics-client":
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

    def epoll_create1(self, flags, *_):
        if flags & ~O_CLOEXEC:
            return -errno.EINVAL
        return self.new_fd(File("anon_inode:[eventpoll]", -1, device=EventPoll(), cloexec=bool(flags)))

    def epoll_ctl(self, epfd, op, fd, pointer, *_):
        poll = self.descriptor(epfd).device
        file = self.descriptor(fd)
        if not isinstance(poll, EventPoll) or poll is file.device or op not in (1, 2, 3):
            return -errno.EINVAL
        if not isinstance(file.device, (SocketState, PipeEnd, SeqPacket, EventCounter, PtyEnd, RouteSocket)):
            return -errno.EPERM
        result = poll.control(op, fd, file, None if op == 2 else self.get(pointer, "<I4xQ"))
        if not result:
            for process in self.processes.values():
                process.poll_generation += 1
        return result

    def epoll_pwait(self, epfd, array, maximum, timeout, mask, size, *_):
        poll = self.descriptor(epfd).device
        if not isinstance(poll, EventPoll) or not 0 < maximum <= 0x7fffffff // 16:
            return -errno.EINVAL
        if mask:
            if size != 8:
                return -errno.EINVAL
            if self.get(mask, "<Q")[0] != self.thread.signal_mask:
                return -95  # Linux EOPNOTSUPP
        timeout = signed(timeout, 32)
        wait = EventWait(poll, array, maximum, self)
        ready = self.poll_ready(wait, timeout == 0)
        if not ready and timeout:
            self.thread.poll = wait
            self.thread.runnable_at = float("inf") if timeout < 0 else time.monotonic() + timeout / 1000
            self.uc.emu_stop()
        return ready

    def eventfd2(self, initial, flags, *_):
        if flags & ~(1 | O_CLOEXEC | O_NONBLOCK):
            return -errno.EINVAL
        counter = EventCounter(initial & 0xffffffff, bool(flags & 1), bool(flags & O_NONBLOCK))
        return self.new_fd(File("anon_inode:[eventfd]", -1, device=counter, cloexec=bool(flags & O_CLOEXEC)))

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
        references = [1, 1]  # 讀端與寫端共用，計入 dup 和 fork 持有的描述符。
        reader = self.new_fd(File("pipe", read_end, device=PipeEnd(os.O_RDONLY, nonblocking, references), cloexec=cloexec))
        writer = self.new_fd(File("pipe", write_end, device=PipeEnd(os.O_WRONLY, nonblocking, references),
                                  cloexec=cloexec, proc_inode=self.files[reader].proc_inode))
        try:
            self.put(output, "<ii", reader, writer)
        except (UcError, OSError):
            self.close(reader)
            self.close(writer)
            raise
        return 0

    def fcntl(self, fd, operation, value, *_):
        file = self.descriptor(fd)
        if operation in (5, 6):
            return self.record_locks.control(self, file, operation, value)
        if operation in (0, 1030):
            if value >= 1024:
                return -errno.EINVAL
            return self.duplicate(fd, value, operation == 1030)
        if operation == 1:
            return int(file.cloexec)
        if operation == 2:
            file.cloexec = bool(value & 1)
            return 0
        if operation == 3:
            return self.fd_status_flags(file)
        if operation == 4:
            if isinstance(file.device, (GraphicsSocket, SocketState, SeqPacket, PipeEnd, PtyEnd, EventCounter)):
                file.device.nonblocking = bool(value & O_NONBLOCK)
            elif isinstance(file.device, PcmStream):
                file.device.flags = (file.device.flags & 3) | (value & O_NONBLOCK)
            return 0
        return -22

    def aquarium_frame(self, argument):
        if self.pid != LEADER_PID:
            return -errno.EPERM
        if not self.graphics_callbacks or len(self.graphics_callbacks) <= 10:
            return -errno.ENOTSUP
        scene, ms, initialize, pixels, depth, rgb, compressed, fish = self.get(argument, "<8Q")
        if scene not in (1, 2) or initialize > 1 or (scene == 2 and not 0 < compressed <= 4*1024*1024):
            return -errno.EINVAL
        draw = self.graphics_callbacks[10]
        size = 1280 * 720
        outputs = [(pixels, size * 8)]
        if scene == 2:
            outputs.append((depth, size * 2))
        with borrow_guest_buffers(self.uc, outputs, size * 8, UC_PROT_READ | UC_PROT_WRITE) as buffers:
            if not buffers:
                return -errno.EFAULT
            if scene == 1:
                ok = draw(scene, ms, initialize, buffers[0], bytearray(), b"", b"")
            else:
                textures = [(rgb, compressed), (fish, 768 * 512 * 3)]
                with borrow_guest_buffers(self.uc, textures, compressed + 768 * 512 * 3, UC_PROT_READ) as inputs:
                    if not inputs:
                        return -errno.EFAULT
                    ok = draw(scene, ms, initialize, *buffers, *inputs)
        return 0 if ok else -errno.ENOTSUP

    def ioctl(self, fd, operation, argument, *_):
        file = self.descriptor(fd)
        operation &= 0xffffffff
        if isinstance(file.device, VideoDevice):
            if operation != VideoDevice.operation:
                return -errno.ENOTTY
            return file.device.process(self, argument, borrow_guest_buffers, UC_PROT_READ, UC_PROT_WRITE)
        if isinstance(file.device, SeqPacket):
            if operation == 0x541b:  # FIONREAD
                size = len(file.device.records[0][0]) if file.device.records else 0
                self.put(argument, "<i", size)
                return 0
            if operation == FIONBIO:
                file.device.nonblocking = bool(self.get(argument, "<i")[0])
                return 0
        if file.device is self.framebuffer:
            if operation == 0x404046E7:  # _IOW('F', 0xe7, uint64_t[8])
                return self.aquarium_frame(argument)
            if operation == 0x404C46E6:  # _IOW('F', 0xe6, struct BootFrameRequest)
                if self.pid != LEADER_PID:
                    return -errno.EPERM
                surface = self.framebuffer.active
                if (surface.memory is not None or not surface.present or self.frame_snapshot_pending
                        or self.framebuffer.pending is not None):
                    return -errno.ENOTSUP
                request = bytes(self.uc.mem_read(argument, 76))
                return 0 if surface.present(request) else -errno.ENOTSUP
            if operation == self.framebuffer.pending_info:
                if self.pid != LEADER_PID:
                    return -errno.EPERM
                if not self.display_resize_supported:
                    self.display_resize_supported = True
                    self.display_message(0x80, "")
                pending = self.framebuffer.pending
                extent = (pending.width, pending.height) if pending else (0, 0)
                self.put(argument, "<II", *extent)
                return 0
            if operation == self.framebuffer.finish_mode:
                if self.pid != LEADER_PID or self.framebuffer.pending is None:
                    return -errno.EINVAL
                apply, = self.get(argument, "<I")
                try:
                    self.framebuffer.finish(bool(apply))
                except OSError:
                    self.framebuffer.finish(False)
                    apply = 0
                if apply:
                    self.events.width, self.events.height = self.framebuffer.width, self.framebuffer.height
                    self.events.pointer(*self.pointer_position(), self.events.down)
                    self.desktop_input.generation += 1
                self.display_message(0x81, "applied" if apply else "rejected")
                return 0 if apply else -errno.EINVAL
        if file.device is self.framebuffer and operation in (self.framebuffer.shared_present, self.framebuffer.fifo_present):
            # ioctl 進入時複製畫格描述。等待佇列後仍須重新驗證目前的顯示模式及記憶體映射。
            request = self.get(argument, "<QIIII")
            return self.present_shared_frame(fd, file, request, operation == self.framebuffer.fifo_present)
        if file.device is self.framebuffer and operation == self.framebuffer.pan_display:
            overlap = (self.overlap_frame_snapshot and not self.frame_snapshot_pending
                       and self.thread.tid != self.pid)
            completion = self.framebuffer.flip(overlap)
            if completion is not None:
                self.thread.frame_completion = completion
                self.frame_snapshot_pending = True
                self.uc.emu_stop()
            return 0
        if isinstance(file.device, SocketState) and operation == FIONBIO:
            value, = self.get(argument, "<i")
            file.device.nonblocking = bool(value)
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

    def present_shared_frame(self, fd, file, request, fifo, deadline=None):
        address, width, height, stride, reserved = request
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
            # 直接查核目前映射的範圍及讀取權限，可避免每次翻頁都列舉整個行程。
            view = ram_view(self.uc._uch, address, size, UC_PROT_READ) if ram_view is not None else None
            if view:
                if view != backing.address + offset:
                    return -errno.EFAULT
            elif not self.mapped_with_permission(address, stop, UC_PROT_READ):
                return -errno.EFAULT
            page = offset & -HOST_PAGE_SIZE
            length = (offset - page + size + HOST_PAGE_SIZE - 1) & -HOST_PAGE_SIZE
            result = self.framebuffer.flip_shared(backing.address + page, length, offset - page, stride, fifo,
                                                  backing.metal_import)
            if result < 0:
                raise OSError(-result, "Venus fbdev")
            if fifo and result > 0:
                now = time.monotonic()
                if deadline is None:
                    deadline = now + 1
                if now >= deadline:
                    raise OSError(errno.ETIMEDOUT, "Venus fbdev")
                raise SocketWait(fd, file, select.POLLIN,
                                 lambda: self.present_shared_frame(fd, file, request, fifo, deadline),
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
        file = self.descriptor(fd)
        if file.path in MOUNT_TABLES and whence == os.SEEK_SET and offset == 0:
            file.device = self.volumes.table(file.path)
            file.offset = 0
            return 0
        if isinstance(file.entries, tuple) or isinstance(file.device, (bytes, MapFile)):
            if whence == os.SEEK_SET and signed(offset) >= 0:
                file.offset = offset
                return offset
            return -errno.EINVAL
        return 0 if isinstance(file.device, EventCounter) else os.lseek(file.host, signed(offset), whence)

    def read_data(self, file, count):
        if file.device is os.urandom:
            return os.urandom(min(count, 256 * 1024))
        if isinstance(file.device, MapFile):
            if file.device.access == os.O_WRONLY:
                raise OSError(errno.EBADF, "身分對應檔案僅供寫入")
            data = file.device.namespace.content(file.device.name)[file.offset:file.offset + count]
            file.offset += len(data)
            return data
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
        if file.desktop_stdin:
            return self.desktop_input.read(count, self.events)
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
                count = transfer(host, buffers) if offset is None else transfer(host, buffers, offset)
                return self.file_views.written(host, buffers, count, offset) if write else count
        return None

    def read(self, fd, pointer, count, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, SeqPacket) and not count:
            return 0
        if isinstance(file.device, EventCounter):
            return file.device.read(self, fd, file, [(pointer, count)])
        if isinstance(file.device, (SocketState, RouteSocket, SeqPacket)):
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
        if isinstance(file.device, MapFile):
            if count >= PAGE:
                return -errno.EINVAL
            result = file.device.write(self.user_ns, file.offset, bytes(self.uc.mem_read(pointer, count)))
            if result > 0:
                file.offset += result
            return result
        if isinstance(file.device, EventCounter):
            if count != 8:
                return -errno.EINVAL
            amount, = self.get(pointer, "<Q")
            return file.device.write(self, fd, file, amount)
        if isinstance(file.device, (SocketState, RouteSocket, SeqPacket)):
            return self.network.send(fd, pointer, count)
        count = min(count, MAX_FILE_IO)
        if file.host >= 0 and file.device is None and count >= DIRECT_IO_MIN:
            transferred = self.direct_file_io(file.host, ((pointer, count),), count, write=True)
            if transferred is not None:
                return transferred
        data = self.uc.mem_read(pointer, count)
        if isinstance(file.device, VenusSocket):
            return file.device.write(data)
        if file.desktop_stdout:
            return os.write(self.wire, data)
        if file.host < 0 and file.path == "/dev/stderr":
            return os.write(self.diagnostics.fileno(), data)
        try:
            if isinstance(file.device, PtyEnd):
                return file.device.write(self, bytes(data))
            count = os.write(file.host, data)
            return self.file_views.written(file.host, (data,), count) if file.device is None else count
        except BlockingIOError:
            if not isinstance(file.device, (PipeEnd, PtyEnd)) or file.device.nonblocking:
                raise
            events = select.POLLIN if isinstance(file.device, PtyEnd) else select.POLLOUT
            raise SocketWait(fd, file, events, lambda: self.write(fd, pointer, count))

    def readv(self, fd, vector, count, *_):
        file = self.descriptor(fd)
        if isinstance(file.device, EventCounter):
            if count > 1024:
                return -errno.EINVAL
            layout = self.uc.mem_read(vector, count * 16) if count else b""
            return file.device.read(self, fd, file, list(struct.iter_unpack("<QQ", layout)))
        return self.vector_io(self.read, fd, vector, count)

    def writev(self, fd, vector, count, *_):
        return self.vector_io(self.write, fd, vector, count, write=True)

    def vector_io(self, fn, fd, vector, count, *, write=False):
        if count > 1024:
            return -22
        file = self.descriptor(fd)
        if isinstance(file.device, SeqPacket):
            layout = self.uc.mem_read(vector, count*16) if count else b""
            vectors = list(struct.iter_unpack("<QQ", layout))
            if not any(n for _, n in vectors):
                return 0
            retry = lambda: self.vector_io(fn, fd, vector, count, write=write)
            if write:
                return file.device.send(self.network, fd, vectors, 0, retry)
            return file.device.receive(self.network, fd, vectors, 0, retry)
        if ram_view is not None and count > 1:
            file = self.descriptor(fd)
            if file.host >= 0 and file.device is None:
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
                wait.resume = lambda: self.vector_io(fn, fd, vector, count, write=write)
                raise
            except OSError:
                if total:
                    break
                raise
            if actual < 0:
                return total or actual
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
        written = os.pwrite(file.host, data, offset)
        return self.file_views.written(file.host, (data,), written, offset)

    def sync(self, fd, *_):
        os.fsync(self.descriptor(fd).host)
        return 0

    def mkdirat(self, fd, address, mode, *_):
        path = self.path(fd, address)
        volume = self.volumes.lookup(path)
        if volume:
            with volume.parent(path) as (parent, leaf):
                os.mkdir(leaf, mode & 0o777, dir_fd=parent)
        else:
            if path == "/":
                return -errno.EEXIST
            self.host_entry(path).mkdir(mode=mode & 0o777)
        return 0

    def unix_chmodat(self, fd, name, mode, *_):
        node = unix_name_for_path(self, self.path(fd, name))
        if node is None:
            return -38
        node.mode = mode & 0o777
        return 0

    def unlinkat(self, fd, address, flags, *_):
        target = self.path(fd, address)
        child = self.proc_child(target)
        if child:
            directory, leaf = child
            (os.rmdir if flags & 0x200 else os.unlink)(leaf, dir_fd=directory.host)
            return 0
        node = unix_name_for_path(self, target, follow=False)
        if node:
            if flags:
                return -errno.ENOTDIR
            del self.unix_names[node.key]
            return 0
        volume = self.volumes.lookup(target)
        if volume:
            with volume.parent(target) as (parent, leaf):
                if leaf == ".":
                    return -errno.EBUSY
                (os.rmdir if flags & 0x200 else os.unlink)(leaf, dir_fd=parent)
            return 0
        path = self.host_entry(target)
        path.rmdir() if flags & 0x200 else path.unlink()
        return 0

    def symlinkat(self, source, fd, name, *_):
        target = self.string(source)
        path = self.path(fd, name)
        if not target:
            return -errno.ENOENT
        if ".." in target.split("/") or self.volumes.lookup(path):
            return -errno.EACCES
        if path.split("/")[1] in ("proc", "sys", "dev"):
            return -errno.EROFS
        entry = self.host_entry(path)
        if target.startswith("/"):
            # 與解包時相同，絕對路徑由客體根目錄起算。雙斜線保留 readlink 的絕對語意。
            if self.volumes.lookup(target):
                return -errno.EACCES
            target = os.path.relpath(self.root, entry.parent) + "/" + target
        if not (entry.parent / target).resolve().is_relative_to(self.root):
            return -errno.EACCES
        os.symlink(target, entry)
        return 0

    def linkat(self, oldfd, oldname, newfd, newname, flags, *_):
        if flags & ~0x400:  # AT_SYMLINK_FOLLOW
            return -errno.EINVAL
        old = self.path(oldfd, oldname)
        new = self.path(newfd, newname)
        src, dst = self.proc_child(old), self.proc_child(new)
        if src or dst:
            if not src or not dst or src[0].volume is not dst[0].volume:
                return -errno.EXDEV
            if flags or not stat.S_ISREG(os.stat(src[1], dir_fd=src[0].host, follow_symlinks=False).st_mode):
                return -errno.EPERM
            os.link(src[1], dst[1], src_dir_fd=src[0].host, dst_dir_fd=dst[0].host, follow_symlinks=False)
            return 0
        if self.volumes.lookup(old) or self.volumes.lookup(new):
            return -errno.EXDEV
        if old == "/" or new == "/":
            return -errno.EPERM
        # 新名稱若已存在，保留 linkat 的 EEXIST 語意，包括懸空符號連結。
        source = self.host_path(old) if flags else self.host_path(posixpath.dirname(old)) / posixpath.basename(old)
        target = self.host_path(posixpath.dirname(new)) / posixpath.basename(new)
        os.link(source, target, follow_symlinks=False)
        return 0

    def renameat(self, oldfd, oldname, newfd, newname, *_):
        return self.renameat2(oldfd, oldname, newfd, newname, 0)

    def renameat2(self, oldfd, oldname, newfd, newname, flags, *_):
        flags &= 0xffffffff
        if flags not in (0, 1):
            return -errno.EINVAL
        old, new = self.path(oldfd, oldname), self.path(newfd, newname)
        src, dst = self.proc_child(old), self.proc_child(new)
        if src or dst:
            if not src or not dst or src[0].volume is not dst[0].volume:
                return -errno.EXDEV
            rename_entry(src[1], dst[1], flags, src[0].host, dst[0].host)
            return 0
        volume = self.volumes.lookup(old)
        if volume is not self.volumes.lookup(new):
            return -errno.EXDEV
        if volume:
            with volume.parent(old) as (a, source), volume.parent(new) as (b, target):
                if source == "." or target == ".":
                    return -errno.EBUSY
                rename_entry(source, target, flags, a, b)
        else:
            rename_entry(self.host_entry(old), self.host_entry(new), flags)
        return 0

    def getdents(self, fd, destination, capacity, *_):
        file = self.descriptor(fd)
        if self.sealed_root and (file.host >= 0 or file.path not in ("/proc/self/fd", "/proc/self/task")):
            return -errno.EACCES
        if file.host < 0 and file.path == "/proc":
            # fork 繼承的目錄描述元也必須以目前讀取端重新列舉。
            file.entries = self.proc_process_node("/proc")
        if file.entries is None:
            with os.scandir(file.host if file.volume else self.host_path(file.path)) as entries:
                file.entries = [(entry.name, entry.stat(follow_symlinks=False).st_mode, entry.inode()) for entry in entries]
            if self.unix_names and not file.volume:
                directory = str(self.host_path(file.path).relative_to(self.root))
                for key, node in self.unix_names.items():
                    if isinstance(key, str) and (posixpath.dirname(key) or ".") == directory:
                        file.entries.append((posixpath.basename(key), stat.S_IFSOCK | node.mode, node.inode))
            if file.path == "/media":
                file.entries.extend((posixpath.basename(p), stat.S_IFDIR, v.id) for p, v in self.volumes.by_path.items())
            file.entries.extend((name.rsplit("/", 1)[1], stat.S_IFCHR, 0x8000 + n)
                                for n, name in enumerate(self.devices) if posixpath.dirname(name) == file.path)
        result = bytearray()
        if file.host < 0 and file.path.startswith("/proc/") and file.path.rsplit("/", 1)[-1] in ("fd", "fdinfo"):
            # 以描述元號碼作為目錄游標，處理兩次 getdents 之間關閉或複製描述元。
            rows = ((int(row[0]) + 1, row) for row in self.proc_node(file.path) if int(row[0]) >= file.offset)
        else:
            rows = ((i + 1, file.entries[i]) for i in range(file.offset, len(file.entries)))
        for position, (name, mode, inode) in rows:
            name = os.fsencode(name) + b"\0"
            size = (19 + len(name) + 7) & -8
            if len(result) + size > capacity:
                if not result:
                    return -errno.EINVAL
                break
            file.offset = position
            result.extend(struct.pack("<QQHB", inode, file.offset, size, stat.S_IFMT(mode) >> 12))
            result.extend(name.ljust(size - 19, b"\0"))
        if result:
            self.uc.mem_write(destination, bytes(result))
        return len(result)

    def xattr_target(self, address, name=None):
        # 只接受目前程序的 /proc/self/fd 連結。絕不將客體提供的數字直接當作宿主描述符。
        path = self.path(-100, address)
        node = self.proc_process_node(path) if path.startswith("/proc/self/fd/") else None
        if not isinstance(node, ProcFDLink) or node.file.host < 0 or not node.file.path.startswith("/"):
            raise OSError(errno.ENOTSUP, "須使用客體已開啟的檔案")
        fd = node.file.host
        mode = os.fstat(fd).st_mode
        if not (stat.S_ISREG(mode) or stat.S_ISDIR(mode)):
            raise OSError(errno.ENOTSUP, "不支援的檔案類型")
        if name is None:
            return fd
        key = os.fsencode(self.string(name, 256))
        if not key.startswith(guest_xattrs.PREFIX) or key == guest_xattrs.PREFIX:
            raise OSError(errno.ENOTSUP, "只支援 user.*")
        return fd, key

    def xattr_result(self, data, address, size):
        if isinstance(data, int):
            return data
        if size and data:
            if len(data) > size:
                return -errno.ERANGE
            if not self.mapped_with_permission(address, address + len(data), 2):
                return -errno.EFAULT
            self.uc.mem_write(address, data)
        return len(data)

    def listxattr(self, path, address, size, *_):
        return self.xattr_result(guest_xattrs.names(self.xattr_target(path)), address, size)

    def getxattr(self, path, name, address, size, *_):
        fd, key = self.xattr_target(path, name)
        return self.xattr_result(guest_xattrs.read(fd, key, size), address, size)

    def setxattr(self, path, name, address, size, flags, *_):
        if flags not in (0, 1, 2):
            return -errno.EINVAL
        if size > guest_xattrs.LIMIT:
            return -errno.E2BIG
        fd, key = self.xattr_target(path, name)
        if size and not self.mapped_with_permission(address, address + size, 1):
            return -errno.EFAULT
        guest_xattrs.write(fd, key, bytes(self.uc.mem_read(address, size)) if size else b"", flags)
        return 0

    def removexattr(self, path, name, *_):
        guest_xattrs.remove(*self.xattr_target(path, name))
        return 0

    def path_stat(self, fd, name, flags):
        if flags & 0x1000 and not self.string(name):
            return self.file_stat(self.descriptor(fd))
        path = self.path(fd, name, metadata=True)
        if not self.sealed_root and (child := self.proc_child(path)):
            directory, leaf = child
            info = os.stat(leaf, dir_fd=directory.host, follow_symlinks=False)
            if stat.S_ISLNK(info.st_mode) and not flags & 0x100:
                raise OSError(errno.ELOOP, "目錄項目是符號連結")
            return info
        if self.sealed_root:
            node = self.proc_process_node(path)
            if isinstance(node, ProcFDLink):
                return self.file_stat(node.file)
            if isinstance(node, tuple):
                return self.file_stat(File(path, -1, entries=node))
            raise OSError(errno.ENOENT, "無此客體描述元")
        volume = self.volumes.lookup(path)
        if volume:
            return volume.stat(path, follow=not flags & 0x100)
        terminal = self.terminals.info(path, self)
        if terminal is not None:
            return terminal
        if path == PTS[:-1]:
            return self.file_stat(File(path, -1, entries=self.terminals.entries()))
        node = self.audio_node(path)
        sound_info = self.audio.stat(path)
        if sound_info is not None:
            return sound_info
        if isinstance(node, SoundControl):
            return node.info
        if node is None:
            node = self.network.node(path)
        if node is None:
            node = self.proc_node(path)
        if isinstance(node, ProcFDLink):
            if flags & 0x100:
                return os.stat_result((stat.S_IFLNK | 0o700, node.file.proc_inode, 0, 1, 1000, 1000,
                                       len(os.fsencode(node.target())), 0, 0, 0))
            return self.file_stat(node.file)
        if isinstance(node, (UserNamespace, PidNamespace)) and flags & 0x100:
            return os.stat_result((stat.S_IFLNK | 0o777, node.inode, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if isinstance(node, (bytes, MapFile, UserNamespace, PidNamespace)):
            return self.file_stat(File(path, -1, device=node))
        if isinstance(node, tuple):
            return self.file_stat(File(path, -1, entries=node))
        if path in self.devices:
            return self.file_stat(File(path, -1, device=self.devices[path]))
        endpoint = unix_name_for_path(self, path, follow=not flags & 0x100)
        if endpoint:
            return os.stat_result((stat.S_IFSOCK | endpoint.mode, endpoint.inode, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if flags & 0x100 and path != "/":
            return self.host_entry(path).lstat()
        return self.host_path(path).stat()

    def file_stat(self, file):
        if isinstance(file.device, (UserNamespace, PidNamespace)):
            return os.stat_result((stat.S_IFREG | 0o444, file.device.inode, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if isinstance(file.device, MapFile):
            return os.stat_result((stat.S_IFREG | 0o644, file.proc_inode, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if isinstance(file.device, (EventCounter, EventPoll)):
            return os.stat_result((0o600, 0x9001, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if isinstance(file.device, (SoundControl, PcmStream, PtyEnd)):
            return file.device.info
        if isinstance(file.device, SocketState):
            return os.stat_result((stat.S_IFSOCK | 0o600, file.proc_inode, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if file.host >= 0:
            return os.fstat(file.host)
        if isinstance(file.device, SpatialSnapshot):
            return os.stat_result((stat.S_IFREG | 0o444, 0x9002, 0, 1, 0, 0, len(file.device), 0, 0, 0))
        if isinstance(file.device, bytes):
            return os.stat_result((stat.S_IFREG | 0o444, 0x9000, 0, 1, 1000, 1000, len(file.device), 0, 0, 0))
        if isinstance(file.entries, tuple):
            entries = file.entries
            if file.path.startswith("/proc/") and file.path.endswith("/task"):
                entries = self.proc_process_node(file.path) or ()
            links = 2 + sum(kind == stat.S_IFDIR for _, kind, _ in entries)
            return os.stat_result((stat.S_IFDIR | 0o555, 0x9000, 0, links, 1000, 1000, 0, 0, 0, 0))
        if isinstance(file.device, SeqPacket):
            return os.stat_result((stat.S_IFSOCK | 0o600, file.proc_inode, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if isinstance(file.device, (RouteSocket, InterfaceSocket)):
            return os.stat_result((stat.S_IFSOCK | 0o600, 0x9000, 0, 1, 1000, 1000, 0, 0, 0, 0))
        if file.device is os.urandom:
            return os.stat_result((stat.S_IFCHR | 0o444, 0x8003, 0, 1, 1000, 1000, 0, 0, 0, 0))
        inode = list(self.devices).index(file.path) + 0x8000 if file.path in self.devices else 0x8004
        return os.stat_result((stat.S_IFCHR | 0o660, inode, 0, 1, 1000, 1000, 0, 0, 0, 0))

    def stat_owner(self, info):
        # 客體只使用一個帳號，宿主帳號擁有的檔案必須對應至同一個 Linux 身分。
        return (self.getuid() if info.st_uid in (1000, os.geteuid()) else OVERFLOW if self.user_ns.depth else info.st_uid,
                self.getgid() if info.st_gid in (1000, os.getegid()) else OVERFLOW if self.user_ns.depth else info.st_gid)

    @staticmethod
    def stat_time(info, name):
        nanoseconds = getattr(info, name + "_ns", None)
        return divmod(nanoseconds, 1_000_000_000) if nanoseconds is not None else (int(getattr(info, name)), 0)

    def stat_result(self, info, destination):
        writable = bytearray(128)
        uid, gid = self.stat_owner(info)
        struct.pack_into("<QQIIIIQQqiIqqQqQqQ", writable, 0, info.st_dev & 0xffffffff,
                         info.st_ino & 0xffffffffffffffff, info.st_mode,
                         info.st_nlink, uid, gid, (getattr(info, "st_rdev", 0) or 0) & 0xffffffff, 0,
                         info.st_size, PAGE, 0, getattr(info, "st_blocks", 0) or 0,
                         *self.stat_time(info, "st_atime"), *self.stat_time(info, "st_mtime"),
                         *self.stat_time(info, "st_ctime"))
        self.uc.mem_write(destination, bytes(writable))
        return 0

    def statat(self, fd, name, destination, flags, *_):
        return self.stat_result(self.path_stat(fd, name, flags), destination)

    def readlinkat(self, fd, name, destination, count, *_):
        if count == 0:
            return -errno.EINVAL
        path = self.path(fd, name)
        volume = self.volumes.lookup(path)
        if volume:
            with volume.parent(path) as (parent, leaf):
                target = os.fsencode(os.readlink(leaf, dir_fd=parent))
        elif path.startswith("/proc/") and path.endswith(("/ns/user", "/ns/pid")):
            node = self.proc_node(path)
            if not isinstance(node, (UserNamespace, PidNamespace)):
                return -errno.ENOENT
            target = f"{posixpath.basename(path)}:[{node.inode}]".encode()
        elif path.startswith("/proc/") and "/fd/" in path:
            node = self.proc_node(path)
            if not isinstance(node, ProcFDLink):
                return -errno.ENOENT
            target = os.fsencode(node.target())
        elif path.startswith("/proc/") and path.endswith("/exe") and path.count("/") == 3:
            process = self.proc_process(path.split("/")[2])
            if process is None or process.status is not None or not process.executable_path:
                return -errno.ENOENT
            target = os.fsencode(process.executable_path)
        elif path == "/proc/asound/AgenticOS" and self.audio.node(CONTROL) is not None:
            target = b"card0"
        else:
            parent, leaf = posixpath.split(path)
            directory = self.host_path(parent)
            link = os.readlink(directory / leaf)
            prefix = os.path.relpath(self.root, directory) + "/"
            if link.startswith(prefix + "/"):
                link = link[len(prefix):]
            target = os.fsencode(link)
        target = target[:count]
        if target:
            self.uc.mem_write(destination, target)
        return len(target)

    def fstat(self, fd, destination, *_):
        return self.stat_result(self.file_stat(self.descriptor(fd)), destination)

    def statx(self, fd, name, flags, mask, output, *_):
        info = self.path_stat(fd, name, flags)
        result = bytearray(256)
        uid, gid = self.stat_owner(info)
        available = STATX_BASIC_STATS
        # Linux statx 的建立時間位於 0x50。一般查詢與沒有建立時間的虛擬節點保留原遮罩。
        if mask & STATX_BTIME:
            birth_ns = getattr(info, "st_birthtime_ns", None)
            if birth_ns is None:
                birth = getattr(info, "st_birthtime", None)
                if birth is not None:
                    # 舊版 Python 只有浮點秒，先分離整秒以減少轉換誤差。
                    seconds = int(birth)
                    birth_ns = seconds * 1_000_000_000 + round((birth - seconds) * 1_000_000_000)
            if birth_ns is not None:
                struct.pack_into("<qI", result, 80, *divmod(birth_ns, 1_000_000_000))
                available |= STATX_BTIME
        struct.pack_into("<IIQIIIHHQQQ", result, 0, available, PAGE, 0, info.st_nlink, uid,
                         gid, info.st_mode, 0, info.st_ino, info.st_size, getattr(info, "st_blocks", 0) or 0)
        for position, name in ((64, "st_atime"), (96, "st_ctime"), (112, "st_mtime")):
            struct.pack_into("<qI", result, position, *self.stat_time(info, name))
        self.uc.mem_write(output, bytes(result))
        return 0

    def brk(self, address, *_):
        if not self.break_base <= address <= self.break_base + 128 * 1024 * 1024:
            return self.break_end
        end, old = page_up(address), page_up(self.break_end)
        if end > old:
            if self.exceeds_data_limit(old, end):
                return self.break_end
            if any(lo < end and old < hi for lo, hi in self.reservations):
                return self.break_end
            self.uc.mem_map(old, end - old, 3)
        elif end < old:
            self.uc.mem_unmap(end, old - end)
        self.break_end = address
        return address

    def map_private_file(self, host, length, offset, *, font=None):
        # 大型檔案保留已解除連結的快照，原檔被截短也不影響尚未讀取的頁面。
        if length >= 1 << 20 and not offset % host_mmap.ALLOCATIONGRANULARITY:
            info = os.fstat(host)
            size = min(length, info.st_size - offset)
            if info.st_nlink and size > 0 and length - size < PAGE and stat.S_ISREG(info.st_mode):
                snapshot = snapshot_file(self.profile, host, info, offset + length)
                if snapshot is not None:
                    with snapshot:
                        image = FileSnapshot(snapshot, length, offset)
                        mapping = image.mapping()
                        if mapping is not None:
                            if font:
                                # 原生字型引擎只可讀取驗證過的快照，不可指向客體能重新映射的頁面。
                                mirror = image.mapping()
                                data = memoryview(mirror)[:size] if mirror is not None else mapping[:size]
                                self.native_memory.register_font(*font, data)
                            return mapping, size
        # 無法製作快照時使用匿名頁。
        memory = host_mmap.mmap(-1, length, flags=host_mmap.MAP_PRIVATE,
                                prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
        try:
            with memoryview(memory) as output:
                if hasattr(os, "preadv"):
                    size = os.preadv(host, (output,), offset)
                else:
                    data = os.pread(host, length, offset)
                    size = len(data)
                    output[:size] = data
            if font:
                self.native_memory.register_font(*font, memory[:size])
        except BaseException:
            memory.close()
            raise
        return memory, size

    def mapped_ranges(self, regions=None):
        if regions is None:
            regions = memory_regions(self.uc)
        return sorted([(lo, hi + 1) for lo, hi, _ in regions] + self.reservations)

    @staticmethod
    def add_range(ranges, start, stop):
        merged = []
        for lo, hi in sorted([*ranges, (start, stop)]):
            if merged and lo <= merged[-1][1]:
                merged[-1] = (merged[-1][0], max(hi, merged[-1][1]))
            else:
                merged.append((lo, hi))
        return merged

    @staticmethod
    def remove_range(ranges, start, stop):
        return [(a, b) for lo, hi in ranges
                for a, b in ((lo, min(start, hi)), (max(stop, lo), hi)) if a < b]

    @staticmethod
    def overlap_bytes(ranges, start, stop):
        # 半開區間依起點排序且互不重疊。從起點小於 stop 的最後一段往回找。
        if not ranges or start >= stop:
            return 0
        index = bisect_left(ranges, (stop,))
        total = 0
        while index:
            index -= 1
            lo, hi = ranges[index]
            if hi <= start:
                break
            total += min(hi, stop) - max(lo, start)
        return total

    def covers_range(self, start, stop, regions=None):
        for lo, hi in self.mapped_ranges(regions):
            if hi <= start:
                continue
            if lo > start:
                return False
            start = hi
            if start >= stop:
                return True
        return False

    def mmap(self, address, length, protection, flags, fd, offset):
        private = (flags & 0x23) == 0x22
        reserve = protection == 0 and private
        max_length = (1 << 48) - PAGE if reserve else 256 * 1024 * 1024
        if not 0 < length <= max_length:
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
        # 僅對已解除連結的客體共享記憶體直接映射，外部檔案仍保留截短保護。
        region = None
        if (file and file.host >= 0 and file.device is None and file.volume is None
                and file.path.startswith("/dev/shm/") and flags & 3 == 1):
            info = os.fstat(file.host)
            if stat.S_ISREG(info.st_mode) and not info.st_nlink and offset + requested <= info.st_size:
                access = self.fd_status_flags(file) & os.O_ACCMODE
                if access == os.O_WRONLY or (access == os.O_RDONLY and protection & UC_PROT_WRITE):
                    return -errno.EACCES
                key = (info.st_dev, info.st_ino)
                region = self.shared_files.get(key)
                if region is None and access == os.O_RDWR and info.st_size <= max_length:
                    # 維持單一 Darwin 映射，所有程序以各自的客體權限存取同一組實體頁面。
                    region = map_unlinked_shared_file(file.host, info.st_size)
                    self.shared_files[key] = region
                if region is not None and offset + requested > len(region):
                    return -errno.EINVAL
        overlaps = []
        regions = memory_regions(self.uc)
        occupied = self.mapped_ranges(regions)
        if fixed:
            overlaps = [(lo, hi) for lo, hi in occupied if lo < address + length and hi > address]
            if overlaps and flags & 0x100000:
                return -errno.EEXIST
        else:
            hint = address & -PAGE
            if not (PAGE <= hint and hint + length <= 1 << 48 and
                    all(hi <= hint or hint + length <= lo for lo, hi in occupied)):
                hint = self.next_address
            address = hint
            for lo, hi in occupied:
                if address + length <= lo:
                    break
                if address < hi:
                    address = hi
            if address + length > 1 << 48:
                return -errno.ENOMEM
        if flags & 3 == 2 and protection & 6 == 2 and self.exceeds_data_limit(address, address + length, regions=regions):
            return -errno.ENOMEM
        view = None
        data = memory = None
        if file and file.host >= 0 and not shared and pcm is None and region is None:
            font = offset == 0 and protection == UC_PROT_READ and file.path in self.native_memory.approved_fonts
            read_view = flags & 3 == 1 and protection == UC_PROT_READ
            direct = (flags & 3 == 2 and length >= DIRECT_IO_MIN
                      and (hasattr(os, "preadv") or length >= 1 << 20) and os.getenv("AGENTICOS_COPIED_FILE_MAPPING") != "1")
            if ((read_view or direct) and file.device is None
                    and stat.S_ISREG((info := os.fstat(file.host)).st_mode)):
                if read_view:
                    view = info
                if self.browser_session:
                    memory, size = self.browser_session.map_runtime_file(self, file, info, length, offset)
                else:
                    approved = (file.path, address) if font and flags & 2 else None
                    memory, size = self.map_private_file(file.host, length, offset, font=approved)
            else:
                data = os.pread(file.host, length, offset)
        if overlaps:
            if file and data is None and memory is None and not shared and pcm is None and region is None:
                return -errno.EINVAL
            try:
                self.munmap(address, length)
            except BaseException:
                if memory is not None:
                    memory.close()
                raise
        if reserve:
            self.reservations = self.add_range(self.reservations, address, address + length)
        elif flags & 0x20:
            if flags & 1:
                mapping = host_mmap.mmap(-1, length, flags=host_mmap.MAP_SHARED,
                                         prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
                self.map_backing(address, length, protection, mapping)
            else:
                self.uc.mem_map(address, length, protection & 7)
        else:
            if pcm is not None:
                self.map_backing(address, length, protection, pcm, owns_mapping=False)
            elif file.device is self.framebuffer and offset in (0, Framebuffer.pending_offset):
                surface = self.framebuffer.active if offset == 0 else self.framebuffer.pending
                if surface is None or length > surface.mapping_size or (offset and self.pid != LEADER_PID):
                    return -errno.EINVAL
                self.map_backing(address, length, protection, surface, surface.address, owns_mapping=False)
                if self.native_orb:
                    self.native_orb.map(address, length, surface.address, True)
                print(f"fbdev mmap {surface.width}x{surface.height}", file=self.diagnostics, flush=True)
            elif isinstance(file.device, GraphicsTransfer) and offset == 0 and flags & 1:
                transfer = file.device
                location = transfer.map(length)
                if not location:
                    return -22
                self.map_backing(address, length, protection, transfer, location)
                self.thread.graphics_candidate = transfer
                if self.native_orb:
                    self.native_orb.map(address, length, location, False)
            elif region is not None:
                location = ctypes.addressof(ctypes.c_ubyte.from_buffer(region, offset))
                self.map_backing(address, length, protection, region, location, owns_mapping=False,
                                 readonly_file=access == os.O_RDONLY)
            elif shared:
                mapping = host_mmap.mmap(file.host, requested, flags=host_mmap.MAP_SHARED,
                                         prot=host_mmap.PROT_READ | host_mmap.PROT_WRITE)
                self.map_backing(address, length, protection, mapping, venus_memory=True)
            elif memory is not None:
                self.map_backing(address, length, protection, memory, shared_on_fork=view is not None,
                                 readonly_file=view is not None and self.fd_status_flags(file) & 3 == os.O_RDONLY)
                if view is not None:
                    self.file_views.track(view, offset, memory)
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
        if (file and file.host >= 0 and protection & 7 == (UC_PROT_READ | UC_PROT_EXEC)
                and flags & 3 == 2 and posixpath.basename(file.path) == "libc.so.6"
                and (memory is not None or data)):
            self.native_memory.map_library(self.uc, address, memory if memory is not None else data)
        if flags & 3 == 1:
            self.shared_ranges = self.add_range(self.shared_ranges, address, address + length)
        if private:
            self.private_anonymous = self.add_range(self.private_anonymous, address, address + length)
        if not fixed and address <= self.next_address:
            self.next_address = address + length + PAGE
        return address

    def map_backing(self, address, length, protection, mapping, location=None, *,
                    owns_mapping=True, shared_on_fork=True, venus_memory=False, readonly_file=False):
        try:
            if location is None:
                location = ctypes.addressof(ctypes.c_ubyte.from_buffer(mapping))
            self.uc.mem_map_ptr(address, length, protection & 7, location)
        except Exception:
            if mapping is not None and owns_mapping:
                mapping.close()
            raise
        self.host_mappings.append((Backing(mapping, location, address, owns_mapping=owns_mapping,
                                          shared_on_fork=shared_on_fork, venus_memory=venus_memory, readonly_file=readonly_file,
                                          metal_import={} if venus_memory else None),
                                   [(address, address + length)]))
        if readonly_file:
            self.readonly_ranges = self.add_range(self.readonly_ranges, address, address + length)

    def munmap(self, address, length, *_):
        if not length or address % PAGE or address + length > 1 << 48:
            return -22
        length = page_up(length)
        for lo, hi, _ in memory_regions(self.uc):
            start, end = max(address, lo), min(address + length, hi + 1)
            if start < end:
                self.uc.mem_unmap(start, end - start)
        remaining = []
        stop = address + length
        self.reservations = self.remove_range(self.reservations, address, stop)
        self.shared_ranges = self.remove_range(self.shared_ranges, address, stop)
        self.private_anonymous = self.remove_range(self.private_anonymous, address, stop)
        for mapping, spans in self.host_mappings:
            spans = [(a, b) for lo, hi in spans for a, b in ((lo, min(hi, address)), (max(lo, stop), hi)) if a < b]
            if spans:
                remaining.append((mapping, spans))
            else:
                mapping.release()
        self.host_mappings = remaining
        self.readonly_ranges = self.remove_range(self.readonly_ranges, address, stop)
        if self.native_orb:
            self.native_orb.unmap(address, length)
        return 0

    def mprotect(self, address, length, protection, *_):
        if address % PAGE or address + length > 1 << 48 or protection & ~7:
            return -errno.EINVAL
        if not length:
            return 0
        stop = address + page_up(length)
        # 保留區依起點排序、互不重疊，且尚未交給引擎映射。
        # 整段落在同一保留區時只分割這一筆，跨區時仍完整核對映射及權限。
        index = bisect_right(self.reservations, (address, 1 << 48)) - 1
        if index >= 0:
            first, last = self.reservations[index]
            if stop <= last:
                if not protection:
                    return 0
                if stop - address > 256 * 1024 * 1024:
                    return -errno.ENOMEM
                if protection & 6 == 2 and self.exceeds_data_limit(address, stop, protect=True):
                    return -errno.ENOMEM
                remaining = self.remove_range([(first, last)], address, stop)
                try:
                    self.uc.mem_map(address, stop - address, protection)
                except UcError:
                    return -errno.ENOMEM
                self.reservations[index:index + 1] = remaining
                return 0
        regions = memory_regions(self.uc)
        if not self.covers_range(address, stop, regions):
            return -errno.ENOMEM
        if protection & UC_PROT_WRITE and self.overlap_bytes(self.readonly_ranges, address, stop):
            return -errno.EACCES
        if protection & 6 == 2 and self.exceeds_data_limit(address, stop, protect=True, regions=regions):
            return -errno.ENOMEM
        reserved = [(max(lo, address), min(hi, stop)) for lo, hi in self.reservations if lo < stop and hi > address]
        if protection and sum(hi - lo for lo, hi in reserved) > 256 * 1024 * 1024:
            return -errno.ENOMEM
        committed = [(max(lo, address), min(hi + 1, stop)) for lo, hi, _ in regions
                     if lo < stop and hi >= address]
        if protection:
            allocated = []
            try:
                for lo, hi in reserved:
                    self.uc.mem_map(lo, hi - lo, protection)
                    allocated.append((lo, hi))
            except UcError:
                for lo, hi in allocated:
                    self.uc.mem_unmap(lo, hi - lo)
                return -errno.ENOMEM
            self.reservations = self.remove_range(self.reservations, address, stop)
        for lo, hi in committed:
            self.uc.mem_protect(lo, hi - lo, protection)
        return 0

    def private_segments(self, address, stop, regions):
        # ram_view 只接受位於單一引擎映射內、最長 128 MiB 的存取。
        limit = 128 * 1024 * 1024
        for first, last, protection in regions:
            if first >= stop or last < address:
                continue
            for lo, hi in self.private_anonymous:
                if lo >= stop or lo > last:
                    break
                left, right = max(address, first, lo), min(stop, last + 1, hi)
                for start in range(left, right, limit):
                    yield start, min(start + limit, right), protection

    def mincore(self, address, length, output, *_):
        if address % PAGE or length > 256 * 1024 * 1024:
            return -errno.EINVAL
        if not length:
            return 0
        stop = address + page_up(length)
        regions = memory_regions(self.uc)
        if not self.covers_range(address, stop, regions):
            return -errno.ENOMEM
        resident = bytearray(b"\1") * ((stop - address) // PAGE)
        for lo, hi in self.reservations:
            first, last = max(address, lo), min(stop, hi)
            if first < last:
                resident[(first-address)//PAGE:(last-address)//PAGE] = bytes((last-first)//PAGE)
        for first, last, protection in self.private_segments(address, stop, regions):
            if protection & UC_PROT_READ:
                bits = private_residency(self.uc, first, last - first, PAGE)
                if bits is not None:
                    resident[(first-address)//PAGE:(last-address)//PAGE] = bits
        self.uc.mem_write(output, bytes(resident))
        return 0

    def discard_graphics_transfer(self, address, stop):
        # 桌面在閒置或關閉螢幕時會捨棄整段傳輸區。客體可以拆分映射或
        # 覆寫部分位址，因此只接受仍完整對應原配置、可寫入的共享映射。
        if not self.graphics_callbacks or len(self.graphics_callbacks) <= 12:
            return -errno.EOPNOTSUPP
        for backing, spans in self.host_mappings:
            transfer = backing.mapping
            if not isinstance(transfer, GraphicsTransfer) or backing.base != address:
                continue
            if (transfer.buffer is None or backing.address != transfer.address
                    or stop - address != page_up(transfer.size) or spans != [(address, stop)]):
                return -errno.EOPNOTSUPP
            if any(not (protection & UC_PROT_WRITE) for lo, hi, protection in memory_regions(self.uc)
                   if lo < stop and hi >= address):
                return -errno.EACCES
            if any(isinstance(file.device, GraphicsSocket) and file.device.transfer is transfer
                   and file.device.pending is not None for file in self.files.values()):
                return -errno.EBUSY
            return 0 if self.graphics_callbacks[12](transfer.buffer) else -errno.EBUSY
        return -errno.EOPNOTSUPP

    def madvise(self, address, length, advice, *_):
        if advice not in (4, 9):  # MADV_DONTNEED、MADV_REMOVE
            return 0
        if address % PAGE or address + length > 1 << 48:
            return -errno.EINVAL
        if not length:
            return 0
        stop = address + page_up(length)
        if advice == 9:
            return self.discard_graphics_transfer(address, stop)
        regions = memory_regions(self.uc)
        if not self.covers_range(address, stop, regions):
            return -errno.ENOMEM
        # 已提交的匿名頁須在下次讀取時回傳零。無讀寫權的頁面可退回純保留區。
        for left, right, protection in self.private_segments(address, stop, regions):
            if not protection:
                self.uc.mem_unmap(left, right - left)
                self.reservations = self.add_range(self.reservations, left, right)
                continue
            # 只有完整宿主頁可歸還。邊界、唯讀頁或宿主不支援時沿用引擎清零。
            cleared = discard_private_pages(self.uc, left, right - left)
            spans = ((left, cleared[0]), (cleared[1], right)) if cleared else ((left, right),)
            for first, last in spans:
                while first < last:
                    count = min(last - first, 64 * 1024)
                    self.uc.mem_write(first, bytes(count))
                    first += count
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
        if self.shared_files:
            info = os.fstat(file.host)
            if (info.st_dev, info.st_ino) in self.shared_files and size != info.st_size:
                return -errno.EBUSY  # 不允許客體截短仍供其他程序使用的宿主映射。
        os.ftruncate(file.host, signed(size))
        self.file_views.truncated(file.host, size)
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
                    a, b = PairStream(nonblocking), PairStream(nonblocking)
                    a.peer, b.peer = b, a
                    for endpoint, state in ((first, a), (second, b)):
                        opened.append(self.network.register(endpoint, state, cloexec))
                    self.put(output, "<ii", *opened)
                except BaseException:
                    for descriptor in opened:
                        self.close(descriptor)
                    raise
            return 0
        if (family, socket_type, protocol) != (1, 5, 0):
            return -97
        transfer = self.thread.graphics_candidate
        if (not transfer or not transfer.address or transfer is not self.graphics_transfer
                or not any(file.device is transfer for file in self.files.values())):
            return self.network.seqpair(kind, output)
        if len(self.files) > 1022:
            return -24
        supports_glass = self.graphics_callbacks and len(self.graphics_callbacks) > 6 and self.graphics_callbacks[6]
        wallpaper_upload = self.graphics_callbacks and len(self.graphics_callbacks) > 7 and self.graphics_callbacks[7]
        wallpaper_share = self.graphics_callbacks and len(self.graphics_callbacks) > 8 and self.graphics_callbacks[8]
        framebuffer = (self.framebuffer if self.pid == LEADER_PID and self.framebuffer.active.present
                       and os.getenv("AGENTICOS_METAL_PANEL_COMPOSE") != "0" else None)
        connection = GraphicsSocket(transfer, self.graphics, nonblocking=nonblocking, theme_glass=bool(supports_glass),
                                    wallpaper_upload=bool(wallpaper_upload), wallpaper_share=bool(wallpaper_share),
                                    framebuffer=framebuffer,
                                    extensions=self.graphics_callbacks[11] if self.graphics_callbacks and len(self.graphics_callbacks) > 11 else None)
        client = self.new_fd(File("graphics-client", -1, device=connection, cloexec=cloexec))
        worker = self.new_fd(File("graphics-worker", -1, device=connection, cloexec=cloexec))
        try:
            self.put(output, "<ii", client, worker)
        except UcError:
            self.close(client)
            self.close(worker)
            raise
        self.thread.graphics_candidate = None
        self.thread.graphics_pair = connection
        return 0

    def sendto(self, fd, source, count, flags, address, _length):
        file = self.descriptor(fd)
        if isinstance(file.device, (SocketState, RouteSocket, SeqPacket)):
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
        if isinstance(file.device, (SocketState, RouteSocket, SeqPacket)):
            return self.network.receive(fd, output, count, flags, address, _length)
        if file.path != "graphics-client" or address:
            return -88
        result, data = file.device.receive(count, flags)
        completion = file.device.completion_fd
        if result == -errno.EAGAIN and completion is not None and not (file.device.nonblocking or flags & 0x40):
            raise SocketWait(fd, file, select.POLLIN, lambda: self.recvfrom(fd, output, count, flags, address, _length),
                             host=completion)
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
            process = self.pid_ns.resolve(pid, self.processes)
            targets = [process] if process and process.status is None else []
        elif pid == -1:
            targets = [process for process in self.processes.values()
                       if process is not self and process.status is None and self.pid_ns.contains(process.pid_ns)]
        else:
            group = -pid if pid else self.terminal_context.group
            targets = self.process_group(group)
        if not targets:
            return -errno.ESRCH
        if signal:
            for process in targets:
                if process.pid == process.pid_ns.init:
                    # 同一層不能向 init 強制送出未處理的訊號。外層仍可終止整層。
                    handler = process.signals.actions.get(signal, (0,))[0]
                    if handler <= 1 and not (signal == 9 and process.pid_ns is not self.pid_ns):
                        continue
                process.queue_signal(signal)
            if self.status is not None:
                self.uc.emu_stop()
        return 0

    def process_group(self, group):
        return [process for process in self.processes.values()
                if process.status is None and process.terminal_context.group == group
                and self.pid_ns.contains(process.pid_ns)]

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
        pid = self.internal_pid()
        context = self.terminal_context
        if context.group == pid:
            return -errno.EPERM
        context.sid = context.group = pid
        context.terminal = None
        return self.pid_ns.local(pid)

    def getpgid(self, pid, *_):
        process = self.pid_ns.resolve(signed(pid, 32), self.processes) if pid else self
        return self.visible_pid(process.terminal_context.group) if process else -errno.ESRCH

    def getsid(self, pid, *_):
        process = self.pid_ns.resolve(signed(pid, 32), self.processes) if pid else self
        return self.visible_pid(process.terminal_context.sid) if process else -errno.ESRCH

    def setpgid(self, pid, group, *_):
        pid = signed(pid, 32) or self.getpid()
        group = signed(group, 32) or pid
        if group < 0:
            return -errno.EINVAL
        process = self if pid == self.getpid() else self.pid_ns.resolve(pid, self.processes)
        if self.pid_ns.parent and group == self.pid_ns.init:
            return -errno.EPERM
        group = self.pid_ns.init if group == 1 else group
        pid = self.pid_ns.init if pid == 1 else pid
        if not process or (process is not self and process.ppid != self.pid):
            return -errno.ESRCH
        context = process.terminal_context
        if context.sid != self.terminal_context.sid or context.sid == pid:
            return -errno.EPERM
        if group != pid and not self.group_exists(group, context.sid):
            return -errno.EPERM
        context.group = group
        return 0

    def seccomp(self, operation, flags, address, *_):
        return linux_seccomp.install(self, operation, flags, address)

    def prctl(self, command, value, *args):
        if command == 21:  # PR_GET_SECCOMP
            return 2 if self.thread.filters else 0
        if command == 22 and value == 2 and args:  # PR_SET_SECCOMP
            return self.seccomp(1, 0, args[0])
        if command == 1 and value <= 64:  # PR_SET_PDEATHSIG
            self.terminal_context.parent_signal = value
            return 0
        if command == 2:  # PR_GET_PDEATHSIG
            self.put(value, "<i", self.terminal_context.parent_signal)
            return 0
        # 相容層僅以 App 身分執行，execve 不會套用 setuid 或 Linux capabilities。
        if command == 38 and value == 1:  # PR_SET_NO_NEW_PRIVS
            return 0
        if command == 39:  # PR_GET_NO_NEW_PRIVS
            return 1
        return -errno.EINVAL

    def put_checked(self, address, fmt, *values):
        payload = struct.pack(fmt, *values)
        end = address + len(payload)
        if not self.mapped_with_permission(address, end, UC_PROT_WRITE):
            raise OSError(errno.EFAULT, "Linux 使用者記憶體寫入")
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
        self.put_checked(output, "<qq", *divmod(self.clock_stamp(clock), 1_000_000_000))
        return 0

    def clock_getres(self, clock, output, *_):
        if not 0 <= signed(clock, 32) <= 9:
            return -errno.EINVAL
        if output:
            self.put_checked(output, "<qq", 0, 1)
        return 0

    def gettimeofday(self, output, zone, *_):
        if output:
            self.put_checked(output, "<qq", *divmod(time.time_ns() // 1000, 1_000_000))
        if zone:
            self.put_checked(zone, "<ii", 0, 0)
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

    def exceeds_data_limit(self, start, end, protect=False, regions=None):
        # RLIMIT_DATA 限制私有、可寫且不可執行的資料頁，保留位址空間不計入。
        limit = self.data_limit[0]
        if limit == (1 << 64) - 1:
            return False
        def shared_bytes(lo, hi):
            return self.overlap_bytes(self.shared_ranges, lo, hi)
        growth = end - start - (shared_bytes(start, end) if protect else 0)
        used = 0
        if regions is None:
            regions = memory_regions(self.uc)
        for lo, last, perms in regions:
            if perms & 6 != 2:
                continue
            hi = last + 1
            used += hi - lo - shared_bytes(lo, hi)
            left, right = max(lo, start), min(hi, end)
            if left < right:
                growth -= right - left - shared_bytes(left, right)
        return growth > 0 and used + growth > limit

    def getrlimit(self, resource, output, *_):
        if not self.mapped_with_permission(output, output + 16, UC_PROT_WRITE):
            return -errno.EFAULT
        if resource == 2:
            self.put(output, "<QQ", *self.data_limit)
            return 0
        size = STACK_SIZE if resource == 3 else 1024 if resource == 7 else (1 << 64) - 1
        self.put(output, "<QQ", size, size)
        return 0

    def prlimit(self, pid, resource, new, old, *_):
        if pid not in (0, self.getpid(), self.gettid()):
            return -errno.ESRCH
        if new:
            if not self.mapped_with_permission(new, new + 16, UC_PROT_READ):
                return -errno.EFAULT
            soft, hard = self.get(new, "<QQ")
            if soft > hard:
                return -errno.EINVAL
            if resource != 2 or hard > self.data_limit[1]:
                return -errno.EPERM
        if old:
            result = self.getrlimit(resource, old)
            if result:
                return result
        if new:
            self.data_limit = soft, hard
        return 0

    def set_robust_list(self, *_):
        return 0

    def internal_pid(self):
        return self.thread.tid if self.thread.vfork_parent else self.pid

    def getpid(self, *_):
        return self.pid_ns.local(self.internal_pid())

    def visible_pid(self, number):
        if self.pid_ns.parent is None:
            return number
        process = self.processes.get(number)
        return self.pid_ns.translate(process.pid_ns, number) if process else 0

    def getppid(self, *_):
        return self.visible_pid(self.pid if self.thread.vfork_parent else self.ppid)

    def unshare(self, flags, *_):
        if self.sealed_root:
            return -errno.EPERM
        if flags != NEWUSER or len(self.threads) != 1 or self.thread.vfork_parent:
            return -errno.EINVAL
        self.user_ns = self.user_ns.child()
        if self.pid_ns.parent:
            self.thread.effective = self.thread.permitted = CAP_SYS_CHROOT | CAP_SYS_ADMIN
        return 0

    def capget(self, header, data, *_):
        return self.capabilities(header, data, False)

    def capset(self, header, data, *_):
        return self.capabilities(header, data, True)

    def capabilities(self, header, data, write):
        # 僅在子命名空間中授權封閉客體根目錄與建立下一層 PID，絕不傳給宿主。
        version, pid = self.get(header, "<Ii")
        if version != 0x20080522:
            self.put(header, "<I", 0x20080522)
            return -errno.EINVAL
        if pid not in (0, self.gettid()):
            return -errno.EPERM
        if write:
            effective, permitted, *extra = self.get(data, "<6I")
            if any(extra) or effective & ~permitted or permitted & ~self.thread.permitted:
                return -errno.EPERM
            self.thread.effective, self.thread.permitted = effective, permitted
        elif data:
            self.put(data, "<6I", self.thread.effective, self.thread.permitted, 0, 0, 0, 0)
        return 0

    def getuid(self, *_):
        return OVERFLOW if self.user_ns.uid is None else self.user_ns.uid

    def getgid(self, *_):
        return OVERFLOW if self.user_ns.gid is None else self.user_ns.gid

    def setuid(self, uid, *_):
        return 0 if uid == self.user_ns.uid else -errno.EPERM

    def setgid(self, gid, *_):
        return 0 if gid == self.user_ns.gid else -errno.EPERM

    def getresgid(self, real, effective, saved, *_):
        return self.getresid(real, effective, saved, group=True)

    def getresid(self, real, effective, saved, *_, group=False):
        for pointer in (real, effective, saved):
            if not self.mapped_with_permission(pointer, pointer + 4, UC_PROT_WRITE):
                return -errno.EFAULT
            self.put(pointer, "<I", self.getgid() if group else self.getuid())
        return 0

    def setresgid(self, real, effective, saved, *_):
        return self.setresid(real, effective, saved, group=True)

    def setresid(self, real, effective, saved, *_, group=False):
        allowed = (0xffffffff, self.user_ns.gid if group else self.user_ns.uid)
        return 0 if all(value & 0xffffffff in allowed for value in (real, effective, saved)) else -errno.EPERM

    def gettid(self, *_):
        return self.pid_ns.local(self.thread.tid)

    def sched_getscheduler(self, tid, *_):
        # 客體排程器逐一執行可執行的執行緒，均為一般策略 SCHED_OTHER。
        # Linux 接受執行緒編號，不能只查詢程序表，也不能將客體編號交給宿主。
        tid = signed(tid, 32)
        if tid < 0:
            return -errno.EINVAL
        if tid == 0 or tid == self.gettid():
            return 0
        for process in self.processes.values():
            if process.status is None and self.pid_ns.contains(process.pid_ns):
                if any(self.pid_ns.local(t.tid) == tid for t in process.threads):
                    return 0
        return -errno.ESRCH

    def sched_getparam(self, tid, output, *_):
        if not output:
            return -errno.EINVAL
        result = self.sched_getscheduler(tid)
        if result < 0:
            return result
        self.put_checked(output, "<i", 0)  # SCHED_OTHER 的靜態優先權為零。
        return 0

    def set_tid_address(self, address, *_):
        self.thread.clear_tid = address
        return self.pid_ns.local(self.thread.tid)

    def clone(self, flags, stack, parent_tid, tls, child_tid, *_):
        # 非特權程序必須同時建立使用者命名空間。
        if flags & ~(0x1000000 | 0x200000) == NEWPID | 17:
            if not self.thread.effective & CAP_SYS_ADMIN:
                return -errno.EPERM
            if stack and (stack & 15 or not self.mapped_with_permission(stack - 16, stack, UC_PROT_WRITE)):
                return -errno.EINVAL
            return self.fork(flags, child_tid, stack=stack)
        if self.sealed_root and flags & NEWUSER:
            return -errno.EPERM
        if flags & ~(0x1000000 | 0x200000 | NEWPID) == NEWUSER | 17:
            if stack and (stack & 15 or not self.mapped_with_permission(stack - 16, stack, UC_PROT_WRITE)):
                return -errno.EINVAL
            return self.fork(flags, child_tid, stack=stack, namespace=self.user_ns.child())
        namespace_flags = 0x00020000 | 0x7e000000  # NEWNS、NEWCGROUP、NEWUTS、NEWIPC、NEWUSER、NEWPID、NEWNET
        if flags & namespace_flags:
            return -errno.EINVAL
        if not stack and flags & ~(0x1000000 | 0x200000) == 17:
            # 現有圖形工作程序仍沿用 Apple GPU 服務。
            connection = self.thread.graphics_pair
            self.thread.graphics_pair = None
            if (connection and not connection.pid and connection.transfer.address
                    and any(f.path == "graphics-worker" and f.device is connection for f in self.files.values())):
                pid = next(self.identifiers)
                connection.start(pid)
                self.graphics_children[pid] = connection
                self.poll_generation += 1
                return pid
            return self.fork(flags, child_tid)
        # CLONE_VM | CLONE_VFORK | SIGCHLD，可同時指定 CLONE_FS 或 CLONE_SETTLS。
        vfork = flags & ~(0x200 | 0x80000) == 0x4111
        if not (flags & 0x10000 or vfork) or (not stack and not vfork):
            return -38
        if self.thread.vfork_parent:
            return -38
        # 大型應用程式的工作池會超過 32 條執行緒。仍限制單一程序與整個客體。
        if len(self.threads) >= 128 or sum(len(p.threads) for p in self.processes.values()) >= 256:
            return -11  # Linux EAGAIN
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
        thread.filters = self.thread.filters
        thread.effective, thread.permitted = self.thread.effective, self.thread.permitted
        if vfork:
            thread.descriptors = self.copy_descriptors()
            thread.vfork_parent = self.thread
            thread.cwd = None if flags & 0x200 else self.working_directory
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

    def new_process(self, pid, ppid, *, graphics=None, primary=False):
        child = LinuxProcess(self.root, self.profile, self.trace, control=self.control, wire=self.wire,
                             diagnostics=self.diagnostics, graphics=graphics, parent=self, pid=pid, ppid=ppid,
                             primary=primary)
        child.cwd = self.working_directory
        if child.browser_session:
            # 引擎的除錯寫入介面會略過頁面權限。客體系統呼叫也須遵守唯讀映射。
            child.uc.mem_write = partial(LinuxProcess.browser_write, proxy(child))
        return child

    def browser_write(self, address, data):
        if data and self.overlap_bytes(self.readonly_ranges, address, address + len(data)):
            raise OSError(errno.EFAULT, "唯讀映射")
        Uc.mem_write(self.uc, address, data)

    def fork(self, flags, child_tid, *, stack=0, namespace=None):
        if self.thread.vfork_parent:
            return -errno.ENOSYS
        if len(self.processes) >= 32:
            return -errno.EAGAIN
        pid = next(self.identifiers)
        child = self.new_process(pid, self.pid)
        if namespace is not None:
            child.user_ns = namespace
            if flags & NEWPID or self.pid_ns.parent:
                child.thread.effective = child.thread.permitted = CAP_SYS_CHROOT | CAP_SYS_ADMIN
        else:
            child.thread.effective, child.thread.permitted = self.thread.effective, self.thread.permitted
        if flags & NEWPID:
            child.pid_ns = PidNamespace(pid, self.pid_ns)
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
            child.readonly_ranges = [(lo, hi) for lo, hi, backing in shared if backing.readonly_file]
            for start, last, protection in memory_regions(self.uc):
                cursor = start
                for lo, hi, backing in shared:
                    first, stop = max(start, lo), min(last + 1, hi)
                    if first >= stop:
                        continue
                    snapshot_bytes += child.copy_memory(self.uc, cursor, first, protection, snapshot)
                    child.uc.mem_map_ptr(first, stop - first, protection, backing.address + first - backing.base)
                    cursor = stop
                snapshot_bytes += child.copy_memory(self.uc, cursor, last + 1, protection, snapshot)
            if self.native_memory.library_bulk:
                child.native_memory.install(child.uc, self.native_memory.library_bulk, library=True)
            child.uc.context_restore(self.uc.context_save())
            child.uc.reg_write(UC_ARM64_REG_X0, 0)
            if stack:
                child.uc.reg_write(UC_ARM64_REG_SP, stack)
            if flags & 0x1000000:
                child.put(child_tid, "<I", child.gettid())
            if flags & 0x200000:
                child.thread.clear_tid = child_tid
            child.thread.context = child.uc.context_save()
            child.reservations = self.reservations.copy()
            child.shared_ranges = self.shared_ranges.copy()
            child.private_anonymous = self.private_anonymous.copy()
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
        if (path in ("/usr/local/libexec/agenticos-webview-launch", "/usr/local/libexec/agenticos-wallpaper-native")
                and self.open_webview
                and self.ppid == LEADER_PID and self.executable_path == "/opt/agenticos/agenticos-desktop"):
            endpoint = self.descriptor(0)
            if not isinstance(endpoint.device, SocketState) or (endpoint.device.family, endpoint.device.kind) != (1, 1):
                return -errno.ENOTSOCK
            if path.endswith("-wallpaper-native"):
                arguments, _ = self.exec_strings(argv, STACK_SIZE - 64 * 1024)
                if len(arguments) not in (6, 7) or arguments[1] != "--wallpaper":
                    return -errno.EINVAL
                _, _, source, width, height, layout, *extensions = arguments
                if extensions not in ([], ["delta-v1"], ["metal-v1"]):
                    return -errno.EINVAL
                if (not source.startswith("/") or not width.isascii() or not height.isascii()
                        or not width.isdecimal() or not height.isdecimal() or len(width) > 3 or len(height) > 3
                        or not (1 <= int(width) <= 640 and 1 <= int(height) <= 360)
                        or layout not in ("fill", "fit")):
                    return -errno.EINVAL
                source = self.host_path(source)
                if not stat.S_ISREG(source.stat().st_mode):
                    return -errno.EINVAL
                self.open_webview((endpoint.host, os.fsencode(source), int(width), int(height),
                                   layout == "fill", bool(extensions), extensions == ["metal-v1"]))
                print("apple_wallpaper_socket_open", file=self.diagnostics, flush=True)
            else:
                self.open_webview(endpoint.host)
                print("apple_webview_socket_open", file=self.diagnostics, flush=True)
            return self.exit_group(0)
        # 這個環境沒有 Linux init。電源命令只關閉此相容層工作階段。
        if self.thread.vfork_parent and path == "/sbin/poweroff":
            return self.poweroff()
        arguments, bytes_left = self.exec_strings(argv, STACK_SIZE - 64 * 1024)
        environment, _ = self.exec_strings(env, bytes_left)
        if path == "/proc/self/exe" and self.executable_path:
            path = self.executable_path
        if (sys.platform == "darwin" and path == "/opt/agenticos/agenticos"
                and self.ppid == LEADER_PID and self.executable_path == "/opt/agenticos/agenticos-desktop"
                and not self.sealed_root and not self.browser_session
                and len(arguments) == 3 and arguments[1] == "--android-worker"):
            endpoint = self.descriptor(0)
            if not isinstance(endpoint.device, SocketState) or (endpoint.device.family, endpoint.device.kind) != (1, 1):
                return -errno.ENOTSOCK
            try:
                import waydroid
                waydroid.launch(self, endpoint.host, arguments[2])
                print("apple_waydroid_window_open", file=self.diagnostics, flush=True)
            except Exception as exc:
                print("apple_waydroid_error", exc, file=self.diagnostics, flush=True)
                return self.exit_group(1)
            return self.exit_group(0)
        if (path == "/usr/local/bin/agenticos-monitor" and self.ppid == LEADER_PID
                and self.executable_path == "/opt/agenticos/agenticos-desktop"
                and not self.sealed_root and not self.browser_session
                and arguments[1:2] == ["audio-devices"] and arguments[-1] == "--ui"
                and (len(arguments) == 3 or (len(arguments) == 6 and arguments[2] == "set"
                     and arguments[3] in ("input", "output", "spatial")))):
            endpoint = self.descriptor(1)
            if not isinstance(endpoint.device, SocketState) or (endpoint.device.family, endpoint.device.kind) != (1, 1):
                return -errno.ENOTSOCK
            try:
                config = self.host_entry(SPATIAL_CONFIG)
                reply = self.audio.routes.reply(arguments[3:-1], config, self.host_path("/opt/agenticos/audio"))
                if reply is not None:
                    return self.exit_group(0 if os.write(endpoint.host, reply) == len(reply) else 1)
            except OSError:
                return self.exit_group(1)
        if (path == "/usr/local/libexec/agenticos-chrome" and self.ppid == LEADER_PID
                and self.executable_path == "/opt/agenticos/agenticos-desktop"
                and not self.thread.vfork_parent and not self.sealed_root and not self.browser_session):
            from browser_session import ARCHIVE, BrowserSession
            if ARCHIVE.is_file():
                if any(p.browser_session for p in self.processes.values()):
                    return -errno.EBUSY
                endpoint = self.descriptor(0)
                if not isinstance(endpoint.device, SocketState) or (endpoint.device.family, endpoint.device.kind) != (1, 1):
                    return -errno.ENOTSOCK
                server = self.new_process(self.pid, self.ppid)
                server.volumes = ExternalVolumes()
                server.browser_session = BrowserSession(server)
                try:
                    server.browser_session.start(server, endpoint.host, unpack_embedded)
                except Exception as error:
                    print("apple_browser_failed", repr(error), file=self.diagnostics, flush=True)
                    server.browser_session.close()
                    server.close_process()
                    return -errno.ENOEXEC
                self.pending_exec = server
                self.uc.emu_stop()
                return 0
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
        # 顯示服務只接手工作階段保留的通訊端，其餘桌面描述元由舊程序回收。
        if process.browser_session is self.browser_session:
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
            process.control_input = self.control_input
            process.control_package = self.control_package
            process.start_ticks = self.start_ticks
            process.cpu_ns = self.cpu_ns
            self.processes[process.pid] = process
            self.close_process()

    def reboot(self, magic, magic2, command, *_):
        if magic & 0xffffffff != 0xfee1dead or magic2 not in (672274793, 85072278, 369367448, 537993216):
            return -22
        return self.poweroff() if command == 0x4321fedc else -38

    def poweroff(self):
        if self.pid_ns.parent:
            return -errno.EPERM
        for file in self.descriptors.values():
            if (file.host >= 0 and fcntl.fcntl(file.host, fcntl.F_GETFL) & os.O_ACCMODE
                    and stat.S_ISREG(os.fstat(file.host).st_mode)):
                os.fsync(file.host)
        print("linux_session_poweroff", file=self.diagnostics, flush=True)
        self.processes[LEADER_PID].status = 0
        self.uc.emu_stop()
        return 0

    def waitid(self, which, identity, info, options, usage, *_):
        # P_ALL、P_PID，僅處理終止事件，可搭配 WNOHANG、WNOWAIT。
        if which not in (0, 1) or not options & 4 or options & ~0x1000005:
            return -errno.EINVAL
        pid = signed(identity, 32) if which else -1
        if which and pid <= 0:
            return -errno.EINVAL
        return self.wait_child(pid, info, options, usage, True)

    def wait4(self, pid, status, options, usage, *_):
        pid = signed(pid, 32)
        if options & ~(1 | 2 | 8) or pid < -1:
            return -errno.EINVAL
        return self.wait_child(pid, status, options, usage, False)

    def wait_child(self, pid, status, options, usage, siginfo):
        child, code, pending = self.child_status(pid)
        if child is None:
            if not pending:
                return -errno.ECHILD
            if not options & 1:
                self.thread.child_wait = (pid, status, options, usage, siginfo)
                self.uc.emu_stop()
            elif siginfo and status:
                self.uc.mem_write(status, bytes(128))
            return 0
        if status and siginfo:
            signal = code & 127
            self.put(status, "<iii4xiIi100x", 17, 0, 2 if signal else 1, child,
                     self.getuid(), signal or (code >> 8))
        elif status:
            self.put(status, "<i", code)
        if usage:
            self.uc.mem_write(usage, bytes(144))
        if siginfo and options & 0x1000000:
            return 0
        if child in self.graphics_children:
            del self.graphics_children[child]
        else:
            del self.exited_children[self.pid, child]
        return 0 if siginfo else child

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

    def poll_ready(self, poll, finish_empty, data=None, observed=None):
        files = self.files
        if isinstance(poll, EventWait):
            poll.prepare()
            files = poll.files
        ready = 0
        results = []
        poll.host, poll.event_driven = self.host_poll_fds(poll.slots, files)
        host_events = {} if observed is not None and poll.host.keys().isdisjoint(observed) else poll_host(poll.host)
        if isinstance(poll, EventWait):
            # kqueue 只需在休眠時登記。收取邊緣後不必再對同一個佇列呼叫 poll。
            for key, watch in poll.edges.items():
                watch.collect()
                poll.host[watch.queue.fileno()] = select.POLLIN
                if watch.pending:
                    results.append(((key,), watch.pending))
                    ready += 1
        refresh_host = False
        for (fd, events), slots in poll.slots.items():
            returned = 0
            file = files.get(fd)
            if file and isinstance(file.device, SeqPacket):
                returned = file.device.poll(events)
            elif file and isinstance(file.device, EventCounter):
                returned = events & file.device.poll()
            elif file is None:
                returned = select.POLLNVAL
            elif file.path in MOUNT_TABLES and file.mount_generation != self.volumes.generation and events & select.POLLPRI:
                returned = select.POLLPRI
                file.mount_generation = self.volumes.generation
            elif file.desktop_stdin and self.desktop_input.messages:
                returned = events & select.POLLIN
            elif file.desktop_stdout:
                returned = host_events.get(self.wire, 0) & (events | select.POLLERR | select.POLLHUP | select.POLLNVAL)
            elif file.device is os.urandom:
                returned = events & select.POLLIN
            elif file.device is self.events and self.events.pending:
                returned = events & 1
            elif file.device is self.framebuffer and self.framebuffer.pending is not None:
                returned = events & select.POLLPRI
            elif isinstance(file.device, GraphicsSocket):
                socket = file.device
                completion = socket.completion_fd
                if completion in host_events:
                    socket.collect()
                    refresh_host |= socket.completion_fd != completion
                returned = socket.poll_events(events)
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
            elif isinstance(file.device, PipeEnd):
                returned = host_events.get(file.host, 0) & (events | 56)
                # Darwin 在 events=0 時不一定回報對端關閉。使用所有客體共享的計數。
                if not file.device.references[1 - file.device.access]:
                    returned = file.device.poll_after_peer_close(file.host, events, returned)
            elif isinstance(file.device, UnixStream) and file.device.limit is not None:
                returned = events & select.POLLIN if file.device.pending else 0
            elif isinstance(file.device, SocketState) or file.path == "venus-fence":
                returned = host_events.get(file.host, 0) & (events | 56)
            if isinstance(poll, SelectWait):
                if returned & select.POLLNVAL:
                    return -errno.EBADF
                if file.device is None and file.host >= 0 and file.path != "venus-fence":
                    returned = events & (select.POLLIN | select.POLLOUT)
                if events == select.POLLPRI:
                    returned &= select.POLLPRI
                else:
                    returned &= events | select.POLLERR | (select.POLLHUP if events == select.POLLIN else 0)
            if returned:
                results.append((slots, returned))
                ready += len(slots)
        if ready or finish_empty:
            if isinstance(poll, EventWait) and poll.edges and len(results) > poll.maximum:
                # 邊緣與持續就緒的事件共用一份輪替順序。
                order = {key: index for index, key in enumerate(poll.poll.watches)}
                results.sort(key=lambda item: order[item[0][0]])
            count = poll.finish(self.uc, results, data)
            if count is not None:
                return count
        elif refresh_host:
            # Metal 完成通知可能在檢查期間移除描述符。
            poll.host, poll.event_driven = self.host_poll_fds(poll.slots, files)
        return ready

    def host_poll_fds(self, interests, files=None):
        if files is None:
            files = self.files
        descriptors = {}
        event_driven = True
        for fd, events in interests:
            file = files.get(fd)
            # 標準輸出的複本與子程序共用桌面管線，等待宿主真正可寫再喚醒。
            if file is not None and file.desktop_stdout:
                descriptors[self.wire] = descriptors.get(self.wire, 0) | (events & select.POLLOUT)
                continue
            if file is not None and (isinstance(file.device, (SocketState, PipeEnd)) or file.path == "venus-fence"):
                if isinstance(file.device, UnixStream) and file.device.limit is not None:
                    events &= select.POLLIN
                descriptors[file.host] = descriptors.get(file.host, 0) | events
                continue
            # eventfd 和封包佇列的就緒狀態由 EventCounter.update 與
            # SeqPacket.changed 通知所有共用的程序。混合監看管線或
            # socket 時仍可等宿主事件，毋須每次排程都重建 epoll 清單。
            if file is not None and isinstance(file.device, (EventCounter, SeqPacket)):
                continue
            event_driven = False
            if file is not None and isinstance(file.device, (PcmStream, PtyEnd)):
                descriptors[file.host] = select.POLLIN
            elif file is not None and isinstance(file.device, GraphicsSocket):
                completion = file.device.completion_fd
                if completion is not None:
                    descriptors[completion] = select.POLLIN
        return descriptors, event_driven

    def pselect6(self, count, read, write, exceptional, timeout, siginfo):
        count = signed(count, 32)
        if not 0 <= count <= 1024:
            return -errno.EINVAL
        mask = self.thread.signal_mask
        if siginfo:
            if not self.mapped_with_permission(siginfo, siginfo + 16, UC_PROT_READ):
                return -errno.EFAULT
            pointer, size = self.get(siginfo, "<QQ")
            if pointer:
                if size != 8:
                    return -errno.EINVAL
                if not self.mapped_with_permission(pointer, pointer + 8, UC_PROT_READ):
                    return -errno.EFAULT
                mask = self.get(pointer, "<Q")[0] & ~UNCATCHABLE
        deadline = float("inf")
        immediate = False
        if timeout:
            if not self.mapped_with_permission(timeout, timeout + 16, UC_PROT_READ):
                return -errno.EFAULT
            secs, nanos = self.get(timeout, "<qq")
            if secs < 0 or not 0 <= nanos < 1_000_000_000:
                return -errno.EINVAL
            immediate = not (secs or nanos)
            deadline = time.monotonic() + secs + nanos / 1_000_000_000
        poll = SelectWait(self, count, (read, write, exceptional), timeout, deadline)
        ready = self.poll_ready(poll, immediate)
        if not ready and not immediate:
            self.thread.signal_mask = mask
            self.thread.poll = poll
            self.thread.runnable_at = deadline
            self.uc.emu_stop()
        return ready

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
        data = self.uc.mem_read(array, count * 8) if count else b""
        if count == 1:
            fd, events, previous = struct.unpack("<ihh", data)
            file = self.files.get(fd) if fd >= 0 else None
            socket = file.device if file is not None else None
            if isinstance(socket, GraphicsSocket) and socket.pending is None:
                returned = socket.poll_events(events)
                if returned or delay == 0:
                    if returned != previous:
                        struct.pack_into("<h", data, 6, returned)
                        self.uc.mem_write(array, bytes(data))
                    return int(bool(returned))
        poll = PollWait(array, data, self.poll_generation, self.desktop_input.generation)
        ready = self.poll_ready(poll, delay == 0, data)
        if not ready and delay != 0:
            self.thread.poll = poll
            self.thread.runnable_at = deadline
            self.uc.emu_stop()
        return ready

    def display_message(self, kind, text):
        payload = text.encode()
        os.write(self.wire, struct.pack("<2sBH", b"\xa5\x5a", kind, len(payload)) + payload)

    def pointer_position(self):
        x, y = getattr(self, "display_pointer", (0.5, 0.5))
        return (int(x * self.events.width), int(y * self.events.height))

    def start_app_library(self):
        if self.sealed_root:
            raise OSError(errno.EACCES, "客體檔案系統已隔離")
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

    APP_LIMIT = 64 * 1024 * 1024

    def post_app_library(self, kind, text, language):
        payload = text if kind == 15 and isinstance(text, bytearray) else text.encode()
        if len(payload) > (self.APP_LIMIT if kind == 15 else 16384):
            return
        try:
            if self.app_library is None:
                self.start_app_library()
            # 套件傳輸尚未完成時，保留一般操作的排隊空間。先計入語言與訊框標頭，
            # 再一次接受整筆訊息，避免只寫入部分指令或超過原本的總上限。
            language_frame = b""
            if kind != APPLE_TOOL_FRAME and self.app_library_language != language:
                encoded = language.encode()
                language_frame = struct.pack("<2sBH", b"\xa5\x5a", ord("G"), len(encoded)) + encoded
            size = len(language_frame) + (9 if len(payload) >= 65535 else 5) + len(payload)
            extra = self.APP_LIMIT if kind == 15 else min(self.app_library_package_end, self.APP_LIMIT)
            if len(self.app_library_input) + size > 131072 + extra:
                raise OSError("application library queue full")
            if language_frame:
                self.app_library_input.extend(language_frame)
                self.app_library_language = language
            self.app_library_input.extend(struct.pack("<2sBH", b"\xa5\x5a", kind, min(len(payload), 65535)))
            if len(payload) >= 65535:
                self.app_library_input.extend(struct.pack("<I", len(payload)))
            if isinstance(payload, bytearray) and len(self.app_library_input) < len(payload):
                # 完整套件的緩衝區已交由佇列持有，不再複製一份正文。
                payload[:0] = self.app_library_input
                self.app_library_input = payload
            else:
                self.app_library_input.extend(payload)
            if kind == 15:
                self.app_library_package_end = len(self.app_library_input)
        except (OSError, UcError, ValueError) as error:
            print(f"app library: {error}", file=self.diagnostics, flush=True)
            if kind == APPLE_TOOL_FRAME:
                tag = text.partition("\t")[0]
                self.display_message(kind, tag + '\t{"error":"客體工具服務無法啟動。"}')
            else:
                self.display_message(ord("S"), "app_error")

    def poll_app_library(self, wait_host):
        if self.app_library is None:
            return
        try:
            if self.app_library_input:
                try:
                    written = self.app_library.send(self.app_library_input)
                    del self.app_library_input[:written]
                    self.app_library_package_end = max(0, self.app_library_package_end - written)
                except BlockingIOError:
                    pass
            try:
                reply = self.app_library.recv(65536)
            except BlockingIOError:
                reply = None
            if reply:
                self.app_library_output.extend(reply)
                while len(self.app_library_output) >= 5:
                    magic, kind, length = struct.unpack_from("<2sBH", self.app_library_output)
                    # 僅 HTML 與腳本支援延伸長度，保留原始標頭轉送給桌面。
                    limit = self.APP_LIMIT if kind in (ord("h"), ord("b")) else 16384
                    offset = 5
                    if length == 65535 and limit == self.APP_LIMIT:
                        if len(self.app_library_output) < 9:
                            break
                        length, = struct.unpack_from("<I", self.app_library_output, 5)
                        offset = 9
                    if magic != b"\xa5\x5a" or length > limit:
                        raise OSError("invalid application library frame")
                    end = offset + length
                    if len(self.app_library_output) < end:
                        break
                    if kind == APPLE_TOOL_FRAME:
                        # 回覆直接交給原生對話，避免工具輸出混入桌面鍵盤佇列。
                        self.display_message(kind, self.app_library_output[5:end].decode())
                    else:
                        with memoryview(self.app_library_output)[:end] as frame:
                            self.desktop_input.messages.extend(frame)
                        self.desktop_input.generation += 1
                    del self.app_library_output[:end]
            if reply == b"":
                raise EOFError
            wait_host[self.app_library.fileno()] = select.POLLIN | (select.POLLOUT if self.app_library_input else 0)
        except (OSError, EOFError):
            self.app_library.close()
            self.app_library = None
            self.app_library_input.clear()
            self.app_library_package_end = 0
            self.app_library_output.clear()

    def control_messages(self, data):
        """一般訊息仍逐行解析，套件正文只依 UTF-8 位元組數切分。"""
        start = 0
        while start < len(data):
            if self.control_package is not None:
                size, language = self.control_package
                end = min(len(data), start + size - len(self.control_input))
                self.control_input.extend(data[start:end])
                if len(self.control_input) < size:
                    return
                self.control_package = None
                payload, self.control_input = self.control_input, bytearray()
                yield "app-library", 15, payload, language
                start = end
                continue
            end = data.find(b"\n", start)
            if end < 0:
                self.control_input.extend(data[start:])
                return
            line = data[start:end]
            if self.control_input:
                self.control_input.extend(line)
                line, self.control_input = self.control_input, bytearray()
            start = end + 1
            message = json.loads(line)
            if message[0] == "app-import":
                _, size, language = message
                if type(size) is not int or not 0 < size <= self.APP_LIMIT or not isinstance(language, str):
                    raise ValueError("套件傳輸標頭不正確")
                self.control_package = size, language
            else:
                yield message

    def read_control(self):
        try:
            data = os.read(self.control, 32768)
        except BlockingIOError:
            return
        if not data:
            self.poweroff()
            return
        interactive = False
        for kind, *values in self.control_messages(data):
            if kind in ("pointer", "pointer-unit", "key", "scroll", "text-enter", "display-mode"):
                interactive = True
                self.desktop_input.generation += 1
            elif kind in ("frame", "frames"):
                self.desktop_input.generation += 1
            if kind == "pointer":
                self.events.pointer(*values)
            elif kind == "mount-folder":
                token, host, label = values
                try:
                    path = self.volumes.attach(token, host, label, self.host_path("/media"))
                    self.desktop_input.generation += 1
                    self.volume_reply(token, path)
                except (OSError, ValueError) as error:
                    self.volume_reply(token, error=os.strerror(error.errno) if isinstance(error, OSError) else str(error))
            elif kind == "unmount-folder":
                token = values[0]
                for process in self.processes.values():
                    for table in process.descriptor_tables():
                        for file in table.values():
                            if file.volume and file.volume.token == token and file.host >= 0:
                                os.close(file.host)
                                file.host = -1
                self.volumes.detach(token)
                self.desktop_input.generation += 1
                self.volume_reply(token)
            elif kind == "pointer-unit":
                self.display_pointer = tuple(max(0, min(float(value), 0.999999)) for value in values[:2])
                self.events.pointer(*self.pointer_position(), *values[2:4])
            elif kind == "display-mode":
                width, height = map(int, values)
                if not self.display_resize_supported or self.framebuffer.pending is not None or not valid_extent(width, height):
                    self.display_message(0x81, "rejected")
                    continue
                try:
                    self.framebuffer.stage(width, height)
                except (OSError, MemoryError):
                    self.display_message(0x81, "rejected")
            elif kind == "key":
                self.events.report([(1, int(values[0]), int(values[1]))])
            elif kind == "scroll":
                self.events.report([(2, 8, int(values[0]))])
            elif kind in ("frame", "frames", "text-enter"):
                frames = values[0] if kind == "frames" else [values if kind == "frame" else ("V", values[0])]
                for frame_type, text in frames:
                    if frame_type == "G":
                        self.desktop_input.locale = text
                    payload = text.encode()
                    if len(frame_type) == 1 and ord(frame_type) <= 255 and len(payload) <= 16384:
                        self.desktop_input.messages.extend(struct.pack("<2sBH", b"\xa5\x5a", ord(frame_type), len(payload)))
                        self.desktop_input.messages.extend(payload)
                        if kind == "text-enter":
                            # 先讓桌面讀完字元，再由 evdev 送出 Enter。
                            self.desktop_input.enter_after.append(self.desktop_input.consumed + len(self.desktop_input.messages))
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
        if interactive:
            # 更新率單位為毫赫茲，保留兩個畫面週期給這批輸入。
            self.interaction_until = time.monotonic() + 2_000 / (self.framebuffer.refresh or 60_000)

    def step(self, wait_host, observed, services, quantum=SLICE_INSTRUCTIONS):
        runnable_threads = 0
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
                    services[fd] = select.POLLIN
                    continue
                thread.frame_completion = None
                self.frame_snapshot_pending = False
            if self.pending_signals and self.dispatch_signal(thread):
                runnable_threads += 1
                if self.status is not None:
                    break
                continue
            child_wait = thread.child_wait
            if child_wait:
                child, _, pending = self.child_status(child_wait[0])
                if child is None and pending:
                    continue
            socket_wait = thread.socket_wait
            if socket_wait and not socket_wait.ready(self.files, observed):
                wake_at = min(wake_at, socket_wait.register(wait_host))
                continue
            now = time.monotonic()
            poll = thread.poll
            input_arrived = poll and (poll.generation != self.poll_generation or
                                      (not poll.event_driven and poll.input_generation != self.desktop_input.generation))
            if thread.runnable_at > now and not input_arrived and (
                    not poll or not poll.host or (poll.event_driven and poll.host.keys().isdisjoint(observed))):
                if poll:
                    poll.register(wait_host)
                wake_at = min(wake_at, thread.runnable_at)
                continue
            if poll:
                try:
                    expired = thread.runnable_at <= now
                    ready = self.poll_ready(poll, expired, observed=None if expired or input_arrived else observed)
                except UcError:
                    ready = -14
                except OSError as error:
                    ready = -linux_errno(error.errno or errno.EIO)
                if not ready and thread.runnable_at > now:
                    poll.generation = self.poll_generation
                    poll.input_generation = self.desktop_input.generation
                    poll.register(wait_host)
                    wake_at = min(wake_at, thread.runnable_at)
                    continue
            # 等候未結束時，裝置查詢只需要客體記憶體，毋須還原 ARM64 暫存器。
            self.uc.context_restore(thread.context)
            if child_wait:
                thread.child_wait = None
                result = self.invoke(self.wait_child, *child_wait)
                self.uc.reg_write(UC_ARM64_REG_X0, result & ((1 << 64) - 1))
            if socket_wait:
                thread.socket_wait = None
                result = self.invoke(socket_wait.resume) if self.files.get(socket_wait.fd) is socket_wait.file else -9
                if thread.socket_wait:
                    wake_at = min(wake_at, thread.socket_wait.register(wait_host))
                    continue
                self.uc.reg_write(UC_ARM64_REG_X0, result & ((1 << 64) - 1))
            if poll:
                if isinstance(poll, SelectWait):
                    thread.signal_mask = poll.original_mask
                thread.poll = None
                thread.runnable_at = 0
                self.uc.reg_write(UC_ARM64_REG_X0, ready & ((1 << 64) - 1))
            if thread.waiting:
                thread.waiting = 0
                self.uc.reg_write(UC_ARM64_REG_X0, (1 << 64) - 110)
            began = time.thread_time_ns()
            try:
                self.uc.emu_start(self.uc.reg_read(UC_ARM64_REG_PC), 0, count=quantum)
            finally:
                elapsed = time.thread_time_ns() - began
                self.cpu_ns += elapsed
                thread.cpu_ns += elapsed
            self.uc.context_update(thread.context)
            runnable_threads += 1
            if self.pending_exec:
                self.commit_exec()
                break
            if self.status is not None or self.stopped:
                break
        session = self.browser_session
        if (session and self.pid == session.server_pid and session.endpoint is not None
                and self.status is None and not self.stopped):
            try:
                session.advance(self)
            except Exception as error:
                print("apple_browser_failed", repr(error), file=self.diagnostics, flush=True)
                self.status = 127
        return runnable_threads, wake_at

    def dispatch_signal(self, thread):
        number = next((sig for sig in sorted(self.pending_signals)
                       if not thread.signal_mask & (1 << (sig - 1))), None)
        if number is None:
            return False
        self.pending_signals.remove(number)
        restore_mask = None
        if thread.socket_wait or thread.poll or thread.child_wait or thread.waiting or thread.runnable_at:
            self.uc.context_restore(thread.context)
            error = errno.EINTR
            if thread.poll:
                try:
                    if isinstance(thread.poll, SelectWait):
                        restore_mask = thread.poll.original_mask
                        thread.poll.update_timeout()
                    else:
                        thread.poll.finish(self.uc, (), None)
                except (UcError, OSError):
                    error = errno.EFAULT
            self.uc.reg_write(UC_ARM64_REG_X0, (1 << 64) - error)
            thread.socket_wait = thread.poll = thread.child_wait = None
            thread.waiting = thread.runnable_at = 0
        else:
            self.uc.context_restore(thread.context)
        try:
            if self.signals.deliver(number, 128, restore_mask=restore_mask):
                self.uc.context_update(thread.context)
                return True
        except UcError:
            number = 11
        self.exit_signal, self.status = number, 128 + number
        return True

    def run(self):
        os.set_blocking(self.control, False)
        registered = None
        observed = {}
        control_ready = True
        previous_background_threads = 0
        # 啟動時解壓、驗章與載入字型留下的大型空閒區，只在首次閒置時回收一次。
        relief = getattr(ctypes.CDLL(None), "malloc_zone_pressure_relief", None) if sys.platform == "darwin" else None
        while True:
            leader = self.processes[LEADER_PID]
            if leader.stopped:
                raise RuntimeError(leader.stopped)
            if leader.status is not None:
                return leader.status
            if control_ready:
                leader.read_control()
                if leader.status is not None:
                    return leader.status
            ran = False
            wait_host = {}
            services = {}
            wake_at = self.mesa.service_fences(services)
            leader.poll_app_library(services)
            quantum = SLICE_INSTRUCTIONS
            active_background_threads = 0
            for process in tuple(self.processes.values()):
                # 快照未完成時，只讓已核對翻頁協定的桌面執行緒繼續執行。
                if process is not leader and leader.frame_snapshot_pending:
                    continue
                if process.status is None:
                    try:
                        stepped, deadline = process.step(wait_host, observed, services, quantum)
                    except UcError:
                        if process.pid == LEADER_PID:
                            raise
                        process.exit_signal = 11
                        process.status = 139
                    else:
                        if process is leader:
                            # 桌面有工作時，依上一輪實際執行的背景執行緒數分配指令。
                            if stepped and previous_background_threads and leader.interaction_until:
                                if time.monotonic() < leader.interaction_until:
                                    quantum = SLICE_INSTRUCTIONS // (1 + previous_background_threads)
                                else:
                                    leader.interaction_until = 0.0
                        else:
                            active_background_threads += stepped
                        ran = ran or bool(stepped)
                        wake_at = min(wake_at, deadline)
                if process.pid != LEADER_PID and (process.status is not None or process.stopped):
                    self.retire(process)
                    ran = True
            previous_background_threads = active_background_threads
            timeout = 0
            if not ran:
                delay = None if wake_at == float("inf") else max(0, wake_at - time.monotonic())
                # 繪圖與應用程式庫在每輪自行收取通知，只在排程器要休眠時合併。
                for fd, events in services.items():
                    wait_host[fd] = wait_host.get(fd, 0) | events
                if not wait_host:
                    readable, _, _ = select.select([self.control], [], [], delay)
                    control_ready = bool(readable)
                    observed = {}
                    continue
                timeout = -1 if delay is None else min(2**31 - 1, int(delay * 1000 + 0.999))
            if wait_host:
                wait_host[self.control] = wait_host.get(self.control, 0) | select.POLLIN
                # 每輪只查詢一次共用的 Darwin 等候清單。交付前仍重驗就緒狀態，
                # 因為同一輪中另一執行緒可能先讀走資料。
                if wait_host != registered:
                    poller = host_poller(wait_host)
                    registered = wait_host
                if relief and (timeout < 0 or timeout >= 50):
                    relief.argtypes = (ctypes.c_void_p, ctypes.c_size_t)
                    relief.restype = ctypes.c_size_t
                    relief(None, 0)
                    relief = None
                    if timeout > 0:
                        timeout = max(0, int((wake_at - time.monotonic()) * 1000 + 0.999))
                observed = dict(poller.poll(timeout))
                control_ready = self.control in observed
            else:
                observed = {}
                control_ready = True

    def retire(self, process):
        pid = process.pid
        if process.stopped:
            print(f"PID {pid}: {process.stopped}", file=self.diagnostics, flush=True)
        session = process.browser_session
        if session and pid in (session.server_pid, session.chrome_pid):
            session.close()
            for member in self.processes.values():
                if member.browser_session is session and member is not process:
                    member.status = 0
        if pid == process.pid_ns.init:
            # init 結束後，其子樹不可再執行客體程式碼。
            for member in self.processes.values():
                if member is not process and process.pid_ns.contains(member.pid_ns):
                    member.queue_signal(9)
        code = process.exit_signal or (11 if process.stopped else (process.status & 255) << 8)
        process.close_process()
        del self.processes[pid]
        if process.ppid in self.processes:
            tty = process.terminal_context
            self.exited_children[process.ppid, pid] = ChildExit(code, tty.sid, tty.group)
            self.processes[process.ppid].queue_signal(17)
        for child in self.processes.values():
            if child.ppid == pid:
                reaper = process.pid_ns.init
                child.ppid = reaper if reaper != pid and reaper in self.processes else 1
                if child.terminal_context.parent_signal:
                    child.queue_signal(child.terminal_context.parent_signal)
        for parent, child in list(self.exited_children):
            if parent == pid:
                record = self.exited_children.pop((parent, child))
                reaper = process.pid_ns.init
                if reaper in self.processes:
                    self.exited_children[reaper, child] = record
                    self.processes[reaper].queue_signal(17)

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
        self.uc.hook_del(self.interrupt_hook)
        self.uc = None
        if os.getenv("AGENTICOS_PROFILE_FILE_MAPPING") == "1":
            print(f"linux_file_mmap pid={self.pid} direct_maps={self.direct_file_maps} "
                  f"direct_bytes={self.direct_file_map_bytes}", file=self.diagnostics, flush=True)
        for backing, _ in self.host_mappings:
            backing.release()
        self.host_mappings.clear()
        self.readonly_ranges.clear()
        self.graphics = None
        self.allocate_graphics = None
        self.stage_source = None
        self.graphics_transfer = None
        self.native_orb = None
        self.native_orb_mask = None
        self.graphics_children.clear()
        self.calls.clear()
        if self.pending_exec:
            self.pending_exec.close_process()
            self.pending_exec = None

    def shutdown(self):
        self.volumes.close()
        if self.app_library is not None:
            self.app_library.close()
        for process in tuple(self.processes.values()):
            if process.browser_session:
                process.browser_session.close()
            process.close_process()
        self.processes.clear()
        self.exited_children.clear()
        if self.framebuffer.pending is not None:
            self.framebuffer.finish(False)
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


def run_embedded(root, profile, control, wire, log, present, graphics, width, height, surface=0,
                 create_surface=None, open_webview=None, native_zone=None):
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
                                   present=present, graphics=graphics, width=width, height=height,
                                   surface=surface, create_surface=create_surface)
            process.open_webview = open_webview
            process.zone_env = device_time_zone(native=native_zone)
            prepare_guest(process.root, diagnostics)
            if sys.platform == "darwin" and os.environ.get("AGENTICOS_WAYDROID_HOME"):
                import waydroid
                try:
                    waydroid.prepare_desktop(process.root, width, height)
                except OSError as error:
                    print(f"保留客體字型與視窗設定 {error}", file=diagnostics)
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
    import copy
    import shutil
    import tarfile

    root = Path(target).resolve()

    def guest_member(member):
        if member.issym() and member.linkname.startswith("/"):
            # Linux 的絕對連結從該環境的根目錄起算。父目錄本身也可能是連結。
            parent = (root / member.name.lstrip("/")).parent.resolve()
            prefix = os.path.relpath(root, parent)
            member = copy.copy(member)
            member.linkname = posixpath.join(prefix, member.linkname.lstrip("/"))
        return member

    from runtime_archive import open_tar, members
    with open_tar(archive) as release:
        if hasattr(tarfile, "data_filter"):
            release.extractall(root, filter=lambda item, dest: tarfile.data_filter(guest_member(item), dest))
            return 0
        # Xcode 內嵌的 Python 3.9 沒有解包過濾器。只在新目錄中逐筆建立套件所需
        # 的檔案、目錄和符號連結，檢查實際父目錄，禁止覆寫、外部連結及特殊裝置。
        for item in members(release):
            member = guest_member(item)
            relative = Path(member.name.lstrip("/"))
            if ".." in relative.parts or not relative.parts and not member.isdir():
                raise ValueError("套件路徑無效")
            path = root / relative
            if not path.resolve().is_relative_to(root) or path.is_symlink():
                raise ValueError("套件路徑超出安裝目錄或覆寫連結")
            if member.isdir():
                path.mkdir(parents=True, exist_ok=True)
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            if member.issym():
                if not (path.parent / member.linkname).resolve().is_relative_to(root):
                    raise ValueError("套件連結超出安裝目錄")
                path.symlink_to(member.linkname)
            elif member.isfile():
                with release.extractfile(member) as source, path.open("xb") as output:
                    shutil.copyfileobj(source, output, 64 * 1024)
                    os.fchmod(output.fileno(), 0o600 | (member.mode & 0o755))
            else:
                raise ValueError("套件含未支援的檔案類型")
    return 0


def valid_extent(width, height):
    return 0 < width <= 4096 and 0 < height <= 4096 and width * height <= 4096 * 2160


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--width", type=int, default=1024)
    parser.add_argument("--height", type=int, default=768)
    parser.add_argument("--trace", action="store_true")
    parser.add_argument("arguments", nargs="+")
    args = parser.parse_args()
    if not valid_extent(args.width, args.height):
        parser.error("framebuffer 解析度超出支援範圍")
    print(f"display_framebuffer width={args.width} height={args.height}", file=sys.stderr)
    process = LinuxProcess(args.root, args.profile, args.trace, width=args.width, height=args.height)
    source = process.host_path(args.arguments[0])
    try:
        if args.arguments[0] == "/opt/agenticos/agenticos-desktop":
            prepare_guest(process.root, sys.stderr)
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
