#!/usr/bin/env python3
"""驗證已簽署桌面可以使用的原生 CPU 加速路徑。"""

import binascii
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
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from desktop_profiles import write_index
from desktop_acceleration import (instruction_blocks, match_bulk, match_image_index_row,
                                  match_layer_color_rows, match_mixed_layer_row, match_panel_rows,
                                  match_pixel_rows, match_resize_loops, match_source_rows,
                                  segments, verify_call_tree, match_rectangle, match_backdrop_samples,
                                  match_edge_slot, match_edge_clear, match_vector_rows, referenced_address,
                                  match_drawing, match_damage_template)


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


# 字型混色整列的指令樣式，只忽略全域資料位址的重定址欄位。
GLYPH_ROW = tuple(int(word, 16) for word in """
    f81a0ffe a9016ffc a90267fa a9035ff8 a90457f6 a9054ff4 90000008 90000009
    aa1f03f4 b9800108 b9400129 7100049f 8b21c10d 0b000131 5400056b 37f8054d
    90000008 b9400108 6b0801bf 540004ca 90000008 b9400108 7100051f 5400014b
    90000009 b9400129 6b0901bf 540003ab 9000000a b940014a 0b090149 6b0901bf
    5400030a 90000009 0b04022b b940012a 6b0a023f 1a8ab229 7100023f 1a89b3e9
    6b0a017f 1a8ab16a 7100017f 1a8ab3ea 7100051f 5400010b 9000000b b940016b
    6b0b013f 0b080168 1a8bc129 6b08015f 1a88b14a 2a0903e8 aa0a8114 14000002
    aa1f03f4 d360fe88 6b14011f 5400122d 90000009 f940012c 39405189 7100053f
    540000a1 12181c49 2a424129 33101c49 2a0903e2 9000000b 52bfe00e 9000000f
    910001ef 3940016b 90000010 91004180 b9400210 90000001 7100017f 90000012
    32009fe9 1a9f11cc 9a8f100e 1a9013ef b94001ce 90000000 b9400030 0b0d01e1
    f940000f 90000000 9b0e7da5 53037c24 b9400000 9000000e f9400246 d10401ed
    f94001ce 7100021f 1b047c0f 531d0830 90000012 90000000 90000001 b9400252
    f9400000 b9400021 fa4019c4 320983ea 33005c4c f90007ed 53083c44 12009c42
    8b0508c5 cb31c071 1a9f17e3 90000006 52800027 14000004 6b08027f 2a1303f4
    54000a8a 6b1403f3 12000a95 12000a73 5a9346b3 4b130293 11002273 6b08027f
    1a88b276 6b14027f 1a96b293 360000a3 aa1f03f5 6b13029f 54fffe0a 1400000b
    0b540df6 f94007ed 2a1002b5 787659d6 8b1621b7 f10002df 8b354af5 9a9503f5
    6b13029f 54fffcaa 93407e97 93407e78 8b34c8b4 8b170236 cb170317 aa1503f8
    14000019 52a01ffb 52001f3c 0a09035e 1b19284d 2a04037b 0a5a213a 1b1c37cd
    1b192b79 7100017f 1b1c6759 0a4d213a 0a59213b 0b0d034d 0a4d212d 0b190379
    12089f39 2a0d032d 12005db9 1a9911ba b900029a f10006f7 91001294 91001318
    54fff8c0 384016d9 34ffff79 b4000055 b900031f 7103ff3f 2a0c03fa 54fffea0
    b940029a 3707fc0b 53187f5c 2a1f03fb 92405f5a 7103fb9f 54fffb81 6b12035f
    54fffb42 b87a781c 390000c7 340000c1 12181f9a 2a1f03fb 33101f9a 33105f9a
    17ffffd2 2a1f03fb 12005f9a 17ffffcf a9454ff4 a94457f6 a9435ff8 a94267fa
    a9416ffc f84607fe d65f03c0
""".split())


# 從已裁切資料列的入口到原函式返回，只放寬圖層混色狀態位址的重定位欄位。
BOLD_GLYPH_ROW = tuple(int(word, 16) for word in """
    14000006 2a1003fc 6b0802ff 2a1703f9 2a1c03f0 54000e4a 6b1903eb 12000977
    12000b2b 5a974577 4b170337 110022f7 6b0802ff 1a88b2f8 6b1902ff 1a98b337
    360000b3 aa1f03f8 6b17033f 54fffdca 1400000a 0b590c18 2a01016b 78785a58
    8b1821fa f100031f 8b2b4b4b 9a8b03f8 6b17033f 54fffc8a 93407f39 93407efa
    aa1803fb 14000018 52001f8b 0a0d03d0 1b023b94 0a5e21b6 1b0b5210 7100013f
    1b113b94 1b0b52cb 0a5021b4 0a4b21b6 0b100290 0a5021b0 0b0b02cb 0a0c016b
    2a10016b 12005d70 1a90116b b839794b 91000739 9100137b 2a1c03f0 eb19035f
    54fff940 eb07033f 540000aa 3879687c 2a10038b 350000ab 17fffff6 2a1f03fc
    2a10038b 34fffe6b b4000058 b900037f 7103fe1f 2a1503eb 54fffda0 7103ff9f
    54000061 2a1503eb 34fffd30 b879794b 2a0b03fe 37000229 53187d7e 7103fbdf
    92405d7e 540001a1 6b0403df 54000162 b87e78ab 90000014 52800036 39000296
    340000a6 12181d7e 33101d7e 33105d7e 14000002 12005d7e 7103ff9f 2a1503eb
    54fffa60 34000270 52801feb 0a0d03d6 1b023a14 4b10016b 0a5e21be 1b113a10
    1b0b52d4 7100013f 1b0b43cb 0a5421b0 0a4b21b6 0b140210 0a5021b0 0b0b02cb
    0a0c016b 2a10016b 12005d70 1a90117e 35fff5dc 2a1e03eb 17ffffbd a9454ff4
    a94457f6 a9435ff8 a94267fa a9416ffc f84607fe d65f03c0
""".split())


