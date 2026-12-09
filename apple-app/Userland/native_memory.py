"""提供 ARM64 暫存器批次讀取與通過指令驗證的原生繪圖操作。"""

import ctypes
import hashlib
import json
import mmap
import os
import time
from contextlib import contextmanager
from pathlib import Path

from unicorn import UC_HOOK_CODE, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE, UcError
from unicorn.arm64_const import (UC_ARM64_REG_FP, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X1,
                                UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4, UC_ARM64_REG_X5,
                                UC_ARM64_REG_X6, UC_ARM64_REG_X28)
from unicorn.unicorn_py3.unicorn import uclib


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
try:
    host_library = ctypes.CDLL(None)
    host_copy = host_library.vm_copy
    task_port = ctypes.c_uint32.in_dll(host_library, "mach_task_self_").value
    host_copy.argtypes = (ctypes.c_uint32, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_size_t)
    host_copy.restype = ctypes.c_int
except (AttributeError, ValueError):
    host_copy = None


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


def apple_acceleration(executable):
    try:
        metadata = json.loads(Path(__file__).with_name("OrbBlitter.json").read_text())
        digest = hashlib.sha256(executable).hexdigest()
        if digest != metadata.get("desktopSHA256"):
            metadata = metadata.get("previous", {}).get(digest, {})
        if digest == metadata.get("desktopSHA256"):
            return metadata
    except (OSError, ValueError):
        pass
    return {}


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


class NativeMemory:
    def __init__(self):
        self.operations = {}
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

    def install(self, uc, metadata):
        install = getattr(uclib, "uc_aos_bulk_install", None)
        if not install or os.getenv("AGENTICOS_INTERPRETED_MEMORY") == "1":
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(BulkOperation)]
        install.restype = ctypes.c_int
        for name in ("memcpy", "memset"):
            try:
                candidate = metadata[name]
                address = candidate["entry"]
                code = bytes.fromhex(candidate["code"])
                if not code or uc.mem_read(address, len(code)) != code:
                    continue
                operation = BulkOperation(code, len(code), 0, 0, name == "memset")
                handle = ctypes.c_size_t()
                if not install(uc._uch, ctypes.byref(handle), address, ctypes.byref(operation)):
                    self.operations[name] = (handle.value, operation)
            except (KeyError, ValueError, UcError):
                continue

    def install_rectangle(self, uc, metadata, name="rectangle_fill"):
        install = getattr(uclib, "uc_aos_rectangle_install", None)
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
        install = getattr(uclib, "uc_aos_glyph_row_install", None)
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

    def install_coverage_entry(self, uc, metadata):
        if self.coverage_tail is None:
            return
        try:
            offsets = (ctypes.c_uint32 * len(COVERAGE_LAYOUT))(*(metadata["offsets"][key] for key in COVERAGE_LAYOUT))
            args = (metadata["layout"], metadata["barHeight"], metadata["length"], offsets,
                    ctypes.addressof(self.coverage_tail))
        except (KeyError, TypeError, ValueError):
            return
        return self.install_native_subroutine(uc, metadata, "coverage_entry", CoverageEntry, args)

    def install_damage(self, uc, metadata, compare):
        inputs = (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X4,
                  UC_ARM64_REG_X5, UC_ARM64_REG_X6)
        self.install_graphics(uc, metadata, compare, "damage", inputs, (UC_ARM64_REG_X0, UC_ARM64_REG_X1))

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
            if not code or any(not data or uc.mem_read(address, len(data)) != data for address, data in code):
                return
            resolver = ctypes.cast(view, ctypes.c_void_p).value
            registers = RegisterBatch((*inputs, UC_ARM64_REG_LR))
            timing = {"calls": 0, "ns": 0}

            def graphics_hook(guest, _address, _size, _data):
                for address, data in code:
                    mapped = view(guest._uch, address, len(data), UC_PROT_EXEC)
                    if not mapped or ctypes.string_at(mapped, len(data)) != data:
                        return
                *parameters, resume = registers.read(guest)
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
            print(f"native_{name} calls={timing['calls']} cpu_ms={timing['ns'] / 1_000_000:.3f}",
                  file=diagnostics, flush=True)
        self.graphics_hooks.clear()
        for name, (hook, operation) in self.operations.items():
            uclib.uc_hook_del(uc._uch, hook)
            print(f"native_bulk_memory operation={name} calls={operation.calls} bytes={operation.bytes}",
                  file=diagnostics, flush=True)
        self.approved_fonts.clear()
        self.operations.clear()
        if self.coverage_tail is not None:
            print(f"native_bulk_memory operation=coverage_tail calls={self.coverage_tail.calls} bytes={self.coverage_tail.bytes}",
                  file=diagnostics, flush=True)
            self.coverage_tail = None
