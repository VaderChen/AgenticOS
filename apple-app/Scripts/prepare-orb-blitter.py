#!/usr/bin/env python3
"""驗證已簽署桌面可以使用的原生 CPU 加速路徑。"""

import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path


# 此發行版的無圖層路徑已與原生比對逐位元驗證。共用 Linux 合成器更新時仍保留加速。
VERIFIED_DAMAGE = {
    "1d466e98e8683f6a600107cd958e49ea12a6373e5658632a2f876ee56a19e163": (
        (0x1637A04, 9536, "4ba9ba3f42e912020681ba7a38955ca0b073609eabf739226bec6ea538b21519"),
        (0x163A648, 360, "0373dcad0e96630302bf508d7ffd75bb13408086642af2f7d7cb7186418a61b5"),
        (0x163765C, 936, "d071519f800f4305c1d1c50a6568624438f499df2199d70b6e9d64fc7c5ec2fc"),
        (0x163A88C, 420, "a891bc6cb59ac3f0eb045ffb2ec6b751f8ccefca67f043e4d358bb399be870b3"),
        (0x163A3C4, 644, "aca6bc7c97620bfefab0df8a839c58044bc2de6907a9f7321b5b568f65214161"),
    ),
}


# 舊版桌面的 orb_at 計算區塊。ADRP 的立即數取決於連結配置。
LEGACY_CLOCK = tuple(int(word, 16) for word in """
    d37beacc d29ef9ed d28080ae f2bc6a6d 12001d6b 9000000f
    cb16058c f2d374ad 7200017f f2e4188d 90000017 d343fd8c
    9bcd7d8c 52807d0d d344fd8c 9b0d398c 9000000d b201e3ee
    b94365ad f291112e 531f79ad 9bce7d8b b94505ec 1a9f11ad
    0b0c01ac 5295556d 72b5554d 9bad7d8c 9000000d d344fd6b
    f90289b6 d361fd8c f9061d4b
""".split())

# 矩形填色的向量與尾端迴圈，包含入口處的暫存器配置和原始函式返回路徑。
RECTANGLE_FILL = tuple(int(word, 16) for word in """
    93407d08 9000000a 4e040ea0 f940014a 93407e6b d37ef70c 9b187d09 9000000e
    8b090949 93407e8a 9100412d 14000006 91000508 8b0c0129 8b0c01ad eb0a011f
    540003c0 b94001cf 6b0f02df 1a8fb2cf 710002df 1a8fb3ef 6b1301ff 54fffeaa
    93407df2 cb120170 aa1203ef f100221f 540001a3 d37ef640 927df211 8b12022f
    aa1103e1 8b000132 8b0001a0 f1002021 3c820640 3c820400 54ffffa1 eb11021f
    54fffc80 b82f7935 910005ef eb0f017f 54ffffa1 17ffffdf a9444ff4 f9400bf9
    a94357f6 a9425ff8 a8c57bfd d65f03c0
""".split())
STATUS_FILL = tuple(int(word, 16) for word in """
    9000000c 9000000b 12005daf f940018c b940016e 1a8f11ad 14000005 91000529
    91001108 f100713f 54000180 710005df 54ffff6b b940114e aa1f03f0 9b0e310f
    b83079ed 91000610 b980016e eb0e021f 54ffff8b 17fffff2 d65f03c0
""".split())
GLOW_FILL = tuple(int(word, 16) for word in """
    a9454ff4 f94013f9 a94457f6 a9435ff8 a9417bfd 910183ff d65f03c0 52911129
    b94002aa 5281832d 72b11109 72bfa0ed 9b297d09 d360fd29 0b080128 13077d09
    0b487d2b 90000008 f9400108 0b0b0289 4b0b028c 2a3303eb 14000004 6b09019f
    1100058c 54fff8ea 37ffffb3 0b4a7d4e 13017dcf 4b1301ee 0b0f016f 93407dce
    1b0a7d8a 110005ef 8b2ac1ca 910005ce b82a790d b94002aa 0b4a7d50 0b900670
    6b1001ff 54fffeeb 17ffffed
""".split())

