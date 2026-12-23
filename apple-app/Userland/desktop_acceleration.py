"""建置與 iPad 啟動共用的 ARM64 指令核對。只對完整符合的唯讀程式區段提供加速。"""

import hashlib
import struct


class _Section:
    """保留客體檔案的區段範圍，搜尋指令時只複製需要核對的片段。"""
    def __init__(self, image, offset, length):
        self.image = image
        self.offset = offset
        self.length = length

    def __len__(self):
        return self.length

    def find(self, pattern, start=0):
        pos = self.image.find(pattern, self.offset + start, self.offset + self.length)
        return pos - self.offset if pos >= 0 else -1

    def __getitem__(self, span):
        start, end, step = span.indices(self.length)
        assert step == 1
        return self.image[self.offset + start:self.offset + end]


class _Desktop:
    def __init__(self):
        self.executable = []
        self.readable = []


def segments(binary, require=1):
    if isinstance(binary, _Desktop):
        yield from binary.executable if require == 1 else binary.readable
        return
    offset, entry_size, count = struct.unpack_from("<Q14xHH", binary, 32)
    for index in range(count):
        kind, flags, first, virtual, _, length, _, _ = struct.unpack_from("<II6Q", binary, offset + index * entry_size)
        if kind == 1 and flags & require == require and not flags & 2:
            yield virtual, binary[first:first + length]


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
            words = struct.unpack(f"<{len(pattern)}I", code[start:start + size])
            if tuple(word & masks.get(i, 0xffffffff) for i, word in enumerate(words)) == pattern:
                yield base + start, words, code[start:start+size].hex()