# 已裁切主像素寫入後，從邊緣索引查找到函式返回的指令配置。
COVERAGE_TAIL = tuple(int(word, 16) for word in """
    94000000 b4001020 b81fc3b7 aa1503f7 90000015 aa0003e8 b9400009 f94002a0
    aa1c03ea 32009fed 34000169 51000529 5280030b 9bab0129 b940052b 6b16017f
    540000a1 b9400928 0a4821b8 0a0d011a 14000022 9000000e 9000000b b94001c9
    b940016b 6b0b013f 54000241 f90003e8 531f7928 7100013f 52808009 1a880136
    52800308 9ba87ec1 94000000 b4000ce0 9000000e 90000008 aa1c03ea b94001c9
    b9000116 f94003e8 32009fed f90002a0 5280030b 1100052c 4e040f60 9bab0129
    b90001cc b900010c 79000133 79000534 b900053f 3c808120 9e670141 d344fd48
    4e080d40 9000000b 3200cfea 1e270344 3dc00162 4e080d43 4e181d01 b9400d28
    6ee24400 6f00e622 0a0d010a 4e0c1d44 52a01fea 4e231c21 4e231c00 4f000503
    4e205800 4e205821 6e202800 6e202821 6e602800 6e602821 6ea02800 6ea02821
    4e801820 4ea29403 fd400920 6f3c0461 6e180403 2f07b7e0 6e180404 4e0c1d03
    90000008 3dc00105 90000008 39400108 7100011f 6ea54460 6ea18443 1a9f114a
    2a19014a 4e040d45 b85fc3aa 6ea08442 6f07b7e0 4ea39c84 4e041f03 4e040d46
    6e040440 4ea19ca2 4ea69424 4f048401 4ea09462 4ea18480 6f05e544 6f380403
    4ea18441 6f0737e3 6f380422 4ea08460 6f0737e2 0e020d03 b8737ae8 6f380400
    4ea18441 b9000528 2f10a462 6ea41c20 4f3f5441 4ea01c02 4ea0a821 6f0777e2
    6ee11c40 3c808120 a9464ff4 a94557f6 a9445ff8 a94367fa a9426ffc a9417bfd
    9101c3ff d65f03c0 f94003e8 b900011f 17fffff6
""".split())


def match_coverage_tail(binary, coverage, edge_slot):
    if not coverage or not edge_slot or "coverage_quadrants" not in coverage:
        return {}
    masks = {idx: 0x9f00001f for idx, word in enumerate(COVERAGE_TAIL) if word & 0x9f000000 == 0x90000000}
    masks.update(dict.fromkeys((7, 23, 24, 39, 40, 43, 48, 60, 89, 91), 0xffc003ff))
    masks.update(dict.fromkeys((0, 34), 0xfc000000))
    references = {'edges': (4, 7, 8), 'count': (21, 23, 4), 'capacity': (22, 24, 4), 'bar': (90, 91, 1)}
    candidates = []
    for entry, words, code in instruction_blocks(binary, COVERAGE_TAIL, 130, masks):
        call = words[0]
        if entry + ((call & 0x1ffffff) - (call & 0x2000000)) * 4 != edge_slot["entry"]:
            continue
        quadrants = coverage["coverage_quadrants"]
        if quadrants["entry"] != entry + 216:
            continue
        fields = {name: referenced_address(entry, words, *ref) for name, ref in references.items()}
        if fields["bar"] != quadrants["bar"]:
            continue
        addresses = {**edge_slot["addresses"], **fields, "resume": entry + 130 * 4}
        candidates.append({"entry": entry, "code": [{"entry": entry, "code": code}], "addresses": addresses})
    return {"coverageTail": candidates[0]} if len(candidates) == 1 else {}


# 視埠裁切、畫布與色彩格式的指令須與已驗證的像素混色和四象限路徑相接。
COVERAGE_ENTRY = tuple(int(word, 16) for word in """
    b100047f 54000980 b4002303 d101c3ff a9017bfd a9026ffc a90367fa a9045ff8
    a90557f6 a9064ff4 910043fd 90000008 90000009 b9800108 b9800129 8b20c113
    8b21c129 2a130128 37f82028 90000008 b9400108 6b08027f 54001faa 90000008
    b9400108 6b08013f 54001f2a 90000008 b9400108 7100051f 5400022b 9000000a
    b940014a 6b0a027f 54001e2b 0b080148 6b08027f 54001dca 90000008 b9400108
    6b08013f 54001d4b 9000000a b940014a 0b080148 6b08013f 54001caa 90000008
    9000000a 9000000c 9100018c 39400108 f940014a 9000000d 7100011f 9100414b
    f94001ad 9a8c116b 9000000c 3940514e b940016b b940018c 9b097d6b 1a8c13ea
    710005df 8b0b09b5 540000a1 12181c4b 2a42416b 33101c4b 2a0b03e2 b8737ab6
    0b090154 360000c8 52a01fe9 2a1603fb 1400001c 52801fe3 14000000 53187eca
    2a1f03e9 92405edb 7103f95f 540002a1 9000000a b940014a 6b0a037f 54000222
    90000009 9000000a 9000000c f9400129 b940014b 5280002d 3900018d b87b792a
    340000cb 12181d5b 2a1f03e9 33101d5b 33105d5b 14000003 2a1f03e9 12005d5b
""".split())


