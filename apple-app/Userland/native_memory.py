"""提供 ARM64 暫存器批次讀取與通過指令驗證的原生繪圖操作。"""

import ctypes
import hashlib
import json
import mmap
import os
import struct
import sys
import time
import tempfile
from contextlib import ExitStack, contextmanager
from functools import lru_cache
from pathlib import Path
from weakref import finalize

from desktop_profiles import lookup
from unicorn import UC_HOOK_CODE, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE, UcError
from unicorn.arm64_const import (UC_ARM64_REG_FP, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_X1,
                                UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4, UC_ARM64_REG_X5,
                                UC_ARM64_REG_X6, UC_ARM64_REG_X7, UC_ARM64_REG_X28)
from unicorn.unicorn_py3.unicorn import uclib, uc_mem_region


# 一次解碼整批區段，避免逐一建立 ctypes 物件。結構不同時沿用套件提供的迭代器。
_REGION = struct.Struct("@QQI4x")
_REGION_LAYOUT = (ctypes.sizeof(uc_mem_region) == _REGION.size and
                  [(name, kind, getattr(uc_mem_region, name).offset) for name, kind in uc_mem_region._fields_] ==
                  [("begin", ctypes.c_uint64, 0), ("end", ctypes.c_uint64, 8), ("perms", ctypes.c_uint32, 16)])


def memory_regions(uc):
    """傳回當下的 (起點、含尾端位址、權限)，不跨系統呼叫快取。"""
    if not _REGION_LAYOUT or not hasattr(uc, "_uch"):
        return list(uc.mem_regions())
    regions = ctypes.POINTER(uc_mem_region)()
    count = ctypes.c_uint32()
    status = uclib.uc_mem_regions(uc._uch, ctypes.byref(regions), ctypes.byref(count))
    if status:
        raise UcError(status)
    try:
        if not count.value:
            return []
        data = ctypes.string_at(regions, count.value * _REGION.size)
        return list(_REGION.iter_unpack(data))
    finally:
        uclib.uc_free(regions)


DIRECT_IO_MIN = 4096
ram_view = getattr(uclib, "uc_aos_ram_view", None)
if ram_view is not None:
    ram_view.argtypes = (ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint)
    ram_view.restype = ctypes.c_void_p

enable_linux_clocks = getattr(uclib, "uc_aos_enable_linux_clocks", None)
linux_clock_calls = getattr(uclib, "uc_aos_linux_clock_calls", None)
if enable_linux_clocks is not None:
    enable_linux_clocks.argtypes = (ctypes.c_void_p,)
    enable_linux_clocks.restype = None
    linux_clock_calls.argtypes = (ctypes.c_void_p,)
    linux_clock_calls.restype = ctypes.c_uint64

HOST_PAGE_SIZE = mmap.PAGESIZE
host_library = ctypes.CDLL(None)
try:
    host_copy = host_library.vm_copy
    task_port = ctypes.c_uint32.in_dll(host_library, "mach_task_self_").value
    host_copy.argtypes = (ctypes.c_uint32, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_size_t)
    host_copy.restype = ctypes.c_int
except (AttributeError, ValueError):
    host_copy = None

host_mincore = getattr(host_library, "mincore", None) if host_copy is not None else None
if host_mincore is not None:
    host_mincore.argtypes = (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p)
    host_mincore.restype = ctypes.c_int

host_map = host_unmap = None
if sys.platform in ("darwin", "ios"):
    host_map = getattr(host_library, "mmap", None)
    host_unmap = getattr(host_library, "munmap", None)
if host_map is not None and host_unmap is not None:
    host_map.argtypes = (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_int,
                         ctypes.c_int, ctypes.c_int64)
    host_map.restype = ctypes.c_void_p
    host_unmap.argtypes = (ctypes.c_void_p, ctypes.c_size_t)
    host_unmap.restype = ctypes.c_int


def map_unlinked_shared_file(fd, size):
    """只供已解除連結、可讀寫且由客體管理的共享暫存檔使用。"""
    protection = mmap.PROT_READ | mmap.PROT_WRITE
    if host_map is not None and host_unmap is not None and size > 0:
        # Darwin 的 Python 檔案映射會先同步磁碟。暫存區只需要跨程序可見。
        address = host_map(None, size, protection, mmap.MAP_SHARED, fd, 0)
        if address is None:
            host_unmap(address, size)
        elif address != ctypes.c_void_p(-1).value:
            try:
                region = (ctypes.c_ubyte * size).from_address(address)
                # 各程序的 Backing 持有同一物件，最後一個映射離開才歸還。
                release = finalize(region, host_unmap, address, size)
            except BaseException:
                host_unmap(address, size)
                raise
            release.atexit = False
            return region
    return mmap.mmap(fd, size, flags=mmap.MAP_SHARED, prot=protection)


_clone = getattr(ctypes.CDLL(None), "fclonefileat", None) if sys.platform in ("darwin", "ios") else None
if _clone:
    _clone.argtypes = (ctypes.c_int, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint32)