# 混色算術區段。裁切、圖層取色、建立邊緣索引及配置記憶體皆由發行版執行。
COVERAGE_PIXEL = tuple(int(word, 16) for word in """
    9e670060 12009f7a 53087f6c 53083c59 12009c57 7100011f 12009d98 2a1303e0
    2a1403e1 0e205800 2a190129 52800022 aa0303fc 0e31b800 1e26000a 53185d4b
    4b0a016a 52801feb 1100814a 53067d4a 4b0a016b 1b0b7f4d 1b0a36ec 320983ed
    1b0b7f0b 1b0a2d29 0b0d018a 53087d4b 0b0d0129 12009d6b 53087d2c 0b0a016a
    53087d4a 12009d8b 0b090169 12009d4a 12089d29 2a0a0129 12005d2a 1a8a1128
    b8337aa8
""".split())
COVERAGE_QUADRANTS = tuple(int(word, 16) for word in """
    9e670141 d344fd48 4e080d40 9000000b 3200cfea 1e270344 3dc00162 4e080d43
    4e181d01 b9400d28 6ee24400 6f00e622 0a0d010a 4e0c1d44 52a01fea 4e231c21
    4e231c00 4f000503 4e205800 4e205821 6e202800 6e202821 6e602800 6e602821
    6ea02800 6ea02821 4e801820 4ea29403 fd400920 6f3c0461 6e180403 2f07b7e0
    6e180404 4e0c1d03 90000008 3dc00105 90000008 39400108 7100011f 6ea54460
    6ea18443 1a9f114a 2a19014a 4e040d45 b85fc3aa 6ea08442 6f07b7e0 4ea39c84
    4e041f03 4e040d46 6e040440 4ea19ca2 4ea69424 4f048401 4ea09462 4ea18480
    6f05e544 6f380403 4ea18441 6f0737e3 6f380422 4ea08460 6f0737e2 0e020d03
    b8737ae8 6f380400 4ea18441 b9000528 2f10a462 6ea41c20 4f3f5441 4ea01c02
    4ea0a821 6f0777e2 6ee11c40 3c808120
""".split())


def segments(binary, require=1):
    offset, entry_size, count = struct.unpack_from("<Q14xHH", binary, 32)
    for index in range(count):
        kind, flags, first, virtual, _, length, _, _ = struct.unpack_from("<II6Q", binary, offset + index * entry_size)
        if kind == 1 and flags & require == require and not flags & 2:
            yield virtual, binary[first:first + length]


def match_legacy_clock(binary):
    prefix = struct.pack("<5I", *LEGACY_CLOCK[:5])
    size = len(LEGACY_CLOCK) * 4
    candidates = []
    for base, code in segments(binary):
        start = code.find(prefix)
        while start >= 0:
            if not (base + start) % 4 and start + size <= len(code):
                words = struct.unpack_from(f"<{len(LEGACY_CLOCK)}I", code, start)
                normalized = tuple(word & 0x9f00001f if word & 0x9f000000 == 0x90000000 else word for word in words)
                if normalized == LEGACY_CLOCK:
                    candidates.append({"start": base + start, "store": base + start + size - 4,
                                       "code": code[start:start + size].hex()})
            start = code.find(prefix, start + 1)
    return {"legacyClock": candidates[0]} if len(candidates) == 1 else {}


def instruction_blocks(binary, pattern, prefix_at, masks):
    prefix = struct.pack("<8I", *pattern[prefix_at:prefix_at+8])
    size = len(pattern) * 4
    for base, code in segments(binary):
        match = code.find(prefix)
        while match >= 0:
            start = match - prefix_at * 4
            match = code.find(prefix, match + 1)
            if start < 0 or (base + start) % 4 or start + size > len(code):
                continue
            words = struct.unpack_from(f"<{len(pattern)}I", code, start)
            if tuple(word & masks.get(i, 0xffffffff) for i, word in enumerate(words)) == pattern:
                yield base + start, words, code[start:start+size].hex()