def match_resolved_coverage(binary, edge_slot):
    if not edge_slot:
        return {}
    # 從已解析主題色的混色入口，驗證到同一函式的返回指令。只遮去重定位欄位。
    prefix = struct.pack("<4I", 0x9e670120, 0x12009f9b, 0x53087f8c, 0x53083c1a)
    masks = dict.fromkeys((43, 60, 61, 75, 76, 96, 128, 130), 0x9f00001f)
    masks.update(dict.fromkeys((46, 62, 63, 78, 79, 82, 87, 99, 129, 131), 0xffc003ff))
    masks.update(dict.fromkeys((41, 73), 0xfc000000))
    digest = "63009d9c05ffa68a83e149faea74d67268eecbd3e5d6b3069f59aeaad2849920"
    candidates = []
    literals = ((96, 99, struct.pack("<2q", -32, -36)), (128, 129, struct.pack("<4i", -4, -8, -8, -8)))
    readonly = tuple(segments(binary, require=4))
    for base, section in segments(binary):
        pos = section.find(prefix)
        while pos >= 0:
            code = section[pos:pos + 177 * 4]
            entry = base + pos
            pos = section.find(prefix, pos + 1)
            if entry % 4 or len(code) != 177 * 4:
                continue
            words = struct.unpack("<177I", code)
            normalized = struct.pack("<177I", *(word & masks.get(i, 0xffffffff) for i, word in enumerate(words)))
            if hashlib.sha256(normalized).hexdigest() != digest:
                continue
            call = words[41]
            target = entry + 41 * 4 + ((call & 0x1ffffff) - (call & 0x2000000)) * 4
            if target != edge_slot["entry"]:
                continue
            fields = {"edges": (43, 46, 8), "count": (60, 62, 4), "capacity": (61, 63, 4), "bar": (130, 131, 1)}
            addresses = {key: referenced_address(entry, words, *field) for key, field in fields.items()}
            repeats = (("edges", 43, 82, 8), ("count", 75, 78, 4), ("count", 75, 87, 4), ("capacity", 76, 79, 4))
            if any(referenced_address(entry, words, page, use, size) != addresses[key] for key, page, use, size in repeats):
                continue
            blocks = [{"entry": entry, "code": code.hex()}, *edge_slot["code"]]
            for page, load, literal in literals:
                address = referenced_address(entry, words, page, load, 16)
                if not any(b <= address and data[address-b:address-b+16] == literal for b, data in readonly):
                    break
                blocks.append({"entry": address, "code": literal.hex()})
            else:
                addresses = {**edge_slot["addresses"], **addresses}
                addresses["resume"] = entry + 169 * 4
                candidates.append({"entry": entry, "code": blocks, "addresses": addresses})
    return {"resolvedCoverage": candidates[0]} if len(candidates) == 1 else {}


def match_coverage_entry(binary, coverage, tail):
    if not coverage or not tail:
        return {}
    pixel = coverage["coverage_pixel"]
    fields = {"tx": (11, 13, 4), "ty": (12, 14, 4), "width": (19, 20, 4), "height": (23, 24, 4),
              "cw": (27, 28, 4), "cx": (31, 32, 4), "cy": (38, 39, 4), "ch": (42, 43, 4),
              "canvas": (53, 56, 8), "display": (48, 52, 8), "layerCount": (84, 85, 4)}
    masks = {i: 0x9f00001f for i, word in enumerate(COVERAGE_ENTRY) if word & 0x9f000000 == 0x90000000}
    masks.update(dict.fromkeys((13, 14, 20, 24, 28, 32, 39, 43, 50, 51, 52, 56, 61, 85, 91, 92, 94), 0xffc003ff))
    masks[78] = 0xfc000000
    prefix_length = len(COVERAGE_ENTRY) * 4
    tail_code = tail["code"][0]
    for entry, words, code in instruction_blocks(binary, COVERAGE_ENTRY, 0, masks):
        if entry + prefix_length != pixel["entry"] or pixel["entry"] + len(bytes.fromhex(pixel["code"])) != tail["entry"]:
            continue
        positions = {name: referenced_address(entry, words, *reference) for name, reference in fields.items()}
        if (positions["width"] != referenced_address(entry, words, 49, 50, 1) or
                tail["addresses"]["bar"] != referenced_address(entry, words, 47, 51, 1) or
                any(positions[name] % scale for name, (_, _, scale) in fields.items())):
            continue
        layout = min(positions.values())
        length = max(positions[name] + scale for name, (_, _, scale) in fields.items()) - layout
        if length > 4096:
            continue
        offsets = {name: address - layout for name, address in positions.items()}
        blocks = [{"entry": entry, "code": code + pixel["code"] + tail_code["code"]}]
        return {"coverageEntry": {"entry": entry, "code": blocks, "layout": layout,
                                  "length": length, "offsets": offsets,
                                  "barHeight": referenced_address(entry, words, 58, 61, 4)}}
    return {}