def snapshot_file(profile, fd, info, end):
    """同卷宗的私有快照，確認已解除連結後才可補零，絕不截短客體原檔。"""
    if _clone is None:
        return None
    try:
        with tempfile.TemporaryDirectory(dir=profile) as directory, ExitStack() as files:
            parent = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
            files.callback(os.close, parent)
            if _clone(fd, parent, b"image", 2):  # CLONE_NOOWNERCOPY
                return None
            flags = os.O_RDWR if end > info.st_size else os.O_RDONLY
            copy = os.open("image", flags | os.O_NOFOLLOW, dir_fd=parent)
            try:
                os.unlink("image", dir_fd=parent)
                snapshot = os.fstat(copy)
                current = os.fstat(fd)
                if (snapshot.st_nlink or snapshot.st_size != info.st_size or current.st_size != info.st_size
                        or current.st_mtime_ns != info.st_mtime_ns or current.st_ctime_ns != info.st_ctime_ns):
                    return None
                if end > snapshot.st_size:
                    os.ftruncate(copy, end)
                stream = os.fdopen(copy, "rb", buffering=0)
                copy = None
                return stream
            finally:
                if copy is not None:
                    os.close(copy)
    except (OSError, ValueError, NotImplementedError):
        return None


def private_segment(profile, fd, info, length, displacement, offset, size, *, frozen=False):
    """程式區段只對齊及清空邊界，保留原有的匿名記憶體備援。"""
    start = offset - displacement
    tail = length - displacement - size
    if (start < 0 or start % 4096 or not 0 <= tail < 4096
            or start + length > info.st_size):
        return None
    skip = start % mmap.ALLOCATIONGRANULARITY
    # 已在同一個快照上完成程式驗證時，所有區段沿用該快照。
    with ExitStack() as stack:
        if not frozen:
            stream = snapshot_file(profile, fd, info, start + length)
            if stream is None:
                return None
            fd = stack.enter_context(stream).fileno()
        try:
            mapping = mmap.mmap(fd, length + skip, flags=mmap.MAP_PRIVATE,
                                prot=mmap.PROT_READ | mmap.PROT_WRITE, offset=start - skip)
        except (OSError, MemoryError, ValueError, NotImplementedError):
            return None
    # LOAD 以外的頁首與頁尾須與匿名記憶體相同。只有這兩個邊界可能觸發寫入時複製。
    image = memoryview(mapping)[skip:]
    if displacement:
        image[:displacement] = bytes(displacement)
    if tail:
        image[-tail:] = bytes(tail)
    return image


class FileSnapshot:
    """每個客體映射使用獨立的私有寫入頁，未修改部分由宿主檔案快取管理。"""

    def __init__(self, file, length, offset):
        self.file = file
        self.length = length
        self.offset = offset

    def __len__(self):
        return self.length

    def mapping(self):
        try:
            return mmap.mmap(self.file.fileno(), self.length, flags=mmap.MAP_PRIVATE,
                             prot=mmap.PROT_READ | mmap.PROT_WRITE, offset=self.offset)
        except (OSError, MemoryError, ValueError, NotImplementedError):
            return None

    def close(self):
        self.file.close()


def clone_private_mapping(source):
    """複製匿名映射。回傳的私有頁可獨立寫入，也可在來源關閉後使用。"""
    if host_copy is None:
        return None
    try:
        target = mmap.mmap(-1, len(source), flags=mmap.MAP_PRIVATE,
                           prot=mmap.PROT_READ | mmap.PROT_WRITE)
    except (OSError, MemoryError):
        return None
    incoming = ctypes.addressof(ctypes.c_ubyte.from_buffer(source))
    outgoing = ctypes.addressof(ctypes.c_ubyte.from_buffer(target))
    if host_copy(task_port, incoming, len(source), outgoing) == 0:
        return target
    target.close()
    return None


def discard_private_pages(uc, address, length):
    """以未觸碰的匿名頁取代完整宿主頁，回傳實際處理的客體區間。"""
    if host_copy is None or ram_view is None or length < 3 * HOST_PAGE_SIZE:
        return None
    pointer = ram_view(uc._uch, address, length, UC_PROT_WRITE)
    if not pointer:
        return None
    prefix = -pointer % HOST_PAGE_SIZE
    amount = (length - prefix) // HOST_PAGE_SIZE * HOST_PAGE_SIZE
    # 小範圍在 Apple Silicon 會直接複製內容，為一、兩頁建立暫存映射反而多耗記憶體。
    if amount < 3 * HOST_PAGE_SIZE:
        return None
    # 沿用 fork 的 vm_copy。只取代引擎核准的可寫、不可執行範圍，不更動相鄰資料。
    try:
        with mmap.mmap(-1, amount, flags=mmap.MAP_PRIVATE,
                       prot=mmap.PROT_READ | mmap.PROT_WRITE) as empty:
            source = ctypes.addressof(ctypes.c_ubyte.from_buffer(empty))
            if host_copy(task_port, source, amount, pointer + prefix) == 0:
                return address + prefix, address + prefix + amount
    except (OSError, MemoryError):
        pass
    return None