def match_rectangle(binary):
    # 只允許載入器重定址的立即數不同。
    masks = {1: 0x9f00001f, 3: 0xffc003ff, 7: 0x9f00001f, 17: 0xffc003ff}
    candidates = [{"start": start, "entry": start + 11 * 4, "resume": start + 46 * 4,
                   "widthOffset": (words[17] >> 10 & 4095) * 4, "code": code}
                  for start, words, code in instruction_blocks(binary, RECTANGLE_FILL, 18, masks)]
    return {"rectangleFill": candidates[0]} if len(candidates) == 1 else {}


def match_status_fill(binary):
    masks = {0: 0x9f00001f, 1: 0x9f00001f, **dict.fromkeys((3, 4, 18), 0xffc003ff)}
    candidates = []
    for start, words, code in instruction_blocks(binary, STATUS_FILL, 6, masks):
        width = (words[4] >> 10) & 4095
        if width == (words[18] >> 10) & 4095:
            candidates.append({"start": start, "entry": start + 6 * 4, "resume": start + 22 * 4,
                               "widthOffset": width * 4, "code": code})
    return {"statusFill": candidates[0]} if len(candidates) == 1 else {}


def match_glow_fill(binary):
    masks = {8: 0xffc003ff, 17: 0x9f00001f, 18: 0xffc003ff, 37: 0xffc003ff}
    candidates = []
    for start, words, code in instruction_blocks(binary, GLOW_FILL, 22, masks):
        offset = (words[8] >> 10) & 4095
        if offset != (words[37] >> 10) & 4095:
            continue
        # 外層迴圈經由另一條無條件跳轉回到同一個函式結尾。
        return_branch = start - 128
        if not any(base <= return_branch <= base + len(section) - 4 and
                   section[return_branch-base:return_branch-base+4] == struct.pack("<I", 0x14000020)
                   for base, section in segments(binary)):
            continue
        candidates.append({"start": start, "entry": start + 22 * 4, "resume": start,
                           "widthOffset": offset * 4, "code": code})
    return {"glowFill": candidates[0]} if len(candidates) == 1 else {}


def referenced_address(address, words, page, load, scale):
    adrp = words[page]
    offset = ((adrp >> 5) & 0x7ffff) * 4 + ((adrp >> 29) & 3)
    signed = (offset & 0xfffff) - (offset & 0x100000)
    return ((address + page * 4) & -4096) + signed * 4096 + ((words[load] >> 10) & 4095) * scale


def match_coverage(binary):
    masks = {3: 0x9f00001f, 6: 0xffc003ff, 34: 0x9f00001f, 35: 0xffc003ff,
             36: 0x9f00001f, 37: 0xffc003ff}
    literals = ((3, 6, struct.pack("<2q", -32, -36)), (34, 35, struct.pack("<4i", -4, -8, -8, -8)))
    readonly = tuple(segments(binary, require=4))
    result = {}
    for name, pattern in (("coverage_pixel", COVERAGE_PIXEL), ("coverage_quadrants", COVERAGE_QUADRANTS)):
        is_quadrants = pattern is COVERAGE_QUADRANTS
        candidates = []
        for entry, words, code in instruction_blocks(binary, pattern, 16 if is_quadrants else 0,
                                                      masks if is_quadrants else {}):
            record = {"entry": entry, "code": code}
            if is_quadrants:
                addresses = []
                for page, load, data in literals:
                    address = referenced_address(entry, words, page, load, 16)
                    if not any(base <= address <= base + len(section) - len(data) and
                               section[address-base:address-base+len(data)] == data for base, section in readonly):
                        break
                    addresses.append(address)
                if len(addresses) != len(literals):
                    continue
                record.update(bar=referenced_address(entry, words, 36, 37, 1), constants=addresses)
            candidates.append(record)
        if len(candidates) == 1:
            result[name] = candidates[0]
    return {"coverageBlend": result} if result else {}