def match_glyph_row(binary):
    masks = {i: 0x9f00001f for i, word in enumerate(GLYPH_ROW) if word & 0x9f000000 == 0x90000000}
    masks.update(dict.fromkeys((9, 10, 17, 21, 25, 29, 35, 47, 61, 72, 73, 76,
                                86, 88, 92, 94, 96, 103, 104, 105, 194), 0xffc003ff))
    matches = [{"start": start, "entry": start + 0x1d4, "resume": start + 0x330, "code": code}
               for start, _, code in instruction_blocks(binary, GLYPH_ROW, 153, masks)]
    result = {"glyphRow": matches[0]} if len(matches) == 1 else {}
    bold = [{"start": start, "entry": start, "resume": start + 0x1dc, "code": code}
            for start, _, code in instruction_blocks(binary, BOLD_GLYPH_ROW, 0, {85: 0x9f00001f, 87: 0xffc003ff})]
    if len(bold) == 1:
        result["boldGlyphRow"] = bold[0]
    return result


# 核對整個 AArch64 函式。只放寬連結時寫入的位址與呼叫位移。
BOLD_GLYPH_ENTRY = tuple(int(word, 16) for word in """
    d102c3ff a9057bfd a9066ffc a90767fa a9085ff8 a90957f6 a90a4ff4 910143fd
    90000009 9000000a 2a0403e8 b9800129 b940014a aa1f03f6 7100049f f90013e3
    8b21c129 0b00014f 5400058b 37f80569 9000000a b940014a 6b0a013f 540004ea
    9000000a b940014a 7100055f 5400014b 9000000b b940016b 6b0b013f 540003cb
    9000000c b940018c 0b0b018b 6b0b013f 5400032a 9000000b 0b0801ed b940016c
    110005ae 6b0c01ff 1a8cb1eb 710001ff 1a8bb3eb 6b0c01df 1a8da58c 310005bf
    1a8cb3ec 7100055f 5400010b 9000000d b94001ad 6b0d017f 0b0a01aa 1a8dc16b
    6b0a019f 1a8ab18c 2a0b03ea aa0c8156 14000002 aa1f03f6 d360fec6 b9001fef
    6b1600df 5400276d 9000000a 2a1603fe f940014a 3940514b 7100057f 540000a1
    12181c4b 2a42416b 33101c4b 2a0b03e2 90000005 9100414a 9000000c 9100018c
    394000ab 9000000d 9000000e 90000007 f94001ad 7100017f b94001ce b94000ef
    9a8c114a 52bfe00c b9401ff0 b940014a 1a9f1194 1a8e13ec 710001ff 33005c54
    2a1f03e4 9b097d4a 0b090189 0b080216 8b0a09ba 1a9f156a 6b1e021f b81e43aa
    540000aa 2a3003e8 f94013ea 0b0803c8 3868c944 53037d28 f94013ea 6b1600df
    1a96b0d5 32089ff8 32009ff9 b81f83a8 531d0928 90000009 cb30c157 f9400129
    320983fb b81dc3a8 2a3003e8 93407edc b9000fe8 53083c48 4f006442 b81e03b5
    b81f43a8 12009c48 b81fc3a8 90000008 b9400108 f9000bf6 f81e83b7 14000005
    2a0403f2 6b0603df 2a1203e4 54001e2a 2a1e03f7 2a1503ea 2a0603fe 34000608
    2a1503ea 2a0603fe b40005a9 9000000a b85f83ab 12000aec b940014a 1b0b7d4b
    6b1703ea 1200094a 5a8a458a 0b570d6d 4b0a02ea 1100214a 786d592d b400018d
    9000000e f94001ce 8b0d21cd b85dc3ae f10401ad 2a0e018c 8b2c49b0 54000221
    6b06015f 540000ab 1400000e aa1f03f0 6b06015f 5400016a 8b2b452b 11001d4c
    7100015f 1a8ab18c 13037d8c 786cd96c 3500008c 1100214a 6b06015f 54ffff0b
    6b06015f 1a86b15e 6b1603df 1a96b3ca b4000070 2a1f03f3 14000047 4b17014a
    7100115f 5400084b 8b37cb40 b85e43ab 370003ab b94000eb 2a1f03ec 121e714d
    aa0003ee 2a0a03ef 52a04011 4e040d60 3cc105c1 4ea28421 6ea13401 6eb0a821
    1e260030 370000d0 510011ef 1100118c 71000dff 54fffee8 2a0d03ec 6b0a019f
    54000622 2a0c03ec b86c780d 0b1101ad 6b0b01bf 54001363 9100058c eb0c015f
    54ffff41 721e7555 54000540 93407ee8 b9401fe9 f94013f9 2a1503e2 2a1403e3
    52800025 cb29c108 52800033 aa0603f6 aa0703f8 aa1e03fb 8b080321 94000000
    b9400fe8 0b1702ae 4f006442 90000009 aa1603e6 f9400bf6 0b0801c8 f9400129
    aa1b03fe 3868cb24 90000008 aa1803e7 b9400108 32089ff8 320983fb 90000005
    32009ff9 aa1f03f0 1400000d aa1f03f0 52800033 2a1703ee 6b1e01df 54fff02a
    1400000a 2a0c03ea 721e7555 54fffb01 aa1f03f0 52800033 2a1703ee b85e03b5
    6b1e01df 54ffeeea 394000aa 9000000c 9000000d 52a01fef b85f43b2 b94000eb
    7100015f f940018c b94001ad 1a9f11f1 93407dce 93407fcf cb37ca10 f85e83b7
    2a120231 14000018 b85fc3a3 52001e41 0a190002 0a402320 7100015f 1b036e43
    1b010c42 1b126e23 1b010c00 0a422321 0a402323 0b020021 0a412321 0b000060
    0a180000 2a010000 12005c01 1a811001 b82e7b41 910005ce 2a1203e4 eb0e01ff
    54ffea20 eb1c01df 540000aa 386e6af2 2a040240 350000a0 17fffff7 2a1f03f2
    2a040240 34fffe80 37000053 b82e7a1f 7103fc9f 2a1403e1 54fffdc0 7103fe5f
    54000061 2a1403e1 34fffd44 b86e7b41 2a0103e0 3700022a 53187c20 7103f81f
    92405c20 540001a1 6b0b001f 54000162 b8607981 90000000 52800022 39000002
    340000ad 12181c20 33101c20 33105c20 14000002 12005c20 7103fe5f 2a1403e1
    54fffa80 34000284 b85fc3a3 52801fe1 0a190002 4b040021 0a402320 7100015f
    1b036c83 1b010c42 1b046e23 1b010c00 0a422321 0a402323 0b020021 0a412321
    0b000060 0a180000 2a010000 12005c01 1a811000 35fff5b2 2a0003e1 17ffffbd
    2a0c03ea 721e7555 54ffed21 17ffff91 a94a4ff4 a94957f6 a9485ff8 a94767fa
    a9466ffc a9457bfd 9102c3ff d65f03c0
""".split())