def private_residency(uc, address, length, page):
    """將 Darwin 的常駐位元投影到客體頁面，共用同一宿主頁時一併回報。"""
    if host_mincore is None or ram_view is None or HOST_PAGE_SIZE % page:
        return None
    pointer = ram_view(uc._uch, address, length, UC_PROT_READ)
    if not pointer or pointer % page:
        return None
    offset = pointer % HOST_PAGE_SIZE
    count = (offset + length + HOST_PAGE_SIZE - 1) // HOST_PAGE_SIZE
    flags = (ctypes.c_ubyte * count)()
    if host_mincore(pointer - offset, offset + length, flags):
        return None
    ratio = HOST_PAGE_SIZE // page
    bits = bytearray(count * ratio)
    values = bytes(flag & 1 for flag in flags)
    for index in range(ratio):
        bits[index::ratio] = values
    return bits[offset // page:(offset + length) // page]


def snapshot_private_pages(source, destination, address, length):
    """在客體暫停期間，將完整宿主頁交給 Darwin 寫入時複製。"""
    if host_copy is None or ram_view is None or length < 4 * HOST_PAGE_SIZE:
        return False
    incoming = ram_view(source._uch, address, length, UC_PROT_READ)
    outgoing = ram_view(destination._uch, address, length, UC_PROT_WRITE)
    if not incoming or not outgoing or (incoming | outgoing | length) % HOST_PAGE_SIZE:
        return False
    return host_copy(task_port, incoming, length, outgoing) == 0


@contextmanager
def borrow_guest_buffers(uc, vectors, length, permission):
    views = []
    try:
        if ram_view is None or length < DIRECT_IO_MIN:
            yield None
            return
        for address, size in vectors:
            pointer = ram_view(uc._uch, address, size, permission)
            if not pointer:
                yield None
                return
            views.append(memoryview((ctypes.c_ubyte * size).from_address(pointer)).cast("B"))
        yield views
    finally:
        # 呼叫端在這次同步的原生 I/O 內使用客體位址。
        for view in views:
            view.release()


def copy_image_segment(uc, address, image, offset, size):
    """直接將已核對映像的區段交給 Unicorn，避免再建立一份 Python 切片。"""
    if not isinstance(image, bytes) or offset < 0 or size < 0 or offset + size > len(image):
        raise ValueError("ELF 區段超出映像")
    base = ctypes.cast(ctypes.c_char_p(image), ctypes.c_void_p).value
    source = ctypes.cast(base + offset, ctypes.POINTER(ctypes.c_char))
    status = uclib.uc_mem_write(uc._uch, address, source, size)
    if status:
        raise UcError(status, address, size)


class RegisterBatch:
    """重複讀取同一組 64 位元 ARM64 一般暫存器。每個工作階段各自持有緩衝區。"""

    def __init__(self, registers):
        registers = tuple(registers)
        if any(not (UC_ARM64_REG_X0 <= reg <= UC_ARM64_REG_X28 or reg in (UC_ARM64_REG_FP, UC_ARM64_REG_LR))
               for reg in registers):
            raise ValueError("批次緩衝區只接受 X0 至 X30 一般暫存器")
        count = len(registers)
        self.registers = (ctypes.c_int * count)(*registers)
        self.values = (ctypes.c_uint64 * count)()
        base = ctypes.addressof(self.values)
        stride = ctypes.sizeof(ctypes.c_uint64)
        self.pointers = (ctypes.c_void_p * count)(*(base + i * stride for i in range(count)))

    def read(self, uc):
        status = uclib.uc_reg_read_batch(uc._uch, self.registers, self.pointers, len(self.values))
        if status:
            raise UcError(status)
        return self.values[:]


class ImageBuffer(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p), ("height", ctypes.c_ulong),
                ("width", ctypes.c_ulong), ("rowBytes", ctypes.c_size_t)]


def copy_panel_prefix(guest, copy, dest, source, width, height, stride_address):
    """整批複製前幾列，最後一列交由原始指令設定回傳值、旗標及暫存器。"""
    if width < 256 or height < 3 or width * height > 128 * 1024 * 1024:
        return False
    stride_ptr = ram_view(guest, stride_address, 4, UC_PROT_READ)
    if not stride_ptr:
        return False
    stride = ctypes.c_uint32.from_address(stride_ptr).value
    extent = (height - 1) * stride + width
    if stride < width or extent > 128 * 1024 * 1024:
        return False
    length = width * height
    incoming = ram_view(guest, source, length, UC_PROT_READ)
    outgoing = ram_view(guest, dest, extent, UC_PROT_WRITE)
    if not incoming or not outgoing:
        return False
    if (incoming < outgoing + extent and outgoing < incoming + length or
            stride_ptr < outgoing + extent and outgoing < stride_ptr + 4):
        return False
    src = ImageBuffer(incoming, height - 1, width, width)
    dst = ImageBuffer(outgoing, height - 1, width, stride)
    return copy(ctypes.byref(src), ctypes.byref(dst), 1, 0) == 0


@lru_cache(maxsize=1)
def _acceleration_index(path, _revision):
    metadata = json.loads(path.read_text())
    former = metadata.pop("previous", {})
    profiles = [metadata, *former.values()]
    sizes = [profile.get("desktopBytes") for profile in profiles if "desktopSHA256" in profile]
    archived = metadata.pop("archivedSizes", {})
    sizes.extend(archived.values())
    lengths = frozenset(size for size in sizes if isinstance(size, int) and size > 0)
    return metadata, frozenset(former) | archived.keys(), lengths, None in sizes


@lru_cache(maxsize=8)
def _previous_acceleration(path, _revision, digest):
    return lookup(path, json.loads(path.read_text()), digest)