def symbol(obj, name):
    dump = subprocess.check_output(["xcrun", "llvm-objdump", "-dr", f"--disassemble-symbols={name}", obj], text=True)
    address = int(re.search(rf"^([\da-f]+) <{name}>:", dump, re.M)[1], 16)
    code = b"".join(int(word, 16).to_bytes(4, "little") for word in re.findall(r"^\s*[\da-f]+: ([\da-f]{8})\s", dump, re.M))
    return address, code, dump


def match(binary, blitter, stretch, memcpy):
    address, body, dump = blitter
    stretch_offset = stretch[0] - address
    relocations = re.findall(r"^\s*([\da-f]+):\s+R_AARCH64_\S+\s+(\w+)", dump, re.M)
    if len(relocations) != 1 or relocations[0][1] != "memcpy" or not all((body, stretch[1], memcpy[1])):
        return {}
    branch = int(relocations[0][0], 16) - address
    if branch < 32 or body[branch:branch + 4] != bytes.fromhex("00000094"):
        return {}
    for virtual, code in segments(binary):
        start = code.find(body[:branch])
        if start < 0 or code.find(body[:branch], start + 1) >= 0:
            continue
        end = start + len(body)
        site = start + branch
        if code[site + 4:end] != body[branch + 4:]:
            continue
        word = struct.unpack_from("<I", code, site)[0]
        target = site + ((word & 0x1ffffff) - (word & 0x2000000)) * 4
        local = start + stretch_offset
        if word >> 26 != 0b100101 or target < 0 or local < 0 or (start + virtual) % 4:
            continue
        if code[local:local + len(stretch[1])] == stretch[1] and code[target:target + len(memcpy[1])] == memcpy[1]:
            return {"entry": virtual + start, "code": code[start:end].hex()}
    return {}


def match_bulk(binary, functions):
    result = {}
    for name, (_, body, dump) in functions.items():
        if not body or "R_AARCH64_" in dump:
            continue
        candidates = []
        for base, section in segments(binary):
            start = section.find(body)
            while start >= 0:
                if not (base + start) % 4:
                    candidates.append(base + start)
                start = section.find(body, start + 1)
        if len(candidates) == 1:
            result[name] = {"entry": candidates[0], "code": body.hex()}
    return {"bulkMemory": result} if result else {}


def match_call_tree(binary, entry, objects, memory, external):
    sections = tuple(segments(binary))
    compiled = {}
    for name, obj in objects.items():
        address, body, dump = symbol(obj, name)
        calls = {int(site, 16) - address: target for site, target in re.findall(
            r"^\s*([\da-f]+):\s+R_AARCH64_CALL26\s+(\w+)", dump, re.M)}
        calls.update((int(site, 16) - address, target) for site, target in re.findall(
            r"^\s*([\da-f]+):\s+9[4-7][\da-f]{6}\s+bl\s+0x[\da-f]+ <(\w+)>", dump, re.M))
        if not body or dump.count("R_AARCH64_") != dump.count("R_AARCH64_CALL26"):
            return {}
        compiled[name] = body, calls

    def code_at(address, size):
        return next((code[address-base:address-base+size] for base, code in sections
                     if base <= address and address+size <= base+len(code)), b"")

    def verify(name, address, bound, matched):
        if name in bound:
            return address == bound[name]
        bound[name] = address
        if name in memory:
            return code_at(address, len(memory[name][1])) == memory[name][1]
        if name in external:
            return bool(code_at(address, 4))
        if name not in compiled or address % 4:
            return False
        body, calls = compiled[name]
        linked = code_at(address, len(body))
        if len(linked) != len(body):
            return False
        matched[name] = {"entry": address, "code": linked.hex()}
        for offset in range(0, len(body), 4):
            if offset not in calls:
                if body[offset:offset+4] != linked[offset:offset+4]:
                    return False
                continue
            word = struct.unpack_from("<I", linked, offset)[0]
            target = address + offset + ((word & 0x1ffffff) - (word & 0x2000000)) * 4
            if word >> 26 != 0b100101 or not verify(calls[offset], target, bound, matched):
                return False
        return True

    body, calls = compiled[entry]
    prefix = body[:min(calls, default=len(body))]
    if len(prefix) < 16:
        return {}
    candidates = []
    for base, code in sections:
        start = code.find(prefix)
        while start >= 0:
            matched = {}
            if verify(entry, base + start, {}, matched):
                candidates.append({"entry": base + start, "code": list(matched.values())})
            start = code.find(prefix, start + 1)
    return candidates[0] if len(candidates) == 1 else {}