def match_image_index_row(binary, scale=None):
    # 縮放索引的八像素向量迴圈，包含指標初始化與原始回跳。
    words = (0xaa0503e0, 0xaa0b03e1, 0xad7f8801, 0xf1002021, 0x91008000,
             0x4ea18401, 0x4ea28402, 0xad3f8a41, 0x91008252, 0x54ffff21)
    matches = [{"start": pc, "entry": pc, "resume": pc + 8, "code": code}
               for pc, _, code in instruction_blocks(binary, words, 0, {})]
    if len(matches) == 1:
        return {"imageIndexRow": matches[0]}

    # 從內圈讀出來源、目的及計數暫存器，再核對所有寫回、步幅和回跳。
    anchor = struct.pack("<2I", 0x4ea18401, 0x4ea28402)
    covered = [(block["entry"], block["entry"] + len(block["code"]) // 2)
               for block in (scale or {}).get("code", ())]
    matches, fallback = [], []
    for base, code in segments(binary):
        at = code.find(anchor)
        while at >= 0:
            start = at - 12
            at = code.find(anchor, at + len(anchor))
            if start < 0 or (base + start) % 4 or start + 32 > len(code):
                continue
            pc = base + start
            loop = struct.unpack("<8I", code[start:start + 32])
            source, count, dest = (loop[i] >> 5 & 31 for i in (0, 1, 5))
            if 31 in (source, count, dest) or len({source, count, dest}) != 3:
                continue
            if loop != (
                0xad7f8801 | source << 5,
                0xf1002000 | count << 5 | count,
                0x91008000 | source << 5 | source,
                0x4ea18401, 0x4ea28402,
                0xad3f8801 | dest << 5,
                0x91008000 | dest << 5 | dest,
                0x54ffff21,
            ):
                continue
            # 整塊路徑拒絕請求時，同一函式也可能執行逐列索引。
            records = fallback if any(first <= pc < end for first, end in covered) else matches
            records.append({"start": pc, "entry": pc, "resume": pc, "code": code[start:start+32].hex()})
    matches = matches or fallback
    return {"imageIndexRow": matches[0]} if len(matches) == 1 else {}


def match_pixel_rows(binary):
    # RGB 遮罩列可接受不同的來源與長度暫存器。其餘指令與迴圈的相對回跳均須吻合。
    # 長度也須獨立於第一條指令寫入的 X5，原生實作會同時讀兩個輸入。
    rgb = (0xaa0003e5, 0xaa0003e6, 0xad7f84a0, 0xf10020c6, 0x910080a5,
           0x6f0777e0, 0x6f0777e1, 0xad3f8480, 0x91008084, 0x54ffff21)
    indices = (0xaa0c03ee, 0x4ea38401, 0xf10021ce, 0xad3f85a0, 0x4ea48400,
               0x910081ad, 0x54ffff61, 0xeb0c015f)
    glass_indices = (0x4ea08485, 0x8b1b001e, 0xf100239c, 0x9100837b, 0xad0017c4,
                     0x4ea18484, 0x54ffff41, 0xeb1a033f)
    result = {}
    for name, words, prefix_at, masks, resume in (
        ("rgbCopyRow", rgb, 2, {0: 0xffe0ffff, 1: 0xffe0ffff}, 8),
        ("contiguousIndexRow", indices, 0, {}, 4),
    ):
        matches = [{"start": pc, "entry": pc, "resume": pc + resume, "code": code}
                   for pc, instructions, code in instruction_blocks(binary, words, prefix_at, masks)
                   if name != "rgbCopyRow" or (
                       (instructions[0] >> 16 & 31) != 31 and
                       (instructions[1] >> 16 & 31) not in (5, 31))]
        if len(matches) == 1:
            result[name] = matches[0]
    if "contiguousIndexRow" not in result:
        matches = [{"start": pc, "entry": pc, "resume": pc, "code": code}
                   for pc, _, code in instruction_blocks(binary, glass_indices, 0, {})]
        if len(matches) == 1:
            result["contiguousIndexRow"] = matches[0]
    return result


def match_mixed_layer_row(binary):
    # 只有入口、完整轉色流程、兩條回跳與結束條件均符合時才安裝。
    words = (
        0x14000006, 0xb8287a6a, 0x91000508, 0xb9400aca, 0xeb0a011f, 0x54fffa22,
        0xb868792a, 0xb9402b0c, 0x0b0f014b, 0x6b0c017f, 0x54fffee2, 0xb86b5b6a,
        0x3940b30c, 0x5ac0094b, 0x12005d4a, 0x7200019f, 0x53087d6b, 0x1a8b014a, 0x17ffffef,
    )
    matches = [{"entry": pc, "start": pc, "resume": pc + 24, "code": code}
               for pc, _, code in instruction_blocks(binary, words, 0, {})]
    return matches[0] if len(matches) == 1 else None


def match_layer_color_rows(binary):
    # 列起點、像素索引讀取、偏移加法、查表、轉色、寫回與迴圈目的地均須吻合。
    prefix = (0x8b0a016a, 0xb840454b, 0xf1000508, 0x0b0f016b, 0xb86b5b6b)
    variants = {"layerRGBRow": (0x12005d6b, 0xb800452b, 0x54ffff41),
                "layerRGBARow": (0x5ac0096b, 0x53087d6b, 0xb800452b, 0x54ffff21)}
    records = {}
    for name, tail in variants.items():
        matches = [{"entry": pc, "start": pc, "resume": pc + 4, "code": code}
                   for pc, _, code in instruction_blocks(binary, prefix + tail, 0, {})]
        if len(matches) == 1:
            records[name] = matches[0]
    return records


def match_resize_loops(binary):
    # 從第一次跳入縮放迴圈起，核對遮罩、取樣及所有分支。最終一組由客體執行。
    scale = (0x14000007, 0x6f0777e0, 0x9100118c, 0x910041ad, 0xeb01019f, 0x3c8105c0,
             0x54000162, 0xb85fc1af, 0x8b0f0950, 0xb94001af, 0x3dc00200, 0x71000dff,
             0x54fffea8, 0x3cf56a01, 0x3cef7ac2, 0x6ea21c20, 0x17fffff1)
    # mallocng 已決定配置與搬移大小。僅代替不重疊的位元組拷貝。
    copy = (0xaa1a03e9, 0xaa1f03ea, 0x386a692b, 0x382a680b, 0x9100054a,
            0xeb08015f, 0x54ffff83, 0x12001b28)
    result = {}
    for key, words, resume, length in (("scaleRGBRow", scale, 28, 68),
                                       ("reallocCopy", copy, 8, 28)):
        matches = [{"entry": pc, "start": pc, "resume": pc + resume, "code": code[:length*2]}
                   for pc, _, code in instruction_blocks(binary, words, 0, {})]
        if len(matches) == 1:
            result[key] = matches[0]
    return result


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


def match_source_rows(binary, memcpy):
    """核對圖形傳輸中不必掃描圖層的逐列分支，以及它使用的 memcpy。"""
    if not memcpy:
        return {}
    # w21 由第零列開始，memcpy(x24, x25, w8 * 4)。
    head = struct.pack("<5I", 0x2a1f03f5, 0x52a04013, 0xd37e7d02, 0xaa1803e0, 0xaa1903e1)
    # 從 tile 讀出高度；到達最後一列即退出，否則分別依區塊寬度及 frame 寬度前進。
    tail = struct.pack("<9I", 0xf9401fe5, 0xb9400d29, 0x110006b5, 0x6b0902bf, 0x540000c2,
                       0xf85d03a9, 0x8b080b18, 0xb9400129, 0x8b090b39)
    matches = []
    for base, section in segments(binary):
        pos = section.find(head)
        while pos >= 0:
            start = pos
            pos = section.find(head, pos + 1)
            if (base + start) % 4 or start + 40 > len(section):
                continue
            call, tile, width, no_layer, known_layer = struct.unpack("<5I", section[start + 20:start + 40])
            if (tile, width) != (0xf9401be9, 0xb9400928):
                continue
            entry = base + start
            delta = memcpy["entry"] - (entry + 20)
            if delta % 4 or not -(1 << 27) <= delta < 1 << 27 or call != (0x94000000 | ((delta // 4) & 0x3ffffff)):
                continue
            # cbz w23 / tbnz w28,#0 兩者必須跳過整段圖層搜尋，落在同一個列尾。
            offset = 32 + ((no_layer >> 5) & 0x7ffff) * 4
            if not 40 <= offset < 32768 or no_layer & 0xff00001f != 0x34000017:
                continue
            if known_layer != 0x3700001c | ((offset - 36) // 4 << 5):
                continue
            last = start + offset
            back = 0x14000000 | (((8 - offset - len(tail)) // 4) & 0x3ffffff)
            suffix = tail + struct.pack("<I", back)
            if section[last:last + len(suffix)] != suffix:
                continue
            matches.append({"entry": entry, "code": [
                {"entry": entry, "code": section[start:start+40].hex()},
                {"entry": entry + offset, "code": section[last:last+len(tail)+4].hex()},
            ]})
    return {"sourceRows": matches} if matches else {}


def match_panel_rows(binary, memcpy):
    """辨識從連續來源逐列 memcpy 到帶行距表面的迴圈。"""
    if not memcpy:
        return {}
    loops = []
    back_edge = struct.pack("<I", 0x54ffff01)  # b.ne 回到讀取行距的指令
    for base, section in segments(binary):
        end = section.find(back_edge)
        while end >= 0:
            start = end - 36
            end = section.find(back_edge, end + 4)
            if start < 0 or (base + start) % 4:
                continue
            words = struct.unpack("<10I", section[start:start + 40])
            index = words[0] & 31
            stride_base = words[1] >> 5 & 31
            offset = (words[1] >> 10 & 4095) * 4
            source, width = ((words[i] >> 16) & 31 for i in (2, 3))
            dest = words[4] >> 10 & 31
            height = words[8] >> 5 & 31
            registers = (index, stride_base, source, width, dest, height)
            if len(set(registers)) != len(registers) or not all(19 <= reg <= 28 for reg in registers):
                continue
            entry = base + start
            delta = memcpy["entry"] - (entry + 20)
            if delta % 4 or not -(1 << 27) <= delta < 1 << 27:
                continue
            expected = (0xaa1f03e0 | index, 0xb9400008 | offset // 4 << 10 | stride_base << 5,
                        0xaa0003e1 | source << 16, 0xaa0003e2 | width << 16,
                        0x9b080000 | dest << 10 | index << 5, 0x94000000 | ((delta // 4) & 0x3ffffff),
                        0x91000400 | index << 5 | index, 0x8b000000 | width << 16 | source << 5 | source,
                        0xeb00001f | index << 16 | height << 5, 0x54ffff01)
            if words == expected:
                loops.append(dict(entry=entry, code=section[start:start+40].hex(), index=index, source=source,
                                  width=width, dest=dest, height=height, strideBase=stride_base, strideOffset=offset))
    return {"panelRows": loops} if loops else {}


def verify_call_tree(binary, entry, compiled, memory, external=(), verified_functions=None):
    sections = tuple(segments(binary))

    def code_at(address, size):
        return next((code[address-base:address-base+size] for base, code in sections
                     if base <= address and address+size <= base+len(code)), b"")

    def verify(name, address, bound, matched):
        if name in bound:
            return address == bound[name]
        bound[name] = address
        if name in memory:
            return code_at(address, len(memory[name][1])) == memory[name][1]
        if verified_functions and name in verified_functions:
            return address == verified_functions[name]["entry"]
        if name in external:
            return bool(code_at(address, 4))
        if name not in compiled or address % 4:
            return False
        body, calls, jumps = compiled[name]
        linked = code_at(address, len(body))
        if len(linked) != len(body):
            return False
        matched[name] = address, linked
        for offset in range(0, len(body), 4):
            if offset not in calls:
                if body[offset:offset+4] != linked[offset:offset+4]:
                    return False
                continue
            word = struct.unpack_from("<I", linked, offset)[0]
            target = address + offset + ((word & 0x1ffffff) - (word & 0x2000000)) * 4
            if word >> 26 != (0b000101 if offset in jumps else 0b100101) or not verify(calls[offset], target, bound, matched):
                return False
        return True

    body, calls, _ = compiled[entry]
    prefix = body[:min(calls, default=len(body))]
    candidate = {}
    try:
        if len(prefix) < 16:
            return {}
        for base, code in sections:
            start = code.find(prefix)
            while start >= 0:
                matched = {}
                if verify(entry, base + start, {}, matched):
                    if candidate:
                        return {}
                    candidate = {"entry": base + start, "code": [
                        {"entry": addr, "code": body.hex()} for addr, body in matched.values()
                    ]}
                start = code.find(prefix, start + 1)
        return candidate
    finally:
        # 遞迴驗證形成自我參照，核對後立即放開執行檔與範本。
        verify = None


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

# 編譯器產生的跨列填色迴圈，從首次跳到列首到最後一個回跳。退出位置隨連結改變。
VECTOR_ROWS = tuple(int(word, 16) for word in """
    14000006 eb0a01df 910005ce 8b0c01ef 8b0c016b 5400000a 37ffff73 7100211f
    aa0f03f1 aa0d03f2 5400006a aa1f03f2 14000006 f1002252 ad3f8220 91008231
    54ffffa1 aa0d03f2 8b120971 cb120212 f1000652 b8004629 54ffffc1 17ffffea
""".split())


# 已裁切的矩形會依列清除反鋸齒圖磚。兩處 BL 必須指向已驗證的 memset。
EDGE_CLEAR = tuple(int(word, 16) for word in """
    d10243ff a9037bfd a9046ffc a90567fa a9065ff8 a90757f6 a9084ff4 9100c3fd
    6b01007f b81f43a2 f81f83a0 54000e2d b85f43a8 f85f83a9 6b09011f 54000dad
    90000008 b9400108 34000d48 90000008 90000009 f85f83aa 39400108 b9400129
    7100011f 11001d48 1a8913e9 7100015f 1a8ab108 b85f43aa 0b010138 0b03012c
    31001d49 1100394a 1a89b149 6b0c031f 54000b0a 13037d0a 13037d28 b90017ec
    2901abe8 f85f83a8 93407d1c 14000005 b94017ec 0b180298 6b0c031f 540009aa
    11001f08 7100031f 9000000a 9100014a 1a98b109 5280010b 13037d28 121d7129
    4b18018c 4b090309 8b28c94a 4b09016b 6b0c017f 7940014d 1a8cb174 b94013eb
    7940054a 6b0d017f 1a8dc17a b9400feb 6b0a017f 1a8ab179 6b19035f 54fffcaa
    9000000a 531d7129 b940014a 93407d33 1b087d48 9000000a f940014a 8b284555
    937b7e88 f9000fe8 14000008 f9400fe2 aa1603e0 2a1f03e1 94000000 9100075a
    eb19035f 54fffa60 787a7aa8 b4ffff88 d37df349 b85f43aa 9000000b f940016b
    f85f83ac 51000508 4b09014a eb1c013f 0aaa7d4a 4b09018c 8b082168 1a9fb189
    5280010b 7100215f 1a8bb14a 8b13090b 4b090148 8b29c976 7100211f 54fffc80
    7100069f 54fffccb 937e7d17 aa1403fb aa1603e0 2a1f03e1 aa1703e2 94000000
    f100077b 910082d6 54ffff41 17ffffdc a9484ff4 a94757f6 a9465ff8 a94567fa
    a9446ffc a9437bfd 910243ff d65f03c0
""".split())


# 反鋸齒索引的共用查找與重用函式。保留原有的配置器呼叫。
EDGE_SLOT = tuple(int(word, 16) for word in """
    a9ba7bfd a9016ffc a90267fa a9035ff8 a90457f6 a9054ff4 910003fd 90000008
    f9400113 b4000873 90000008 53037c38 53037c15 b9400108 1b185514 78745a68
    34000148 90000008 78745a69 1200080a f9400108 331d082a 8b092108 8b2a4908
    d1040100 14000034 36000642 90000019 9000001a 9000001b b9400328 b9400349
    2a0003f6 f9400360 2a0103f7 6b09011f 540001e1 531f7909 9000000a 7100011f
    52800208 b940014a 1a890108 6b0a011f 1a8a311c d3787f81 94000000 b40003c0
    b9400328 f9000360 b900035c 2a0803e8 2a1f03e1 52802002 8b082000 94000000
    b9400329 90000008 91000108 8b384908 1100052a 78345a6a 79400509 b900032a
    34000089 7940010a 6b0a02bf 54000042 79000115 6b0902bf 2a1703e1 2a1603e0
    54fff923 110006a9 79000509 17ffffc6 aa1f03e0 a9454ff4 a94457f6 a9435ff8
    a94267fa a9416ffc a8c67bfd d65f03c0
""".split())


def match_edge_slot(binary, memset):
    if not memset:
        return {}
    masks = {index: 0x9f00001f for index, word in enumerate(EDGE_SLOT) if word & 0x9f000000 == 0x90000000}
    masks.update(dict.fromkeys((8, 13, 20, 30, 31, 33, 41, 48, 49, 50, 56, 58, 63), 0xffc003ff))
    masks.update(dict.fromkeys((46, 55), 0xfc000000))
    references = {"index": (7, 8, 8), "columns": (10, 13, 4), "slots": (38, 41, 4), "tiles": (17, 20, 8)}
    allocation = {"count": (27, 30, 4), "capacity": (28, 31, 4), "spans": (57, 58, 1)}
    candidates = []
    for entry, words, code in instruction_blocks(binary, EDGE_SLOT, 76, masks):
        branch = words[55]
        if entry + 220 + ((branch & 0x1ffffff) - (branch & 0x2000000)) * 4 != memset["entry"]:
            continue
        addresses = {key: referenced_address(entry, words, *ref) for key, ref in references.items()}
        # 這些位置供測試原有配置路徑，原生查找不寫入它們。
        addresses.update({key: referenced_address(entry, words, *ref) for key, ref in allocation.items()})
        candidates.append({"entry": entry, "code": [{"entry": entry, "code": code}], "addresses": addresses})
    return {"edgeSlot": candidates[0]} if len(candidates) == 1 else {}


def match_edge_clear(binary, memset):
    if not memset:
        return {}
    masks = {i: 0x9f00001f for i, word in enumerate(EDGE_CLEAR) if word & 0x9f000000 == 0x90000000}
    masks.update(dict.fromkeys((17, 22, 23, 51, 74, 78, 95), 0xffc003ff))
    calls = (86, 119)
    masks.update(dict.fromkeys(calls, 0xfc000000))
    matches = []
    for start, words, code in instruction_blocks(binary, EDGE_CLEAR, 0, masks):
        if any(start + i * 4 + ((words[i] & 0x1ffffff) - (words[i] & 0x2000000)) * 4 != memset["entry"]
               for i in calls):
            continue
        matches.append({"start": start, "entry": start + 0xac, "resume": start + 0x1f0,
                        "spans": referenced_address(start, words, 50, 51, 1),
                        "columns": referenced_address(start, words, 72, 74, 4),
                        "index": referenced_address(start, words, 77, 78, 8),
                        "tiles": referenced_address(start, words, 94, 95, 8),
                        "code": code, "memset": memset})
    return {"edgeClear": matches[0]} if len(matches) == 1 else {}


def match_rectangle(binary):
    # 向量填色與末端逐像素寫入必須取自同一個未被迴圈修改的保留暫存器。
    masks = {1: 0x9f00001f, 2: 0xfffffc1f, 3: 0xffc003ff, 7: 0x9f00001f,
             17: 0xffc003ff, 41: 0xffffffe0}
    pattern = tuple(word & masks.get(i, 0xffffffff) for i, word in enumerate(RECTANGLE_FILL))
    candidates = []
    for start, words, code in instruction_blocks(binary, pattern, 18, masks):
        color = words[41] & 31
        if not 19 <= color <= 28 or (words[2] >> 5 & 31) != color:
            continue
        block = {"start": start, "entry": start + 11 * 4, "resume": start + 46 * 4,
                 "widthOffset": (words[17] >> 10 & 4095) * 4, "code": code}
        if color != 21:
            block["colorRegister"] = color
        candidates.append(block)
    return {"rectangleFill": candidates[0]} if len(candidates) == 1 else {}


def match_backdrop_samples(binary):
    # 水平取樣迴圈使用八像素格點，整段分支均為相對位移，沒有外部呼叫或重定位。
    prefix = struct.pack("<4I", 0x1400002c, 0x0ab07e04, 0x11002c42, 0x92401c42)
    expected = "caf39f2efee1ec6d6bbb7752b9da199350f833800c3bedb4fac7da3bae45f9b9"
    candidates = []
    for base, section in segments(binary):
        pos = section.find(prefix)
        while pos >= 0:
            start = base + pos
            code = section[pos:pos + 53 * 4]
            if not start % 4 and hashlib.sha256(code).hexdigest() == expected:
                candidates.append({"start": start, "entry": start, "resume": start + 44 * 4, "code": code.hex()})
            pos = section.find(prefix, pos + 1)
    return {"backdropSamples": candidates[0]} if len(candidates) == 1 else {}

def match_vector_rows(binary):
    loops = [{"start": start, "entry": start, "resume": start + 6 * 4, "widthOffset": 0, "code": code}
             for start, _, code in instruction_blocks(binary, VECTOR_ROWS, 6, {5: 0xff00001f})]
    return {"vectorRows": loops} if loops else {}


def referenced_address(address, words, page, load, scale):
    adrp = words[page]
    offset = ((adrp >> 5) & 0x7ffff) * 4 + ((adrp >> 29) & 3)
    signed = (offset & 0xfffff) - (offset & 0x100000)
    return ((address + page * 4) & -4096) + signed * 4096 + ((words[load] >> 10) & 4095) * scale


def match_literals(binary, template):
    if not template:
        return {}
    pattern, masks, pairs, scale = template
    masks = {int(idx): mask for idx, mask in masks.items()}
    pairs = [(page, load, bytes.fromhex(value)) for page, load, value in pairs]
    read_only = tuple(segments(binary, require=4)) if pairs else ()
    matches = []
    for entry, words, code in instruction_blocks(binary, tuple(pattern), 0, masks):
        constants = []
        for page, load, value in pairs:
            location = referenced_address(entry, words, page, load, scale)
            if not any(location >= start and data[location-start:location-start+len(value)] == value
                       for start, data in read_only):
                break
            constants.append({"entry": location, "code": value.hex()})
        else:
            matches.append({"entry": entry, "code": [{"entry": entry, "code": code}, *constants]})
    return matches[0] if len(matches) == 1 else {}


def damage_record(record, verified):
    row = verified.get("layer_row")
    if record:
        # 只有與現行物件碼相符的入口才使用現行 LayerUpdate 的間接傳參 ABI。
        record["layerUpdate"] = True
        if row:
            record["layerRedraw"] = True
            record["layerRowEntry"] = row["code"][0]["entry"]
        for item in verified.values():
            record["code"].append(item["code"][0])
            record.setdefault("constants", []).extend(item["code"][1:])
    return {"damage": record} if record else {}


def _unpack_tree(tree):
    return {name: (bytes.fromhex(body), {int(k): v for k, v in calls.items()}, set(jumps))
            for name, (body, calls, jumps) in tree.items()}


def match_damage_template(binary, template, memory, *, updated=False):
    # layer_row 與表格含重定位的常數，必須先確認指令和它們讀取的資料。
    tree, literals = template
    if not tree:
        return {}
    verified = {}
    for name, item in literals.items():
        match = match_literals(binary, item)
        if match:
            verified[name] = match
        elif updated:
            return {}
    record = verify_call_tree(binary, "graphics_damage_with_layer_update", _unpack_tree(tree), memory,
                              ("memcmp", "malloc", "free", "layer_row"), verified)
    return damage_record(record, verified)


def match_drawing(binary, templates, memory, *, updated=False):
    result = match_damage_template(binary, templates["damage"], memory, updated=updated)
    for key, item in templates["literals"].items():
        record = match_literals(binary, item)
        if record:
            result[key] = record
    for key, (entry, tree, external) in templates["routines"].items():
        if tree:
            record = verify_call_tree(binary, entry, _unpack_tree(tree), {}, external)
            if record:
                if key == "fontBitmap":
                    record["fonts"] = templates["fonts"]
                result[key] = record
    return result


def _updated_drawing(binary, reference, memory):
    # 只在既有索引無法命中時解開建置端產生的範本。缺漏或損壞時仍可使用基本加速。
    import binascii
    import json
    import zlib
    try:
        packed = binascii.a2b_base64(reference)
        reader = zlib.decompressobj()
        data = reader.decompress(packed, 512 * 1024)
        if not reader.eof or reader.unused_data:
            return {}
        return match_drawing(binary, json.loads(data), memory, updated=True)
    except (ValueError, TypeError, KeyError, IndexError, AttributeError, OverflowError, struct.error, zlib.error):
        return {}


def match_desktop(binary, reference):
    """對未收錄的新桌面重新定位。範本只來自 App，絕不沿用舊桌面的位址。"""
    if (not reference or len(binary) < 64 or binary[:7] != b"\x7fELF\x02\x01\x01"
            or struct.unpack_from("<HHI", binary, 16) != (2, 183, 1)):
        return {}
    offset, stride, count = struct.unpack_from("<Q14xHH", binary, 32)
    if stride != 56 or not 0 < count <= 128 or offset + count * stride > len(binary):
        return {}
    total = 0
    image = _Desktop()
    for i in range(count):
        kind, flags, start, base, _, length, size, _ = struct.unpack_from("<II6Q", binary, offset + i * stride)
        if kind == 3:
            return {}
        if kind == 1 and flags & 1:
            total += length
            if flags & 2 or length > size or start + length > len(binary) or total > len(binary):
                return {}
            image.executable.append((base, _Section(binary, start, length)))
        if kind == 1 and flags & 6 == 4 and length <= size and start + length <= len(binary):
            image.readable.append((base, _Section(binary, start, length)))
    binary = image
    memory = {name: (0, bytes.fromhex(body), "") for name, body in reference["memory"].items()}
    result = match_bulk(binary, memory)
    copy = result.get("bulkMemory", {}).get("memcpy")
    result.update(match_panel_rows(binary, copy))
    result.update(match_source_rows(binary, copy))
    compiled = _unpack_tree(reference["scale"])
    for entry in ("graphics_try_scale_bitmap", "graphics_scale_bitmap"):
        if entry in compiled:
            scale = verify_call_tree(binary, entry, compiled, memory)
            if scale:
                result["scaleBitmap"] = scale
                break
    result.update(match_image_index_row(binary, result.get("scaleBitmap")))
    result.update(match_pixel_rows(binary))
    result.update(match_layer_color_rows(binary))
    result.update(match_resize_loops(binary))
    mixed = match_mixed_layer_row(binary)
    if mixed:
        result["mixedLayerRow"] = mixed
    result.update(match_rectangle(binary))
    result.update(match_backdrop_samples(binary))
    result.update(match_vector_rows(binary))
    fill = result.get("bulkMemory", {}).get("memset")
    result.update(match_edge_clear(binary, fill))
    result.update(match_edge_slot(binary, fill))
    if reference.get("drawing"):
        result.update(_updated_drawing(binary, reference["drawing"], memory))
    return result