def accelerated_executable(stream, *, desktop=False, frozen=False):
    """完整索引優先。僅主桌面可在更新後，對同一份待載入映像逐項核對原生指令。"""
    path = Path(__file__).with_name("OrbBlitter.json")
    executable = None
    try:
        info = path.stat()
        revision = (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)
        current, previous, lengths, legacy = _acceleration_index(path, revision)
        size = os.fstat(stream.fileno()).st_size
        # 未記錄檔案大小的舊版來自僅支援 128 MiB 以下 ELF 的載入器。
        reference = current.get("desktopReference") if desktop and size <= 128 * 1024 * 1024 else None
        if not reference and size not in lengths and not (legacy and size <= 128 * 1024 * 1024):
            return None, {}
        def identify(image):
            digest = hashlib.sha256(image).hexdigest()
            if digest == current.get("desktopSHA256"):
                return current
            if digest in previous:
                metadata = _previous_acceleration(path, revision, digest)
                if digest == metadata.get("desktopSHA256") and metadata.get("desktopBytes", size) == size:
                    return metadata
            if reference:
                from desktop_acceleration import match_desktop
                return match_desktop(image, reference)
            return {}

        if frozen and size:
            # 快照已解除連結。完整摘要與逐項比對都直接讀取同一份映射，不再複製整份 ELF。
            try:
                mapping = mmap.mmap(stream.fileno(), size, access=mmap.ACCESS_READ)
            except (OSError, MemoryError, ValueError, NotImplementedError):
                pass
            else:
                with mapping:
                    return None, identify(mapping)
        executable = stream.read(size)
        return executable, identify(executable)
    except (OSError, ValueError, KeyError, TypeError, struct.error):
        pass
    return executable, {}

class BulkOperation(ctypes.Structure):
    _fields_ = [("code", ctypes.c_char_p), ("length", ctypes.c_size_t),
                ("calls", ctypes.c_uint64), ("bytes", ctypes.c_uint64), ("fill", ctypes.c_bool)]


class RectangleFill(ctypes.Structure):
    _fields_ = [("code", ctypes.c_char_p), ("length", ctypes.c_size_t),
                ("start", ctypes.c_uint64), ("resume", ctypes.c_uint64), ("width_offset", ctypes.c_uint64),
                ("calls", ctypes.c_uint64), ("bytes", ctypes.c_uint64)]


class EdgeClear(ctypes.Structure):
    _fields_ = [("code", ctypes.c_char_p), ("fill_code", ctypes.c_char_p),
                ("length", ctypes.c_size_t), ("fill_length", ctypes.c_size_t),
                ("start", ctypes.c_uint64), ("fill", ctypes.c_uint64), ("spans", ctypes.c_uint64),
                ("columns", ctypes.c_uint64), ("index", ctypes.c_uint64), ("tiles", ctypes.c_uint64),
                ("calls", ctypes.c_uint64), ("bytes", ctypes.c_uint64)]


class GlyphRow(ctypes.Structure):
    _fields_ = [("code", ctypes.c_char_p), ("length", ctypes.c_size_t),
                ("start", ctypes.c_uint64), ("resume", ctypes.c_uint64),
                ("calls", ctypes.c_uint64), ("bytes", ctypes.c_uint64)]


class CoverageBlend(ctypes.Structure):
    _fields_ = [("code", ctypes.c_char_p), ("length", ctypes.c_size_t), ("bar", ctypes.c_uint64),
                ("constants", ctypes.c_uint64 * 2), ("calls", ctypes.c_uint64), ("bytes", ctypes.c_uint64),
                ("quadrants", ctypes.c_bool), ("tail", ctypes.c_void_p)]


class NativeSubroutine(ctypes.Structure):
    _fields_ = [("code", ctypes.c_char_p), ("length", ctypes.c_size_t),
                ("calls", ctypes.c_uint64), ("bytes", ctypes.c_uint64)]


class GlyphSpan(NativeSubroutine):
    _fields_ = [("addresses", ctypes.c_uint64 * 2), ("values", ctypes.c_uint64 * 2)]


class EdgeSlot(NativeSubroutine):
    _fields_ = [(name, ctypes.c_uint64) for name in
                ("index", "columns", "slots", "tiles")]


class CoverageTail(EdgeSlot):
    _fields_ = [(name, ctypes.c_uint64) for name in ("edges", "count", "capacity", "bar", "resume")]


COVERAGE_LAYOUT = ("tx", "ty", "width", "height", "cw", "cx", "cy", "ch", "canvas", "display", "layerCount")


class CoverageEntry(NativeSubroutine):
    _fields_ = [("layout", ctypes.c_uint64), ("bar_height", ctypes.c_uint64), ("layout_length", ctypes.c_uint32),
                ("offsets", ctypes.c_uint32 * len(COVERAGE_LAYOUT)), ("tail", ctypes.c_void_p)]


class FontSource(ctypes.Structure):
    _fields_ = [("guest", ctypes.c_uint64), ("data", ctypes.c_char_p), ("length", ctypes.c_size_t)]


class FontBitmap(NativeSubroutine):
    _fields_ = [("sources", FontSource * 8)]


# AArch64 glibc 的 SIMD 複製、比對與 ZVA 填值實作。以入口特徵搜尋，完整函式摘要
# 符合才註冊。原生引擎每次執行前仍會核對實際指令及來源、目的頁權限。
_LIBC_BULK = (
    ("memcpy", bytes.fromhex("1f2003d52400028b0500028b5f0002f1"), 316,
     "d53db6732487d09270dcd3f3095c410f4d2719ee5237ce4122cc9e69d9c6032b"),
    ("memset", bytes.fromhex("1f2003d5200c014e5f4000f1a3010054"), 272,
     "0e5981a339bf885442ec0082a88f7fd9685de987547070cd1b5623d7698527e3"),
    ("memcmp", bytes.fromhex("1f2003d55f4000f143050054031440a9"), 456,
     "aedd988e03163d9b148821683155901084f5c82ff3b4d8fc15a2f59f1a5c77cc"),
)


