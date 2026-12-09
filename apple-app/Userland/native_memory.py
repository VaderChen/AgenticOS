"""提供 ARM64 暫存器批次讀取與通過指令驗證的原生繪圖操作。"""

import ctypes
import hashlib
import json
import os
import time
from pathlib import Path

from unicorn import UC_HOOK_CODE, UC_PROT_EXEC, UcError
from unicorn.arm64_const import (UC_ARM64_REG_FP, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X1,
                                UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4, UC_ARM64_REG_X5,
                                UC_ARM64_REG_X6, UC_ARM64_REG_X28)
from unicorn.unicorn_py3.unicorn import uclib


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
        if hashlib.sha256(executable).hexdigest() == metadata.get("desktopSHA256"):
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
                ("quadrants", ctypes.c_bool)]


class NativeMemory:
    def __init__(self):
        self.operations = {}
        self.graphics_hooks = {}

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

    def install_glyph_row(self, uc, metadata):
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
                self.operations["glyph_row"] = (handle.value, operation)
        except (KeyError, ValueError, UcError):
            return

    def install_coverage(self, uc, metadata):
        install = getattr(uclib, "uc_aos_coverage_install", None)
        if not install:
            return
        install.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_uint64,
                            ctypes.POINTER(CoverageBlend)]
        install.restype = ctypes.c_int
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
                handle = ctypes.c_size_t()
                if not install(uc._uch, ctypes.byref(handle), entry, ctypes.byref(operation)):
                    self.operations[name] = (handle.value, operation)
            except (KeyError, ValueError, UcError):
                continue

    def install_damage(self, uc, metadata, compare):
        inputs = (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X4,
                  UC_ARM64_REG_X5, UC_ARM64_REG_X6)
        self.install_graphics(uc, metadata, compare, "damage", inputs, (UC_ARM64_REG_X0, UC_ARM64_REG_X1))

    def install_orb_mask(self, uc, metadata, rebuild):
        inputs = (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4)
        self.install_graphics(uc, metadata, rebuild, "orb_mask", inputs, (UC_ARM64_REG_X0,))

    def install_graphics(self, uc, metadata, callback, name, inputs, outputs):
        view = getattr(uclib, "uc_aos_ram_view", None)
        if not view:
            return
        view.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint]
        view.restype = ctypes.c_void_p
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
        self.operations.clear()