def match_bold_glyph_entry(binary, coverage, tail, span):
    if not coverage or not tail or not span:
        return {}
    geometry = {"tx": (9, 12, 4), "ty": (8, 11, 4), "width": (37, 39, 4), "height": (20, 21, 4),
                "cw": (24, 25, 4), "cx": (51, 52, 4), "cy": (28, 29, 4), "ch": (32, 33, 4),
                "canvas": (81, 84, 8), "display": (66, 68, 8), "layerCount": (83, 87, 4)}
    live = {"bar": (76, 80, 1), "index": (117, 119, 8), "count": (131, 132, 4),
            "columns": (147, 150, 4), "tiles": (160, 161, 8)}
    loads = (11, 12, 21, 25, 29, 33, 39, 52, 68, 79, 80, 84, 86, 87, 119, 132, 150, 161, 197,
             247, 252, 274, 279, 281, 282, 343)
    masks = {i: 0x9f00001f for i, word in enumerate(BOLD_GLYPH_ENTRY) if word & 0x9f000000 == 0x90000000}
    masks.update(dict.fromkeys(loads, 0xffc003ff))
    masks[239] = 0xfc000000
    matches = []
    for entry, words, code in instruction_blocks(binary, BOLD_GLYPH_ENTRY, 0, masks):
        if any(referenced_address(entry, words, *ref) != coverage["layout"] + coverage["offsets"][name]
               for name, ref in geometry.items()):
            continue
        if any(referenced_address(entry, words, *ref) != tail["addresses"][name]
               for name, ref in live.items()):
            continue
        if (referenced_address(entry, words, 82, 86, 4) != coverage["barHeight"] or
                referenced_address(entry, words, 78, 79, 1) != coverage["layout"] + coverage["offsets"]["width"] or
                referenced_address(entry, words, 243, 247, 8) != tail["addresses"]["index"] or
                referenced_address(entry, words, 250, 252, 4) != tail["addresses"]["count"]):
            continue
        call = words[239]
        target = entry + 239 * 4 + ((call & 0x1ffffff) - (call & 0x2000000)) * 4
        if target == span["entry"]:
            matches.append({"entry": entry, "code": [{"entry": entry, "code": code}]})
    return {"boldGlyphEntry": matches[0]} if len(matches) == 1 else {}


def elf_section(binary, name):
    offset, size, count, strings = struct.unpack_from("<Q10xHHH", binary, 40)
    sections = [struct.unpack_from("<IIQQQQIIQQ", binary, offset + size * i) for i in range(count)]
    start, length = sections[strings][4:6]
    names = binary[start:start + length]
    for section in sections:
        if names[section[0]:].split(b"\0", 1)[0] == name.encode():
            start, length = section[4:6]
            return binary[start:start + length]
    return b""


