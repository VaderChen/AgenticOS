"""將 AgenticOS 的圖形工作程序 ABI 接到同一個 App 內的 Metal。"""

import ctypes
import mmap
import os
import struct
from collections import deque

from unicorn import UC_HOOK_CODE, UC_PROT_READ, UC_PROT_WRITE, UcError
from unicorn.arm64_const import (UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X1,
                                UC_ARM64_REG_X2, UC_ARM64_REG_X3, UC_ARM64_REG_X4, UC_ARM64_REG_X5,
                                UC_ARM64_REG_X11, UC_ARM64_REG_X22)

from native_memory import RegisterBatch


MAX_TRANSFER = 3 * 4096 * 2160 * 4
FRAME_REQUEST = struct.Struct("<26I")
UI_BATCH_CAPABILITY = 1
BATCH_SHARED_BYTE, LEGACY_BATCH_SHARED = 248, 0x71
LARGE_BATCH_BYTE, LARGE_BATCH_EXTENSION = 242, 0xB9
WALLPAPER_UPLOAD_BYTE, WALLPAPER_UPLOAD_EXTENSION = 224, 0x75
THEME_SHARE_BYTE, THEME_SHARE_EXTENSION = 214, 0x74
WALLPAPER_SHARE_BYTE, WALLPAPER_SHARE_EXTENSION = 222, 0x53
DMA_PANEL, DMA_PANEL_BYTE, DMA_PANEL_EXTENSION = 20, 220, 0x94
UI_PANEL, UI_PANEL_BYTE = 23, 210
UI_PANEL_BATCH, UI_PANEL_BATCH_BYTE = 24, 208


class GraphicsTransfer:
    def __init__(self, allocate=None):
        self.allocate = allocate
        self.buffer = None
        self.capacity = 0
        self.size = 0
        self.mapping = None
        self.address = 0

    def resize(self, size):
        if self.address or not 0 < size <= MAX_TRANSFER:
            return -22
        self.size = size
        return 0

    def map(self, length):
        if self.address or not self.size or not 0 < length <= self.size + 4095:
            return 0
        aligned = (length + mmap.PAGESIZE - 1) & -mmap.PAGESIZE
        native = self.allocate(aligned) if self.allocate else None
        if native is None:
            self.mapping = mmap.mmap(-1, aligned)
            self.address = ctypes.addressof(ctypes.c_char.from_buffer(self.mapping))
        else:
            # 持有 Metal 緩衝區直到 Linux 最後一段映射解除。
            self.buffer, self.address = native
        self.capacity = aligned
        return self.address

    def close(self):
        if self.mapping is not None:
            self.mapping.close()
            self.mapping = None
        self.buffer = None
        self.capacity = 0
        self.address = 0


class GraphicsSocket:
    def __init__(self, transfer, render, nonblocking=False, *, theme_glass=False, wallpaper_upload=False,
                 wallpaper_share=False, framebuffer=None, extensions=None):
        self.transfer = transfer
        self.render = render
        self.nonblocking = nonblocking
        self.theme_glass = theme_glass
        self.wallpaper_upload = wallpaper_upload
        self.wallpaper_share = wallpaper_share
        self.framebuffer = framebuffer
        self.extensions = extensions if extensions is not None else {BATCH_SHARED_BYTE: LEGACY_BATCH_SHARED}
        self.replies = deque()
        self.pending = None
        self.panel_batch = False
        self.pid = 0
        self.closed = False

    def start(self, pid):
        self.pid = pid
        device = bytearray(256)
        name = b"Apple Metal"
        device[:len(name)] = name
        if self.theme_glass and os.getenv("AGENTICOS_SOFTWARE_THEME_GLASS") != "1":
            device[234] = 0xe2  # 全尺寸桌布磨砂合成
        if self.framebuffer is not None:
            device[DMA_PANEL_BYTE] = DMA_PANEL_EXTENSION
        if self.wallpaper_upload:
            device[WALLPAPER_UPLOAD_BYTE] = WALLPAPER_UPLOAD_EXTENSION
            if self.wallpaper_share:
                device[WALLPAPER_SHARE_BYTE] = WALLPAPER_SHARE_EXTENSION
                device[THEME_SHARE_BYTE] = THEME_SHARE_EXTENSION
        device[236] = 0xb2  # 四款動態桌布
        device[238] = 0xd2  # 內建動態桌布
        device[240] = 0x9d  # 主題磨砂與陰影
        device[254] = 0xac  # 色溫
        device[255] = 2 | (2 << 2) | 64 | 128  # 整合 GPU、色彩濾鏡、光帶
        batch = self.transfer.allocate is not None and os.getenv("AGENTICOS_METAL_SINGLE_TILE") != "1"
        if batch:
            device[255] |= UI_BATCH_CAPABILITY
            device[LARGE_BATCH_BYTE] = LARGE_BATCH_EXTENSION
        self.panel_batch = (batch and self.framebuffer is not None and UI_PANEL_BYTE in self.extensions
                            and UI_PANEL_BATCH_BYTE in self.extensions
                            and os.getenv("AGENTICOS_METAL_PANEL_BATCH") != "0")
        for offset, value in self.extensions.items():
            if offset == UI_PANEL_BATCH_BYTE and not self.panel_batch:
                continue
            if offset == BATCH_SHARED_BYTE and not batch:
                continue
            if offset == UI_PANEL_BYTE and self.framebuffer is None:
                continue
            device[offset] = value
        self.replies.append(struct.pack("<II", 7, 0) + device)

    def send(self, request):
        if self.closed or not self.pid:
            return -32
        if len(request) != FRAME_REQUEST.size or not self.transfer.address or self.replies or self.pending:
            return -22
        op, = struct.unpack_from("<I", request)
        if op == 3:  # GFX_CLOSE
            self.closed = True
        else:
            transfer = self.transfer
            storage = transfer.address if transfer.buffer is None else transfer.buffer
            if op == UI_PANEL_BATCH:
                status = self.render(request, storage, transfer.size, transfer.capacity,
                                     self.framebuffer.active.present) if self.panel_batch else 2  # GFX_RETRY_TILES
            elif op in (DMA_PANEL, UI_PANEL):
                supported = self.framebuffer is not None and (op == DMA_PANEL or UI_PANEL_BYTE in self.extensions)
                status = 3 if not supported else self.render(
                    request, storage, transfer.size, transfer.capacity, self.framebuffer.active.present)
            else:
                status = self.render(request, storage, transfer.size, transfer.capacity)
            if isinstance(status, tuple):
                self.pending = status
            else:
                if isinstance(status, bool):
                    status = int(not status)
                self.replies.append(struct.pack("<I", status))
        return len(request)

    @property
    def completion_fd(self):
        return self.pending[0] if self.pending else None

    def collect(self):
        if self.pending is not None:
            status = self.pending[1]()
            if status is not None:
                self.pending = None
                self.replies.append(struct.pack("<I", status))

    def poll_events(self, events):
        return (events & 1 if self.replies else 0) | (16 if self.closed else 0)

    def receive(self, count, flags):
        self.collect()
        if not self.replies:
            return (0 if self.closed else -11), b""
        packet = self.replies[0] if flags & 2 else self.replies.popleft()
        data = packet[:count]
        return len(packet) if flags & 0x20 else len(data), data


