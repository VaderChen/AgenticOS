"""建置與 iPad 啟動共用的 ARM64 指令核對。只對完整符合的唯讀程式區段提供加速。"""

import struct


def segments(binary, require=1):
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
            words = struct.unpack_from(f"<{len(pattern)}I", code, start)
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
            loop = struct.unpack_from("<8I", code, start)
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
            call, tile, width, no_layer, known_layer = struct.unpack_from("<5I", section, start + 20)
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
            if not section.startswith(tail + struct.pack("<I", back), last):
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
            words = struct.unpack_from("<10I", section, start)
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
        matched[name] = {"entry": address, "code": linked.hex()}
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



def match_desktop(binary, reference):
    """對未收錄的新桌面重新定位。範本只來自 App，絕不沿用舊桌面的位址。"""
    if (not reference or len(binary) < 64 or binary[:7] != b"\x7fELF\x02\x01\x01"
            or struct.unpack_from("<HHI", binary, 16) != (2, 183, 1)):
        return {}
    offset, stride, count = struct.unpack_from("<Q14xHH", binary, 32)
    if stride != 56 or not 0 < count <= 128 or offset + count * stride > len(binary):
        return {}
    total = 0
    for i in range(count):
        kind, flags, start, _, _, length, size, _ = struct.unpack_from("<II6Q", binary, offset + i * stride)
        if kind == 3:
            return {}
        if kind == 1 and flags & 1:
            total += length
            if flags & 2 or length > size or start + length > len(binary) or total > len(binary):
                return {}

    memory = {name: (0, bytes.fromhex(body), "") for name, body in reference["memory"].items()}
    result = match_bulk(binary, memory)
    copy = result.get("bulkMemory", {}).get("memcpy")
    result.update(match_panel_rows(binary, copy))
    result.update(match_source_rows(binary, copy))
    compiled = {name: (bytes.fromhex(body), {int(k): v for k, v in calls.items()}, set(jumps))
                for name, (body, calls, jumps) in reference["scale"].items()}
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
    return result
