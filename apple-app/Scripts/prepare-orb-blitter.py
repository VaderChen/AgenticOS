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

# 編譯器產生的跨列填色迴圈，從首次跳到列首到最後一個回跳。退出位置隨連結改變。
VECTOR_ROWS = tuple(int(word, 16) for word in """
    14000006 eb0a01df 910005ce 8b0c01ef 8b0c016b 5400000a 37ffff73 7100211f
    aa0f03f1 aa0d03f2 5400006a aa1f03f2 14000006 f1002252 ad3f8220 91008231
    54ffffa1 aa0d03f2 8b120971 cb120212 f1000652 b8004629 54ffffc1 17ffffea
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


def match_literal_function(binary, obj, function, width=None):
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
        pairs.append((page, load, value))
        masks[page], masks[load] = 0x9f00001f, 0xffc003ff
    for idx, mask in masks.items():
        pattern[idx] &= mask
    read_only = tuple(segments(binary, require=4))
    matches = []
    for entry, words, code in instruction_blocks(binary, tuple(pattern), 0, masks):
        constants = []
        for page, load, value in pairs:
            location = referenced_address(entry, words, page, load, scale)
            if not any(location >= start and data[location-start:location-start+width] == value
                       for start, data in read_only):
                break
            constants.append({"entry": location, "code": value.hex()})
        else:
            matches.append({"entry": entry, "code": [{"entry": entry, "code": code}, *constants]})
    return matches[0] if len(matches) == 1 else {}


def match_glyph_span(binary, font):
    record = match_literal_function(binary, font, "linux_blend_glyph_span", 8)
    return {"glyphSpan": record} if record else {}


def match_alpha_mask(binary, font):
    _, body, dump = symbol(font, "linux_blend_bitmap_pixels")
    # 只接受已通過逐像素驗證的獨立函式，重新編譯後若指令有變就走客體路徑。
    if "R_AARCH64_" in dump or hashlib.sha256(body).hexdigest() != "71c2128d21d6f4428a01b50ab34350a03d69af551537cf88f6a26042138638d9":
        return {}
    words = struct.unpack(f"<{len(body) // 4}I", body)
    matches = [{"entry": entry, "code": [{"entry": entry, "code": code}]}
               for entry, _, code in instruction_blocks(binary, words, 0, {})]
    return {"alphaMask": matches[0]} if len(matches) == 1 else {}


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


def match_vector_rows(binary):
    loops = [{"start": start, "entry": start, "resume": start + 6 * 4, "widthOffset": 0, "code": code}
             for start, _, code in instruction_blocks(binary, VECTOR_ROWS, 6, {5: 0xff00001f})]
    return {"vectorRows": loops} if loops else {}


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


def match_call_tree(binary, entry, objects, memory, external, verified_functions=None):
    sections = tuple(segments(binary))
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


def match_damage(binary, obj, memory):
    entry = "graphics_damage_with_layer_update"
    # 由物件檔列舉候選函式，只比對入口能呼叫到的部分，涵蓋編譯器拆出的共用函式。
    symbols = subprocess.check_output(["xcrun", "llvm-nm", "--defined-only", "--format=posix", obj], text=True)
    names = re.findall(r"^(\w+) [tT] ", symbols, re.M)
    # 底圖重繪時會重建列索引，同時核對 layer_row 的機器碼、呼叫目的地與向量常數。
    row = match_literal_function(binary, obj, "layer_row", 16)
    table = match_literal_function(binary, obj, "middle_gap") if "middle_gap" in names else None
    verified = {name: item for name, item in (("layer_row", row), ("middle_gap", table)) if item}
    record = match_call_tree(binary, entry, dict.fromkeys(names, obj), memory,
                             ("memcmp", "malloc", "free", "layer_row", *verified), verified)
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


def match_font_acceleration(binary, font, fonts):
    raster = "stbtt_Rasterize"
    bitmap = "stbtt_MakeGlyphBitmapSubpixel"
    helpers = ("stbtt__tesselate_curve", "stbtt__tesselate_cubic", "stbtt__sort_edges_quicksort")
    objects = dict.fromkeys((raster, bitmap, *helpers), font)
    external = ("malloc", "free", "longjmp", "memset", "fabs", "sqrt")
    result = {}
    raster_record = match_call_tree(binary, raster, objects, {}, external)
    if raster_record:
        result["fontRaster"] = raster_record
    if fonts:
        bitmap_record = match_call_tree(binary, bitmap, objects, {},
                                        (*external, "stbtt_GetGlyphShape", "stbtt_GetGlyphBox", "floor"))
        if bitmap_record:
            bitmap_record["fonts"] = fonts
            result["fontBitmap"] = bitmap_record
    return result


def approved_fonts(archive):
    # 此處讀到的字型來自 App 打包前已通過簽章檢查的 Linux 套件。
    prefix = "./usr/share/fonts/agenticos/"
    fonts = {}
    for member in archive.getmembers():
        if (not member.name.startswith(prefix) or "/" in member.name[len(prefix):] or
                not member.name.endswith(".ttf") or not member.isfile() or not 1024 <= member.size <= 32 * 1024 * 1024):
            continue
        data = archive.extractfile(member).read()
        if data[:4] == b"\x00\x01\x00\x00":
            fonts[member.name[1:]] = {"length": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    return fonts


def match_icon_stroke(binary, icons):
    record = match_call_tree(binary, "stroke", {"stroke": icons}, {},
                             ("floorf", "ceilf", "fminf", "fmaxf", "sqrtf"))
    return {"iconStroke": record} if record else {}


def desktop_profile(program, orb, damage, font, icons, image_routines, memory, fonts):
    digest = hashlib.sha256(program).hexdigest()
    metadata = match(program, symbol(orb, "graphics_orb_blit"), symbol(orb, "stretch"), memory["memcpy"])
    metadata.update(match_bulk(program, memory))
    metadata.update(match_panel_rows(program, metadata.get("bulkMemory", {}).get("memcpy")))
    metadata.update(match_source_rows(program, metadata.get("bulkMemory", {}).get("memcpy")))
    metadata.update(match_damage(program, damage, memory) or verified_damage(program, digest))
    metadata.update(match_orb_mask(program, orb, damage, memory))
    metadata.update(match_legacy_clock(program))
    metadata.update(match_pixel_rows(program))
    routines = {"videoBlendRow": "graphics_video_blend_row", "videoBlendBitmap": "graphics_video_blend_bitmap"}
    for key, entry in routines.items():
        record = match_call_tree(program, entry, {entry: image_routines}, {}, ())
        if record:
            metadata[key] = record
    glass = match_literal_function(program, image_routines, "graphics_prepare_video_glass", 16)
    if glass:
        metadata["prepareVideoGlass"] = glass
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
    metadata.update(match_glyph_span(program, font))
    metadata.update(match_alpha_mask(program, font))
    metadata.update(match_font_acceleration(program, font, fonts))
    metadata.update(match_icon_stroke(program, icons))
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
        sys.exit("用法：prepare-orb-blitter.py ROOTFS OUTPUT [PREVIOUS_DESKTOPS]")
    archive, output = map(Path, sys.argv[1:3])
    root = Path(__file__).resolve().parents[2]
    zig = os.getenv("AGENTICOS_ZIG") or shutil.which("zig") or "/opt/homebrew/bin/zig"
    with tarfile.open(archive, "r:gz") as files:
        program = files.extractfile("./opt/agenticos/agenticos-desktop").read()
        fonts = approved_fonts(files)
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
        subprocess.run([*command, "-std=c11", "-DAGENTICOS_LINUX", root / "linux/font.c", "-o", font], check=True)
        subprocess.run([*command, "-std=c11", "-DAGENTICOS_LINUX", root / "linux/icons.c", "-o", icons], check=True)
        subprocess.run([*command, "-std=c11", "-iquote", root / "linux/graphics", reference, "-o", image_routines], check=True)
        memory = {name: symbol(runtime, name) for name in ("memcpy", "memset")}
        metadata = desktop_profile(program, orb, damage, font, icons, image_routines, memory, fonts)
        if len(sys.argv) > 3:
            previous = {}
            for elf in sorted(Path(sys.argv[3]).glob("*.elf")):
                code = elf.read_bytes()
                digest = hashlib.sha256(code).hexdigest()
                if digest != elf.stem or digest == metadata.get("desktopSHA256"):
                    continue
                profile = desktop_profile(code, orb, damage, font, icons, image_routines, memory, fonts)
                if profile:
                    previous[digest] = profile
            if previous:
                metadata["previous"] = previous
    output.write_text(json.dumps(metadata) + "\n")


if __name__ == "__main__":
    main()