def match_damage(binary, obj, memory):
    entry = "graphics_damage_with_layer_update"
    names = (entry, "project_damage", "graphics_add_region", "append_uncovered", "middle_gap")
    # 已有緩衝區且沒有外部圖層時，不會呼叫配置函式或 layer_row。
    record = match_call_tree(binary, entry, dict.fromkeys(names, obj), memory,
                             ("memcmp", "malloc", "free", "layer_row"))
    return {"damage": record} if record else {}


def verified_damage(binary, digest):
    ranges = VERIFIED_DAMAGE.get(digest)
    if not ranges:
        return {}
    sections = tuple(segments(binary))
    verified = []
    for address, size, sha256 in ranges:
        code = next((code[address - base:address - base + size] for base, code in sections
                     if base <= address and address + size <= base + len(code)), b"")
        if hashlib.sha256(code).hexdigest() != sha256:
            return {}
        verified.append({"entry": address, "code": code.hex()})
    return {"damage": {"entry": ranges[0][0], "code": verified}}


def match_orb_mask(binary, orb, damage, memory):
    entry = "graphics_orb_mask"
    objects = {entry: orb, "graphics_project": damage}
    # 只有 Linux 端的既有緩衝區可容納結果時，才採用原生遮罩。
    record = match_call_tree(binary, entry, objects, memory, ("realloc",))
    return {"orbMask": record} if record else {}


def main():
    archive, output = map(Path, sys.argv[1:])
    root = Path(__file__).resolve().parents[2]
    zig = os.getenv("AGENTICOS_ZIG") or shutil.which("zig") or "/opt/homebrew/bin/zig"
    with tarfile.open(archive, "r:gz") as files:
        program = files.extractfile("./opt/agenticos/agenticos-desktop").read()
    digest = hashlib.sha256(program).hexdigest()
    with tempfile.TemporaryDirectory() as directory:
        orb, runtime, damage = (str(Path(directory, name)) for name in ("orb.o", "runtime.o", "damage.o"))
        command = [zig, "cc", "-target", "aarch64-linux-musl", "-O2", "-fno-builtin", "-c"]
        subprocess.run([*command, root / "linux/graphics/orb-raster.c", "-o", orb], check=True)
        subprocess.run([*command, root / "kernel/runtime.c", "-iquote", root / "build", "-o", runtime], check=True)
        subprocess.run([*command, root / "linux/graphics/damage.c", "-o", damage], check=True)
        memory = {name: symbol(runtime, name) for name in ("memcpy", "memset")}
        metadata = match(program, symbol(orb, "graphics_orb_blit"), symbol(orb, "stretch"), memory["memcpy"])
        metadata.update(match_bulk(program, memory))
        metadata.update(match_damage(program, damage, memory) or verified_damage(program, digest))
        metadata.update(match_orb_mask(program, orb, damage, memory))
    metadata.update(match_legacy_clock(program))
    metadata.update(match_rectangle(program))
    metadata.update(match_status_fill(program))
    metadata.update(match_glow_fill(program))
    metadata.update(match_coverage(program))
    if metadata:
        metadata["desktopSHA256"] = digest
    output.write_text(json.dumps(metadata) + "\n")


if __name__ == "__main__":
    main()
