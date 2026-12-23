"""載入 Linux AArch64 主程式及其指定的動態連結器。"""
from __future__ import annotations

import io
import os
import struct
from dataclasses import dataclass

PAGE = 4096
MAX_IMAGE_SPAN = 1024 * 1024 * 1024
COPY_CHUNK = 1024 * 1024
HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
PROGRAM = struct.Struct("<II6Q")


@dataclass(frozen=True)
class LoadedImage:
    base: int
    entry: int
    end: int
    phdr: int
    phnum: int
    interpreter: str | None


def map_image(uc, data, bias, limit, copy_segment=None):
    # 原生加速索引與載入器共用同一份不可變的程式內容。
    writer = None
    if copy_segment is not None and isinstance(data, bytes):
        def writer(address, offset, size):
            copy_segment(uc, address, data, offset, size)
    return _map(uc, io.BytesIO(data), len(data), bias, limit, writer=writer)


def map_file(uc, stream, bias, limit, borrow_memory=None, share=None):
    return _map(uc, stream, os.fstat(stream.fileno()).st_size, bias, limit, borrow_memory=borrow_memory, share=share)


def _map(uc, stream, file_size, bias, limit, *, writer=None, borrow_memory=None, share=None):
    def read_at(offset, size):
        stream.seek(offset)
        block = stream.read(size)
        if len(block) != size:
            raise ValueError("ELF 檔案不完整")
        return block

    if not HEADER.size <= file_size:
        raise ValueError("ELF 大小不符")
    ident, kind, machine, version, entry, offset, _, _, hdrsize, entsize, count, *_ = HEADER.unpack(read_at(0, HEADER.size))
    if (ident[:7] != b"\x7fELF\x02\x01\x01" or kind not in (2, 3) or machine != 183 or version != 1
            or hdrsize != HEADER.size or entsize != PROGRAM.size or not 0 < count <= 128
            or offset + count * entsize > file_size):
        raise ValueError("需要可執行的 AArch64 Linux ELF")
    base = bias if kind == 3 else 0
    ranges = []
    interpreter = None
    phdr = 0
    high = 0
    executable = False
    headers = read_at(offset, count * entsize)
    for ptype, flags, start, vaddr, _, filesz, memsz, align in PROGRAM.iter_unpack(headers):
        address = base + vaddr
        if ptype == 3:
            if interpreter is not None or not 2 <= filesz <= PAGE or start + filesz > file_size:
                raise ValueError("ELF 動態連結器路徑無效")
            raw = read_at(start, filesz)
            if not raw.startswith(b"/") or raw[-1:] != b"\0" or b"\0" in raw[:-1]:
                raise ValueError("ELF 動態連結器路徑無效")
            interpreter = raw[:-1].decode()
        if ptype != 1 or not memsz:
            continue
        if (filesz > memsz or start + filesz > file_size or address < PAGE or address + memsz > limit
                or (align > 1 and (align & (align - 1) or (address - start) % align))):
            raise ValueError("ELF 載入區段無效")
        if start <= offset and offset + count * entsize <= start + filesz:
            phdr = address + offset - start
        end = (address + memsz + PAGE - 1) & -PAGE
        perms = ((flags & 4) >> 2) | (flags & 2) | ((flags & 1) << 2)
        ranges.append((address, end, start, filesz, perms))
        high = max(high, end)
        executable |= bool(flags & 1 and vaddr <= entry < vaddr + memsz)
    if not phdr or not executable:
        raise ValueError("ELF 缺少可執行入口或程式標頭")
    # 少數 ELF 的兩個 LOAD 共用邊界頁。先依區段邊界對映，再依原始順序載入。
    edges = sorted({point for addr, end, *_ in ranges for point in (addr & -PAGE, end)})
    if high - min(edges) > MAX_IMAGE_SPAN:
        raise ValueError("ELF 虛擬位址範圍超出限制")
    shared = set()
    pages = []
    try:
        for left, right in zip(edges, edges[1:]):
            matching = [r for r in ranges if r[0] & -PAGE <= left < r[1]]
            if matching:
                flags = matching[-1][-1]
                # 完整獨佔、不可寫的 LOAD 才能重用。重疊邊界頁仍由各程序分別載入。
                if share and len(matching) == 1 and flags & 2 == 0 and right - left >= 8 * 1024 * 1024:
                    addr, end, start, size, _ = matching[0]
                    if left == addr & -PAGE and right == end:
                        if share(stream, left, right - left, flags, addr - left, start, size) is not False:
                            shared.add(addr)
                            continue
                # 檔案直接讀進尚未執行的私有 RAM；完成後才安裝 ELF 原有權限。
                uc.mem_map(left, right - left, 3 if borrow_memory is not None else flags)
                pages.append((left, right - left, flags))
        for addr, _, start, size, _ in ranges:
            if addr in shared:
                continue
            if writer is not None:
                if size:
                    writer(addr, start, size)
                continue
            stream.seek(start)
            for offset in range(0, size, COPY_CHUNK):
                amount = min(COPY_CHUNK, size - offset)
                if borrow_memory is not None and amount >= PAGE:
                    with borrow_memory(uc, [(addr + offset, amount)], amount, 2) as views:
                        if views is not None:
                            if stream.readinto(views[0]) != amount:
                                raise ValueError("ELF 檔案不完整")
                            continue
                block = stream.read(amount)
                if len(block) != amount:
                    raise ValueError("ELF 檔案不完整")
                uc.mem_write(addr + offset, block)
        if borrow_memory is not None:
            for left, length, flags in pages:
                if flags != 3:
                    uc.mem_protect(left, length, flags)
    except BaseException:
        for left, length, _ in reversed(pages):
            uc.mem_unmap(left, length)
        raise
    return LoadedImage(base, base + entry, high, phdr, count, interpreter)
