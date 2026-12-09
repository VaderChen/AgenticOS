"""載入 Linux AArch64 主程式及其指定的動態連結器。"""
from __future__ import annotations

import struct
from dataclasses import dataclass

PAGE = 4096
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


def map_image(uc, data, bias, limit):
    if not HEADER.size <= len(data) <= 128 * 1024 * 1024:
        raise ValueError("ELF 大小不符")
    ident, kind, machine, version, entry, offset, _, _, hdrsize, entsize, count, *_ = HEADER.unpack_from(data)
    if (ident[:7] != b"\x7fELF\x02\x01\x01" or kind not in (2, 3) or machine != 183 or version != 1
            or hdrsize != HEADER.size or entsize != PROGRAM.size or not 0 < count <= 128
            or offset + count * entsize > len(data)):
        raise ValueError("需要可執行的 AArch64 Linux ELF")
    base = bias if kind == 3 else 0
    ranges = []
    interpreter = None
    phdr = 0
    high = 0
    executable = False
    for i in range(count):
        ptype, flags, start, vaddr, _, filesz, memsz, align = PROGRAM.unpack_from(data, offset + i * entsize)
        address = base + vaddr
        if ptype == 3:
            raw = data[start:start + filesz]
            if (interpreter is not None or not 2 <= filesz <= PAGE or len(raw) != filesz
                    or not raw.startswith(b"/") or raw[-1:] != b"\0" or b"\0" in raw[:-1]):
                raise ValueError("ELF 動態連結器路徑無效")
            interpreter = raw[:-1].decode()
        if ptype != 1 or not memsz:
            continue
        if (filesz > memsz or start + filesz > len(data) or address < PAGE or address + memsz > limit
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
    if high - min(edges) > 1024 * 1024 * 1024:
        raise ValueError("ELF 虛擬位址範圍超出限制")
    for left, right in zip(edges, edges[1:]):
        matching = [r for r in ranges if r[0] & -PAGE <= left < r[1]]
        if matching:
            uc.mem_map(left, right - left, matching[-1][-1])
    for addr, _, start, size, _ in ranges:
        if size:
            uc.mem_write(addr, data[start:start + size])
    return LoadedImage(base, base + entry, high, phdr, count, interpreter)