class OrbAnimation:
    def __init__(self, process, blit):
        self.process = process
        self.blit_registers = RegisterBatch((
            UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
            UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_LR))
        self.blit = blit
        self.mappings = {}
        self.hooks = []

    def install(self, metadata):
        try:
            if "entry" in metadata:
                address = metadata["entry"]
                code = bytes.fromhex(metadata["code"])
                if code and self.process.uc.mem_read(address, len(code)) == code:
                    self.hooks.append(self.process.uc.hook_add(UC_HOOK_CODE, self.execute, code, address, address))
            if clock := metadata.get("legacyClock"):
                start, store, code = clock["start"], clock["store"], bytes.fromhex(clock["code"])
                if self.process.uc.mem_read(start, len(code)) == code:
                    self.hooks.append(self.process.uc.hook_add(UC_HOOK_CODE, self.schedule, (start, code), store, store))
        except (OSError, ValueError, KeyError, UcError):
            return

    def schedule(self, uc, _address, _length, signature):
        refresh = self.process.framebuffer.refresh
        start, code = signature
        try:
            if not refresh or uc.mem_read(start, len(code)) != code:
                return
            now = uc.reg_read(UC_ARM64_REG_X22)
            next_frame = ((now * refresh // 1_000_000 + 1) * 1_000_000 + refresh - 1) // refresh
            uc.reg_write(UC_ARM64_REG_X11, next_frame)
        except UcError:
            return

    def close(self):
        for hook in self.hooks:
            self.process.uc.hook_del(hook)
        self.blit = None

    def map(self, guest, size, native, writable):
        self.mappings[guest] = (size, native, writable)

    def unmap(self, guest, size):
        for address, (length, _, _) in list(self.mappings.items()):
            if address < guest + size and guest < address + length:
                del self.mappings[address]

    def resolve(self, address, regions, write):
        for begin, (length, native, writable) in self.mappings.items():
            if begin <= address < begin + length and writable == write:
                permission = UC_PROT_WRITE if write else UC_PROT_READ
                for start, end, protection in regions:
                    if start <= address <= end and protection & permission:
                        return native + address - begin, min(begin + length, end + 1) - address
        return 0, 0

    def execute(self, uc, address, _length, code):
        try:
            if uc.mem_read(address, len(code)) != code:
                return
            mask, frame, raster, samples, panel, stride, resume = self.blit_registers.read(uc)
            rows, runs, height, count, _ = struct.unpack("<QQIII", uc.mem_read(mask, 28))
            if not 0 < height <= 4096 or count > 16384:
                return
            regions = tuple(uc.mem_regions())
            source_address, source_size = self.resolve(samples, regions, False)
            dest_address, dest_size = self.resolve(panel, regions, True)
            if not source_address or not dest_address:
                return
            row_bytes = bytes(uc.mem_read(rows, height * 8))
            run_bytes = bytes(uc.mem_read(runs, count * 4)) if count else b""
            if self.blit(bytes(uc.mem_read(frame, 96)), bytes(uc.mem_read(raster, 32)), row_bytes, run_bytes,
                         source_address, source_size, dest_address, dest_size, stride):
                uc.reg_write(UC_ARM64_REG_PC, resume)
        except UcError:
            return