def literal_template(obj, function, width=None):
    # 除了連結後的位址，同時比對原始指令與讀取的向量常數。
    address, body, dump = symbol(obj, function)
    relocations = re.findall(r"^\s*([\da-f]+):\s+(R_AARCH64_\w+)\s+(\S+)", dump, re.M)
    if not 32 <= len(body) <= 2048 or len(body) % 4 or len(relocations) != dump.count("R_AARCH64_"):
        return {}
    pattern = list(struct.unpack(f"<{len(body) // 4}I", body))
    # ADRP + ADD 取得整段唯讀表的起點，向量載入則以元素寬度為位移單位。
    if width is None:
        section = ".rodata"
        load_relocation, load_opcode, scale = "R_AARCH64_ADD_ABS_LO12_NC", 0x91000000, 1
        width = len(elf_section(Path(obj).read_bytes(), section))
        if not 0 < width <= 256:
            return {}
    else:
        scale = width
        load_relocation = f"R_AARCH64_LDST{width * 8}_ABS_LO12_NC"
        section = f".rodata.cst{width}"
        load_opcode = {8: 0xfd400000, 16: 0x3dc00000}[width]
    sites = {}
    for position, op, target in relocations:
        idx = (int(position, 16) - address) // 4
        if op not in ("R_AARCH64_ADR_PREL_PG_HI21", load_relocation) or not 8 <= idx < len(pattern):
            return {}
        if op in sites.setdefault(target, {}):
            return {}
        sites[target][op] = idx
    if len(sites) > 2:
        return {}
    literals = elf_section(Path(obj).read_bytes(), section) if sites else b""
    pairs, masks = [], {}
    for target, entries in sites.items():
        match = re.fullmatch(re.escape(section) + r"(?:\+0x([\da-f]+))?", target)
        if not match or len(entries) != 2:
            return {}
        page = entries["R_AARCH64_ADR_PREL_PG_HI21"]
        load = entries[load_relocation]
        start = int(match[1] or "0", 16)
        value = literals[start:start + width]
        if (len(value) != width or page >= load or pattern[page] & 0x9f000000 != 0x90000000 or
                pattern[load] & 0xffc00000 != load_opcode or
                pattern[page] & 31 != (pattern[load] >> 5) & 31):
            return {}
        pairs.append((page, load, value.hex()))
        masks[page], masks[load] = 0x9f00001f, 0xffc003ff
    for idx, mask in masks.items():
        pattern[idx] &= mask
    return tuple(pattern), masks, pairs, scale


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


def match_backdrop_row(binary):
    # 從混色的兩筆載入找掃描線。核對邊界、RGBA 內插、雜點與迴圈返回的指令。
    loads = struct.pack("<2I", 0xb8717886, 0xb87178a7)
    candidates = []
    for base, segment in segments(binary):
        pos = segment.find(loads)
        while pos >= 0:
            start = pos - 0x30
            pos = segment.find(loads, pos + 1)
            if start < 0 or (base + start) % 4:
                continue
            code = segment[start:start + 0x180]
            if len(code) != 0x180:
                continue
            # 列尾分支位移依連結布局變動。非模糊分支由客體執行。
            verified = code[:16] + bytes([code[16] & 31, 0, 0, code[19]]) + code[20:0xf4] + code[0x14c:]
            if hashlib.sha256(verified).hexdigest() == "8d4de4ca1ca87eba633d51581275d1d24e53f40135b2f85ccb8954b062bf8bae":
                candidates.append({"start": base + start, "entry": base + start + 0x30,
                                   "resume": base + start + 0x34, "code": code.hex()})
    return {"backdropRow": candidates[0]} if len(candidates) == 1 else {}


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
    entry = re.search(rf"^([\da-f]+) <{name}>:", dump, re.M)
    if entry is None:
        return 0, b"", dump
    address = int(entry[1], 16)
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


def compile_call_tree(entry, objects, memory, external):
    compiled = {}
    pending = [entry]
    while pending:
        name = pending.pop()
        if name in compiled or name in external or name in memory:
            continue
        if name not in objects:
            return {}
        address, body, dump = symbol(objects[name], name)
        calls = {int(site, 16) - address: target for site, target in re.findall(
            r"^\s*([\da-f]+):\s+R_AARCH64_CALL26\s+(\w+)", dump, re.M)}
        calls.update((int(site, 16) - address, target) for site, target in re.findall(
            r"^\s*([\da-f]+):\s+9[4-7][\da-f]{6}\s+bl\s+0x[\da-f]+ <(\w+)>", dump, re.M))
        # 編譯器會把函式結尾的呼叫轉成直接跳轉。兩種指令都要核對目的地與操作碼。
        jumps = {int(site, 16) - address: target for site, target in re.findall(
            r"^\s*([\da-f]+):\s+R_AARCH64_JUMP26\s+(\w+)\s*$", dump, re.M)}
        if not body or dump.count("R_AARCH64_") != dump.count("R_AARCH64_CALL26") + len(jumps):
            return {}
        if calls.keys() & jumps.keys():
            return {}
        calls.update(jumps)
        compiled[name] = body, calls, jumps
        pending.extend(calls.values())

    return compiled


def match_call_tree(binary, entry, objects, memory, external, verified_functions=None):
    compiled = compile_call_tree(entry, objects, memory, external)
    if not compiled:
        return {}
    return verify_call_tree(binary, entry, compiled, memory, external, verified_functions)


def desktop_reference(memory, image_routines):
    # 僅保留無外部相依的指令與可驗證的分支，不寫入桌面位址。
    names = ("graphics_try_scale_bitmap", "graphics_scale_bitmap")
    objects = dict.fromkeys(names, image_routines)
    scale = compile_call_tree(names[0], objects, {"memcpy": memory["memcpy"]}, ())
    return {"memory": {name: body.hex() for name, (_, body, dump) in memory.items()
                       if body and "R_AARCH64_" not in dump},
            "scale": {name: (body.hex(), calls, list(jumps))
                      for name, (body, calls, jumps) in scale.items()}}


def tree_template(entry, objects, memory, external):
    compiled = compile_call_tree(entry, objects, memory, external)
    return {name: (body.hex(), calls, sorted(jumps)) for name, (body, calls, jumps) in compiled.items()}