class NativeMemory:
    def __init__(self):
        self.operations = {}
        self.library_bulk = {}
        self.graphics_hooks = {}
        self.approved_fonts = {}
        self.coverage_tail = None

    def register_font(self, path, address, data):
        approved = self.approved_fonts.get(path)
        if not approved or len(data) != approved["length"]:
            return
        source = self.operations["font_bitmap"][1].sources
        slot = tuple(self.approved_fonts).index(path)
        if hashlib.sha256(data).hexdigest() == approved["sha256"]:
            if isinstance(data, memoryview):
                # ctypes 的指標持有快照，直到該字型被換掉或原生操作解除註冊。
                data_ptr = ctypes.cast((ctypes.c_char * len(data)).from_buffer(data), ctypes.c_char_p)
                source[slot] = FontSource(address, data_ptr, len(data))
            else:
                source[slot] = FontSource(address, data, len(data))

    def install_font_bitmap(self, uc, metadata):
        fonts = metadata.get("fonts", {})
        if isinstance(fonts, dict) and 0 < len(fonts) <= 8:
            if self.install_native_subroutine(uc, metadata, "font_bitmap", FontBitmap):
                self.approved_fonts = fonts

    @staticmethod
    def verified_coverage_tail(uc, metadata):
        try:
            entry = metadata["entry"]
            code = next(bytes.fromhex(block["code"]) for block in metadata["code"] if block["entry"] == entry)
            if uc.mem_read(entry, len(code)) != code:
                return None
            addresses = tuple(metadata["addresses"][name] for name, _ in EdgeSlot._fields_ + CoverageTail._fields_)
            return CoverageTail(code, len(code), 0, 0, *addresses)
        except (KeyError, StopIteration, ValueError, UcError):
            return None

    def install_resolved_coverage(self, uc, metadata):
        try:
            fields = EdgeSlot._fields_ + CoverageTail._fields_
            args = tuple(metadata["addresses"][name] for name, _ in fields)
        except KeyError:
            return
        return self.install_native_subroutine(uc, metadata, "resolved_coverage", CoverageTail, args)

    def install_edge_slot(self, uc, metadata):
        try:
            addresses = tuple(metadata["addresses"][name] for name, _ in EdgeSlot._fields_)
        except KeyError:
            return
        return self.install_native_subroutine(uc, metadata, "edge_slot", EdgeSlot, addresses)

    def install_glyph_span(self, uc, metadata):
        try:
            entry = metadata["entry"]
            constants = [(block["entry"], bytes.fromhex(block["code"]))
                         for block in metadata["code"] if block["entry"] != entry]
            if len(constants) > 2 or any(len(value) != 8 for _, value in constants):
                return
            addresses = (ctypes.c_uint64 * 2)(*(address for address, _ in constants))
            values = (ctypes.c_uint64 * 2)(*(int.from_bytes(value, "little") for _, value in constants))
        except (KeyError, TypeError, ValueError):
            return
        return self.install_native_subroutine(uc, metadata, "glyph_span", GlyphSpan, (addresses, values))

    def install_native_subroutine(self, uc, metadata, name, operation_type=NativeSubroutine, arguments=()):
        install = getattr(uclib, f"uc_aos_{name}_install", None)
        if not install:
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(operation_type)]
        install.restype = ctypes.c_int
        try:
            entry = metadata["entry"]
            blocks = [(block["entry"], bytes.fromhex(block["code"])) for block in metadata["code"]]
            if not blocks or any(not code or uc.mem_read(address, len(code)) != code for address, code in blocks):
                return
            body = next(code for address, code in blocks if address == entry)
            operation = operation_type(body, len(body), 0, 0, *arguments)
            # ctypes 子類的陣列欄位可能覆用父類欄位的引用槽。由 hook 紀錄保留指令資料。
            operation.verified_code = body
            handle = ctypes.c_size_t()
            if not install(uc._uch, ctypes.byref(handle), entry, ctypes.byref(operation)):
                self.operations[name] = (handle.value, operation)
                return True
        except (KeyError, StopIteration, ValueError, UcError):
            return

    def map_library(self, uc, address, data):
        if os.getenv("AGENTICOS_INTERPRETED_MEMORY") == "1":
            return
        found = {}
        for name, prefix, size, digest in _LIBC_BULK:
            if name in self.operations:
                continue
            offset = 0
            # 多種實作可共用入口指令，限制候選數量以免異常映射耗盡搜尋時間。
            for _ in range(64):
                offset = data.find(prefix, offset)
                if offset < 0:
                    break
                body = data[offset:offset + size]
                if not offset % 4 and len(body) == size and hashlib.sha256(body).hexdigest() == digest:
                    found[name] = {"entry": address + offset, "code": body.hex()}
                    break
                offset += len(prefix)
        if found:
            self.install(uc, found, library=True)

    def install(self, uc, metadata, *, library=False):
        install = getattr(uclib, "uc_aos_bulk_install", None)
        if not install or os.getenv("AGENTICOS_INTERPRETED_MEMORY") == "1":
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(BulkOperation)]
        install.restype = ctypes.c_int
        for name in ("memcpy", "memset", "memcmp"):
            try:
                if name in self.operations:
                    continue
                candidate = metadata[name]
                address = candidate["entry"]
                code = bytes.fromhex(candidate["code"])
                register = install
                if name == "memcmp":
                    # 長區塊入口位於函式內部，僅允許已識別的 libc 版本。舊引擎照常直譯。
                    register = getattr(uclib, "uc_aos_compare_install", None)
                    if not library or not register or not any(
                            op == name and len(code) == size and hashlib.sha256(code).hexdigest() == digest
                            for op, _, size, digest in _LIBC_BULK):
                        continue
                    register.argtypes = install.argtypes
                    register.restype = install.restype
                if not code or uc.mem_read(address, len(code)) != code:
                    continue
                operation = BulkOperation(code, len(code), 0, 0, name == "memset")
                handle = ctypes.c_size_t()
                if not register(uc._uch, ctypes.byref(handle), address, ctypes.byref(operation)):
                    self.operations[name] = (handle.value, operation)
                    if library:
                        self.library_bulk[name] = candidate
            except (KeyError, ValueError, UcError):
                continue

    def install_source_loop(self, uc, loop, memcpy, stage):
        if ram_view is None or "memcpy" not in self.operations:
            return
        code = [(item["entry"], bytes.fromhex(item["code"])) for item in (*loop["code"], memcpy)]
        if any(not body or uc.mem_read(pc, len(body)) != body for pc, body in code):
            return
        entry = loop["entry"]
        registers = RegisterBatch([UC_ARM64_REG_X0 + i for i in (8, 23, 28, 24, 25)] + [UC_ARM64_REG_FP])
        totals = {"calls": 0, "ns": 0, "reused": 0, "written": 0}

        def batch(guest, _address, _size, _data):
            width, layers, known, target, source, fp = registers.read(guest)
            if (layers & 0xffffffff and not (known & 1)) or not 64 <= width <= 1 << 20:
                return
            protected = []
            for pc, body in code:
                direct = ram_view(guest._uch, pc, len(body), UC_PROT_EXEC)
                if not direct or ctypes.string_at(direct, len(body)) != body:
                    return
                protected.append((direct, len(body)))
            # 客體每列重讀 stack、tile 與 frame。所有欄位須可直接讀取且不與輸出重疊。
            stack = guest.reg_read(UC_ARM64_REG_SP)
            if fp < 48 or stack > (1 << 64) - 64:
                return
            slots = ram_view(guest._uch, stack + 48, 16, UC_PROT_READ)
            frame_slot = ram_view(guest._uch, fp - 48, 8, UC_PROT_READ)
            if not slots or not frame_slot:
                return
            tile_address = ctypes.c_uint64.from_address(slots).value
            if tile_address > (1 << 64) - 16:
                return
            shape = ram_view(guest._uch, tile_address + 8, 8, UC_PROT_READ)
            frame_address = ctypes.c_uint64.from_address(frame_slot).value
            pitch = ram_view(guest._uch, frame_address, 4, UC_PROT_READ)
            if not shape or not pitch:
                return
            current_width, height = (ctypes.c_uint32 * 2).from_address(shape)
            stride = ctypes.c_uint32.from_address(pitch).value * 4
            if current_width != width or height < 3 or stride < width * 4:
                return
            width *= 4
            length, extent = height * width, (height - 1) * stride + width
            if extent > 128 * 1024 * 1024:
                return
            src = ram_view(guest._uch, source, extent, UC_PROT_READ)
            dst = ram_view(guest._uch, target, length, UC_PROT_READ | UC_PROT_WRITE)
            protected.extend(((src, extent), (slots, 16), (frame_slot, 8), (shape, 8), (pitch, 4)))
            if not src or not dst or any(p < dst + length and dst < p + n for p, n in protected):
                return
            start = time.monotonic_ns()
            staged = stage((ctypes.c_ubyte * extent).from_address(src),
                           (ctypes.c_ubyte * length).from_address(dst), width, stride, height - 1)
            if staged is None:
                return
            totals["calls"] += 1
            totals["ns"] += time.monotonic_ns() - start
            # 舊版只回傳變更列數，新版同時回傳實際寫入的位元組數。
            written = staged[1] if isinstance(staged, tuple) else staged * width
            totals["reused"] += (height - 1) * width - written
            totals["written"] += written
            # 最後一列照原始指令處理，保留 memcpy 的副作用、條件旗標與返回位址。
            guest.reg_write_batch(((UC_ARM64_REG_X0 + 21, height - 1), (UC_ARM64_REG_X0 + 24, target + (height - 1) * width),
                                   (UC_ARM64_REG_X0 + 25, source + (height - 1) * stride)))
            guest.reg_write(UC_ARM64_REG_PC, entry + 4)

        hook = uc.hook_add(UC_HOOK_CODE, batch, begin=entry, end=entry)
        self.graphics_hooks[f"source_rows_{entry:x}"] = hook, totals

    def install_panel_rows(self, uc, loops, memcpy):
        if ram_view is None or "memcpy" not in self.operations:
            return
        try:
            copy = ctypes.CDLL("/System/Library/Frameworks/Accelerate.framework/Accelerate").vImageCopyBuffer
            copy.argtypes = [ctypes.POINTER(ImageBuffer), ctypes.POINTER(ImageBuffer), ctypes.c_size_t, ctypes.c_uint32]
            copy.restype = ctypes.c_long
        except (OSError, AttributeError):
            return
        for loop in loops:
            self.install_panel_loop(uc, loop, memcpy, copy)

    def install_panel_loop(self, uc, loop, memcpy, copy):
        entry = loop["entry"]
        verified = [(item["entry"], bytes.fromhex(item["code"])) for item in (loop, memcpy)]
        if any(not code or uc.mem_read(pc, len(code)) != code for pc, code in verified):
            return
        def register(name):
            return UC_ARM64_REG_X0 + loop[name]
        registers = RegisterBatch(register(key) for key in ("dest", "source", "width", "height", "strideBase"))
        index, source_reg = register("index"), register("source")
        timing = {"calls": 0, "ns": 0}

        def batch(guest, _address, _size, _data):
            for pc, code in verified:
                mapped = ram_view(guest._uch, pc, len(code), UC_PROT_EXEC)
                if not mapped or ctypes.string_at(mapped, len(code)) != code:
                    return
            dest, source, width, height, base = registers.read(guest)
            stride_address = base + loop["strideOffset"]
            if stride_address >= 1 << 64:
                return
            start = time.monotonic_ns()
            if copy_panel_prefix(guest._uch, copy, dest, source, width, height, stride_address):
                timing["calls"] += 1
                timing["ns"] += time.monotonic_ns() - start
                guest.reg_write_batch(((index, height - 1), (source_reg, source + width * (height - 1))))
                guest.reg_write(UC_ARM64_REG_PC, entry + 4)

        hook = uc.hook_add(UC_HOOK_CODE, batch, begin=entry, end=entry)
        self.graphics_hooks[f"panel_rows_{entry:x}"] = hook, timing

    def install_rectangle(self, uc, metadata, name="rectangle_fill"):
        symbol = "uc_aos_rectangle_register_install" if "colorRegister" in metadata else "uc_aos_rectangle_install"
        install = getattr(uclib, symbol, None)
        if not install or (name == "rectangle_fill" and os.getenv("AGENTICOS_INTERPRETED_RECTANGLE") == "1"):
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(RectangleFill)]
        install.restype = ctypes.c_int
        try:
            start = metadata["start"]
            code = bytes.fromhex(metadata["code"])
            if not code or uc.mem_read(start, len(code)) != code:
                return
            operation = RectangleFill(code, len(code), start, metadata["resume"], metadata["widthOffset"], 0, 0)
            handle = ctypes.c_size_t()
            if not install(uc._uch, ctypes.byref(handle), metadata["entry"], ctypes.byref(operation)):
                self.operations[name] = (handle.value, operation)
        except (KeyError, ValueError, UcError):
            return

    def install_edge_clear(self, uc, metadata):
        install = getattr(uclib, "uc_aos_edge_clear_install", None)
        if not install:
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(EdgeClear)]
        install.restype = ctypes.c_int
        try:
            start, fill = metadata["start"], metadata["memset"]["entry"]
            code, fill_code = bytes.fromhex(metadata["code"]), bytes.fromhex(metadata["memset"]["code"])
            if uc.mem_read(start, len(code)) != code or uc.mem_read(fill, len(fill_code)) != fill_code:
                return
            operation = EdgeClear(code, fill_code, len(code), len(fill_code), start, fill, metadata["spans"],
                                  metadata["columns"], metadata["index"], metadata["tiles"], 0, 0)
            handle = ctypes.c_size_t()
            if not install(uc._uch, ctypes.byref(handle), ctypes.byref(operation)):
                self.operations["edge_clear"] = (handle.value, operation)
        except (KeyError, ValueError, UcError):
            return

    def install_glyph_row(self, uc, metadata, name="glyph_row"):
        self.install_pixel_row(uc, metadata, name, "uc_aos_glyph_row_install")

    def install_pixel_row(self, uc, metadata, name, symbol):
        install = getattr(uclib, symbol, None)
        if not install:
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(GlyphRow)]
        install.restype = ctypes.c_int
        try:
            start = metadata["start"]
            code = bytes.fromhex(metadata["code"])
            if not code or uc.mem_read(start, len(code)) != code:
                return
            operation = GlyphRow(code, len(code), start, metadata["resume"], 0, 0)
            handle = ctypes.c_size_t()
            if not install(uc._uch, ctypes.byref(handle), metadata["entry"], ctypes.byref(operation)):
                self.operations[name] = (handle.value, operation)
        except (KeyError, ValueError, UcError):
            return

    def install_coverage(self, uc, metadata, tail=None):
        install = getattr(uclib, "uc_aos_coverage_install", None)
        if not install:
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(CoverageBlend)]
        install.restype = ctypes.c_int
        combined = self.verified_coverage_tail(uc, tail) if tail else None
        for name in ("coverage_pixel", "coverage_quadrants"):
            try:
                candidate = metadata[name]
                entry = candidate["entry"]
                code = bytes.fromhex(candidate["code"])
                if not code or uc.mem_read(entry, len(code)) != code:
                    continue
                constants = (ctypes.c_uint64 * 2)(*candidate.get("constants", (0, 0)))
                operation = CoverageBlend(code, len(code), candidate.get("bar", 0), constants,
                                          0, 0, name == "coverage_quadrants")
                if name == "coverage_pixel" and combined is not None:
                    operation.tail = ctypes.addressof(combined)
                handle = ctypes.c_size_t()
                if not install(uc._uch, ctypes.byref(handle), entry, ctypes.byref(operation)):
                    self.operations[name] = (handle.value, operation)
                    if operation.tail:
                        self.coverage_tail = combined
            except (KeyError, ValueError, UcError):
                continue

    def install_coverage_entry(self, uc, metadata, name="coverage_entry"):
        if self.coverage_tail is None:
            return
        try:
            offsets = (ctypes.c_uint32 * len(COVERAGE_LAYOUT))(*(metadata["offsets"][key] for key in COVERAGE_LAYOUT))
            args = (metadata["layout"], metadata["barHeight"], metadata["length"], offsets,
                    ctypes.addressof(self.coverage_tail))
        except (KeyError, TypeError, ValueError):
            return
        return self.install_native_subroutine(uc, metadata, name, CoverageEntry, args)

    def install_damage(self, uc, metadata, compare):
        inputs = (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X4,
                  UC_ARM64_REG_X5, UC_ARM64_REG_X6)
        if metadata.get("layerUpdate"):
            inputs += (UC_ARM64_REG_X3, UC_ARM64_REG_X7)
        self.install_graphics(uc, metadata, compare, "damage", inputs, (UC_ARM64_REG_X0, UC_ARM64_REG_X1))

    def install_layer_row(self, uc, damage, callback):
        # 只接受已核對圖層重繪函式及其向量常數的版本。舊版由桌面自行建立索引。
        entry = damage.get("layerRowEntry")
        if not entry or not damage.get("layerRedraw"):
            return
        rows = [part for part in damage.get("code", ()) if part.get("entry") == entry]
        if len(rows) != 1:
            return
        metadata = {"entry": entry, "code": rows, "constants": damage.get("constants", ())}
        pair = (UC_ARM64_REG_X0, UC_ARM64_REG_X1)
        self.install_graphics(uc, metadata, callback, "layer_row", pair, pair)

    def install_orb_mask(self, uc, metadata, rebuild):
        inputs = (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4)
        self.install_graphics(uc, metadata, rebuild, "orb_mask", inputs, (UC_ARM64_REG_X0,))

    def install_graphics(self, uc, metadata, callback, name, inputs, outputs):
        view = ram_view
        if view is None:
            return
        try:
            entry = metadata["entry"]
            code = tuple((segment["entry"], bytes.fromhex(segment["code"])) for segment in metadata["code"])
            constants = tuple((segment["entry"], bytes.fromhex(segment["code"])) for segment in metadata.get("constants", ()))
            if not code or any(not data or uc.mem_read(address, len(data)) != data for address, data in code + constants):
                return
            resolver = ctypes.cast(view, ctypes.c_void_p).value
            registers = RegisterBatch((*inputs, UC_ARM64_REG_LR))
            timing = {"calls": 0, "ns": 0}

            def graphics_hook(guest, _address, _size, _data):
                for address, data in code:
                    mapped = view(guest._uch, address, len(data), UC_PROT_EXEC)
                    if not mapped or ctypes.string_at(mapped, len(data)) != data:
                        return
                for address, data in constants:
                    mapped = view(guest._uch, address, len(data), UC_PROT_READ)
                    if not mapped or ctypes.string_at(mapped, len(data)) != data:
                        return
                *parameters, resume = registers.read(guest)
                if metadata.get("layerRedraw"):
                    parameters.append(True)
                start = time.monotonic_ns()
                result = callback(resolver, guest._uch.value, *parameters)
                if result is not None:
                    timing["calls"] += 1
                    timing["ns"] += time.monotonic_ns() - start
                    guest.reg_write_batch(tuple(zip(outputs, result)))
                    # 此版 TCI 只有單筆 PC 寫入會讓離開指令區塊時保留新 PC。
                    guest.reg_write(UC_ARM64_REG_PC, resume)

            hook = uc.hook_add(UC_HOOK_CODE, graphics_hook, begin=entry, end=entry)
            self.graphics_hooks[name] = hook, timing
        except (KeyError, ValueError, UcError):
            return

    def close(self, uc, diagnostics):
        for name, (hook, timing) in self.graphics_hooks.items():
            uc.hook_del(hook)
            if "reused" in timing:
                print(f"native_source_transfer reused_bytes={timing['reused']} written_bytes={timing['written']}",
                      file=diagnostics, flush=True)
            print(f"native_{name} calls={timing['calls']} cpu_ms={timing['ns'] / 1_000_000:.3f}",
                  file=diagnostics, flush=True)
        self.graphics_hooks.clear()
        for name, (hook, operation) in self.operations.items():
            uclib.uc_hook_del(uc._uch, hook)
            print(f"native_bulk_memory operation={name} calls={operation.calls} bytes={operation.bytes}",
                  file=diagnostics, flush=True)
        self.approved_fonts.clear()
        self.operations.clear()
        self.library_bulk.clear()
        if self.coverage_tail is not None:
            print(f"native_bulk_memory operation=coverage_tail calls={self.coverage_tail.calls} bytes={self.coverage_tail.bytes}",
                  file=diagnostics, flush=True)
            self.coverage_tail = None