def damage_template(obj, memory):
    symbols = subprocess.check_output(["xcrun", "llvm-nm", "--defined-only", "--format=posix", obj], text=True)
    names = re.findall(r"^(\w+) [tT] ", symbols, re.M)
    literals = {"layer_row": literal_template(obj, "layer_row", 16)}
    if "middle_gap" in names:
        table = literal_template(obj, "middle_gap")
        if table:
            literals["middle_gap"] = table
    tree = tree_template("graphics_damage_with_layer_update", dict.fromkeys(names, obj), memory,
                         ("memcmp", "malloc", "free", *literals))
    return tree, literals


def match_damage(binary, obj, memory):
    return match_damage_template(binary, damage_template(obj, memory), memory)


def drawing_templates(damage, font, icons, images, memory, fonts):
    # 只保留由建置物件檔取得的機器碼與重定位規則，客體不提供任何範本。
    routines = {}
    def routine(key, name, objects, external=()):
        routines[key] = (name, tree_template(name, objects, {}, external), external)

    routine("videoBlendRow", "graphics_video_blend_row", {"graphics_video_blend_row": images})
    routine("videoBlendBitmap", "graphics_video_blend_bitmap", {"graphics_video_blend_bitmap": images})
    routine("iconStroke", "stroke", {"stroke": icons}, ("floorf", "ceilf", "fminf", "fmaxf", "sqrtf"))
    raster, bitmap = "stbtt_Rasterize", "stbtt_MakeGlyphBitmapSubpixel"
    objects = dict.fromkeys((raster, bitmap, "stbtt__tesselate_curve", "stbtt__tesselate_cubic",
                             "stbtt__sort_edges_quicksort"), font)
    external = ("malloc", "free", "longjmp", "memset", "fabs", "sqrt")
    routine("fontRaster", raster, objects, external)
    if fonts:
        routine("fontBitmap", bitmap, objects, (*external, "stbtt_GetGlyphShape", "stbtt_GetGlyphBox", "floor"))
    literals = {"prepareVideoGlass": literal_template(images, "graphics_prepare_video_glass", 16),
                "glyphSpan": literal_template(font, "linux_blend_glyph_span", 8)}
    _, body, dump = symbol(font, "linux_blend_bitmap_pixels")
    # 只接受已通過逐像素驗證的獨立函式。
    if "R_AARCH64_" not in dump and hashlib.sha256(body).hexdigest() == "71c2128d21d6f4428a01b50ab34350a03d69af551537cf88f6a26042138638d9":
        literals["alphaMask"] = (struct.unpack(f"<{len(body) // 4}I", body), {}, [], 1)
    return {"damage": damage_template(damage, memory), "literals": literals, "routines": routines, "fonts": fonts}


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


DESKTOP = "opt/agenticos/agenticos-desktop"
FONT_DIR = "usr/share/fonts/agenticos"


def profile_inputs(source):
    """從已驗章的目錄或既有 rootfs 封存檔讀取相同的桌面與字型。"""
    fonts = {}

    def add_font(name, size, stream):
        magic = stream.read(4)
        if magic != b"\x00\x01\x00\x00":
            return
        digest = hashlib.sha256(magic)
        length = len(magic)
        for block in iter(lambda: stream.read(256 * 1024), b""):
            digest.update(block)
            length += len(block)
        if length != size:
            raise ValueError(f"字型大小變更 {name}")
        fonts["/" + name] = {"length": length, "sha256": digest.hexdigest()}

    if source.is_dir():
        # Mac 建置已有獨立的解包目錄。避免跟隨套件連結讀到目錄外的檔案。
        root = source.resolve()
        desktop = root / DESKTOP
        if desktop.resolve() != desktop or not desktop.is_file():
            raise ValueError("桌面執行檔必須是解包目錄內的一般檔案")
        directory = root / FONT_DIR
        if directory.resolve() == directory and directory.is_dir():
            for file in directory.iterdir():
                if not file.name.endswith(".ttf") or file.is_symlink() or not file.is_file():
                    continue
                size = file.stat().st_size
                if 1024 <= size <= 32 * 1024 * 1024:
                    with file.open("rb") as stream:
                        add_font(FONT_DIR + "/" + file.name, size, stream)
        return desktop.read_bytes(), fonts

    # iPad 需要保留 rootfs。依封存順序讀取，避免為了提取檔案反覆倒帶解壓。
    program = None
    with tarfile.open(source, "r:gz") as archive:
        for member in archive:
            name = member.name.removeprefix("./")
            if name == DESKTOP:
                if not member.isfile():
                    raise ValueError("封存的桌面執行檔必須是一般檔案")
                with archive.extractfile(member) as stream:
                    program = stream.read()
            elif (member.isfile() and name.rpartition("/")[0] == FONT_DIR
                  and name.endswith(".ttf") and 1024 <= member.size <= 32 * 1024 * 1024):
                with archive.extractfile(member) as stream:
                    add_font(name, member.size, stream)
    if program is None:
        raise ValueError("封存檔缺少桌面執行檔")
    return program, fonts


def desktop_profile(program, orb, damage, image_routines, memory, templates):
    digest = hashlib.sha256(program).hexdigest()
    metadata = match(program, symbol(orb, "graphics_orb_blit"), symbol(orb, "stretch"), memory["memcpy"])
    metadata.update(match_bulk(program, memory))
    metadata.update(match_panel_rows(program, metadata.get("bulkMemory", {}).get("memcpy")))
    metadata.update(match_source_rows(program, metadata.get("bulkMemory", {}).get("memcpy")))
    metadata.update(match_drawing(program, templates, memory))
    if "damage" not in metadata:
        metadata.update(verified_damage(program, digest))
    metadata.update(match_orb_mask(program, orb, damage, memory))
    metadata.update(match_legacy_clock(program))
    metadata.update(match_pixel_rows(program))
    scale_memory = {"memcpy": memory["memcpy"]}
    scale = match_call_tree(program, "graphics_try_scale_bitmap",
                            {name: image_routines for name in ("graphics_try_scale_bitmap", "graphics_scale_bitmap")},
                            scale_memory, ())
    if not scale:
        scale = match_call_tree(program, "graphics_scale_bitmap", {"graphics_scale_bitmap": image_routines},
                                scale_memory, ())
    if scale:
        metadata["scaleBitmap"] = scale
    metadata.update(match_image_index_row(program, scale))
    metadata.update(match_layer_color_rows(program))
    mixed = match_mixed_layer_row(program)
    if mixed:
        metadata["mixedLayerRow"] = mixed
    metadata.update(match_resize_loops(program))
    metadata.update(match_rectangle(program))
    metadata.update(match_backdrop_row(program))
    metadata.update(match_backdrop_samples(program))
    metadata.update(match_status_fill(program))
    metadata.update(match_glow_fill(program))
    metadata.update(match_vector_rows(program))
    metadata.update(match_coverage(program))
    metadata.update(match_glyph_row(program))
    memset = metadata.get("bulkMemory", {}).get("memset")
    metadata.update(match_edge_clear(program, memset))
    metadata.update(match_edge_slot(program, memset))
    metadata.update(match_resolved_coverage(program, metadata.get("edgeSlot")))
    metadata.update(match_coverage_tail(program, metadata.get("coverageBlend"), metadata.get("edgeSlot")))
    metadata.update(match_coverage_entry(program, metadata.get("coverageBlend"), metadata.get("coverageTail")))
    metadata.update(match_bold_glyph_entry(program, metadata.get("coverageEntry"),
                                           metadata.get("coverageTail"), metadata.get("glyphSpan")))
    if metadata:
        metadata["desktopSHA256"] = digest
        metadata["desktopBytes"] = len(program)
    return metadata


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit("用法  prepare-orb-blitter.py ROOTFS_OR_DIRECTORY OUTPUT [PREVIOUS_DESKTOPS]")
    archive, output = map(Path, sys.argv[1:3])
    root = Path(__file__).resolve().parents[2]
    zig = os.getenv("AGENTICOS_ZIG") or shutil.which("zig") or "/opt/homebrew/bin/zig"
    program, fonts = profile_inputs(archive)
    with tempfile.TemporaryDirectory() as directory:
        orb, runtime, damage, font, icons = (
            str(Path(directory, name)) for name in ("orb.o", "runtime.o", "damage.o", "font.o", "icons.o"))
        image_routines = Path(directory, "image-routines.o")
        reference = image_routines.with_suffix(".c")
        reference.write_text('#define GRAPHICS_IMAGE_SCALE_LINKAGE __attribute__((noinline))\n'
                             '#include "image-scale.h"\n'
                             '#define GRAPHICS_VIDEO_BLEND_LINKAGE __attribute__((noinline))\n'
                             '#include "video-blend-row.h"\n'
                             '#define GRAPHICS_VIDEO_GLASS_LINKAGE __attribute__((noinline))\n'
                             '#include "video-glass.h"\n')
        command = [zig, "cc", "-target", "aarch64-linux-musl", "-O2", "-fno-builtin", "-c"]
        subprocess.run([*command, root / "linux/graphics/orb-raster.c", "-o", orb], check=True)
        subprocess.run([*command, root / "kernel/runtime.c", "-iquote", root / "build", "-o", runtime], check=True)
        subprocess.run([*command, root / "linux/graphics/damage.c", "-o", damage], check=True)
        subprocess.run([*command, "-std=c11", "-DAGENTICOS_LINUX", root / "linux/ui/font.c", "-o", font], check=True)
        subprocess.run([*command, "-std=c11", "-DAGENTICOS_LINUX", root / "linux/ui/icons.c", "-o", icons], check=True)
        subprocess.run([*command, "-std=c11", "-iquote", root / "linux/graphics", reference, "-o", image_routines], check=True)
        memory = {name: symbol(runtime, name) for name in ("memcpy", "memset")}
        templates = drawing_templates(damage, font, icons, image_routines, memory, fonts)
        metadata = desktop_profile(program, orb, damage, image_routines, memory, templates)
        del program  # 歷代桌面各自讀取，不保留現行版本的完整 ELF。
        reference = desktop_reference(memory, image_routines)
        # 壓縮一次供未收錄的桌面使用，歷代索引無須重複攜帶。
        drawing = json.dumps(templates, separators=(",", ":")).encode()
        reference["drawing"] = binascii.b2a_base64(zlib.compress(drawing, 9), newline=False).decode("ascii")
        metadata["desktopReference"] = reference

        def previous():
            if len(sys.argv) <= 3:
                return
            for elf in sorted(Path(sys.argv[3]).glob("*.elf")):
                code = elf.read_bytes()
                digest = hashlib.sha256(code).hexdigest()
                if digest != elf.stem or digest == metadata.get("desktopSHA256"):
                    continue
                profile = desktop_profile(code, orb, damage, image_routines, memory, templates)
                del code
                if profile:
                    yield profile

        write_index(output, metadata, previous())


if __name__ == "__main__":
    main()
