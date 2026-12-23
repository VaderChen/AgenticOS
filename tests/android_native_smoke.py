#!/usr/bin/env python3
"""建立不同架構的測試 APK，在實體主機驗證 DEX → JNI → 畫面。"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import socket
import struct
import subprocess
import tempfile
import time
from zipfile import ZipFile, ZIP_DEFLATED
import zlib


def pack(fmt, *values):
    return struct.pack("<" + fmt, *values)


def leb(n):
    return bytes([n]) if n < 128 else bytes([128 | (n & 127)]) + leb(n >> 7)


def dex(native, catch, observer=False, frames=False, references=False, assets=False, focus=False, worker=False, wait=None, stack=False, returnarray=False, heap=False, reentry=False, thrownew=False):
    # 直接產生 DEX 035，各版本透過不同路徑取得背景顏色。
    app = "Lorg/example/Direct;"
    activity = "Landroid/app/Activity;"
    view = "Landroid/view/View;"
    context = "Landroid/content/Context;"
    bundle = "Landroid/os/Bundle;"
    system = "Ljava/lang/System;"
    string = "Ljava/lang/String;"
    methods = [(activity, "<init>", ("V",)), (activity, "onCreate", ("V", bundle)),
               (activity, "setContentView", ("V", view)), (view, "<init>", ("V", context)),
               (view, "setBackgroundColor", ("V", "I")), (app, "<init>", ("V",)),
               (app, "onCreate", ("V", bundle))]
    if native:
        pixel = (view, "[B", "[Landroid/view/View;", view, app) if references else ("I", "I", "I")
        if reentry:
            methods.append((app,"roundTrip",("I","I","I")))
        if heap:
            pixel = ("[J" if heap=="heaparray" else "J", "I", "I")
            memory = "Llibcore/io/Memory;"
            if heap in ("heaplink","heapwrite"):
                methods.append((memory, "peekLong", ("J","J","Z")))
            methods += [(memory, "pokeByte", ("V","J","B")), (memory, "peekInt", ("I","J","Z"))]
        if thrownew:
            pixel = ("I", "[B")
        if returnarray:
            pixel = ("[B", "J", "I", "[J")
        if stack:
            pixel = ("I", "I", "I", "Z", "Z", "I", "I", "Z") + ("F",)*9 + ("I",)*16
        if assets:
            manager = "Landroid/content/res/AssetManager;"
            input_stream = "Ljava/io/InputStream;"
            methods += [(activity, "getAssets", (manager,)), (manager, "open", (input_stream, string)),
                        (input_stream, "read", ("I",)), (input_stream, "close", ("V",))]
            pixel = ("I", manager, "I")
        methods += [(system, "loadLibrary", ("V", string)), (app, "pixel", pixel)]
    stream = "Ljava/io/FileInputStream;"
    exception = "Ljava/io/IOException;"
    animator = "Landroid/animation/ValueAnimator;"
    missing = "/data/user/0/org.example/files/missing"
    if catch:
        methods += [(stream, "<init>", ("V", string))]
    tree = "Landroid/view/ViewTreeObserver;"
    listener = "Landroid/view/ViewTreeObserver$OnPreDrawListener;"
    if observer:
        methods += [(view, "getViewTreeObserver", (tree,)), (view, "getWidth", ("I",)),
                    (tree, "addOnPreDrawListener", ("V", listener)),
                    (tree, "removeOnPreDrawListener", ("V", listener)),
                    (app, "onPreDraw", ("Z",))]
    choreographer = "Landroid/view/Choreographer;"
    worker = worker or bool(wait)
    callbacks = observer or frames or focus or worker
    if worker:
        listener = "Ljava/lang/Runnable;"
        thread = "Ljava/lang/Thread;"
        looper = "Landroid/os/Looper;"
        methods += [(thread, "<init>", ("V", listener)), (thread, "currentThread", (thread,)),
                    (thread, "start", ("V",)), (app, "run", ("V",)),
                    (looper, "getMainLooper", (looper,)), (looper, "myLooper", (looper,)),
                    (looper, "getThread", (thread,))]
    if focus:
        listener = "Landroid/view/ViewTreeObserver$OnWindowFocusChangeListener;"
        methods += [(view, "getViewTreeObserver", (tree,)),
                    (tree, "addOnWindowFocusChangeListener", ("V", listener)),
                    (tree, "removeOnWindowFocusChangeListener", ("V", listener)),
                    (app, "onWindowFocusChanged", ("V", "Z"))]
    if frames:
        listener = "Landroid/view/Choreographer$FrameCallback;"
        methods += [(view, "getWidth", ("I",)), (choreographer, "getInstance", (choreographer,)),
                    (choreographer, "postFrameCallback", ("V", listener)),
                    (app, "doFrame", ("V", "J"))]
    if wait:
        support = "Ljava/util/concurrent/locks/LockSupport;"
        methods.append((app, "waitForColor", ("I", "I")))
        if wait == "park":
            methods.append((support, "parkNanos", ("V", "Ljava/lang/Object;", "J")))
        else:
            exception = "Ljava/lang/InterruptedException;"
            methods.append((thread, "sleep", ("V", "J")))
    methods.sort()
    protos = sorted({m[2] for m in methods})
    types = sorted({m[0] for m in methods} | {t for proto in protos for t in proto})
    if catch:
        types = sorted(types + [animator, exception])
    elif wait == "sleep" or thrownew:
        types = sorted(types + [exception])
    if references:
        types = sorted(set(types + ["[F", "I"]))
    shorty = ["".join("L" if t.startswith("[") else t[0] for t in proto) for proto in protos]
    strings = sorted(set(types + shorty + [m[1] for m in methods]))
    if catch:
        strings = sorted(strings + ["REVERSE", missing])
    if assets:
        strings = sorted(strings + ["palette/a.dat"])
    if callbacks or references:
        strings = sorted(strings + ["view"])
    if references:
        strings = sorted(strings + ["wireBytes", "wireCopy", "wireText", "writeNumber", "writeValues"])
    data = bytearray(112)
    sections = [(0, 1, 0)]

    def align():
        data.extend(bytes(-len(data) % 4))

    def section(tag, size, stride=0):
        align()
        off = len(data)
        sections.append((tag, size, off))
        data.extend(bytes(size * stride))
        return off

    def put(offset, fmt, *values):
        struct.pack_into("<" + fmt, data, offset, *values)

    si = section(1, len(strings), 4)
    ti = section(2, len(types), 4)
    pi = section(3, len(protos), 12)
    if catch:
        fi = section(4, 1, 8)
        put(fi, "HHI", types.index(animator), types.index("I"), strings.index("REVERSE"))
    elif callbacks or references:
        fi = section(4, 6 if references else 1, 8)
        put(fi, "HHI", types.index(app), types.index(view), strings.index("view"))
        if references:
            for i,(name,ty) in enumerate([("wireBytes", "[B"), ("wireCopy", "[B"), ("wireText",string), ("writeNumber","I"), ("writeValues","[F")],1):
                put(fi+8*i, "HHI", types.index(app), types.index(ty), strings.index(name))
    mi = section(5, len(methods), 8)
    ci = section(6, 1, 32)
    start = section(0x2002, len(strings))
    for i, s in enumerate(strings):
        put(si + i * 4, "I", len(data))
        data.extend(leb(len(s)) + s.encode("ascii") + b"\x00")
    for i, t in enumerate(types):
        put(ti + i * 4, "I", strings.index(t))
    section(0x1001, sum(len(p) > 1 for p in protos) + int(callbacks))
    interfaces = 0
    if callbacks:
        interfaces = len(data)
        data.extend(pack("IH", 1, types.index(listener)))
    for i, proto in enumerate(protos):
        align()
        put(pi + i * 12, "III", strings.index(shorty[i]), types.index(proto[0]),
            len(data) if len(proto) > 1 else 0)
        if len(proto) > 1:
            data.extend(pack("I", len(proto)-1))
            for t in proto[1:]:
                data.extend(pack("H", types.index(t)))
    idx = {}
    for i, (owner, name, proto) in enumerate(methods):
        put(mi + 8*i, "HHI", types.index(owner), protos.index(proto), strings.index(name))
        idx[owner, name] = i
    section(0x2001, 2 + int(callbacks) + int(bool(wait)) + int(reentry))

    def code(regs, ins, words, handler=None):
        align()
        off = len(data)
        data.extend(pack("HHHHII", regs, ins, 32 if stack and regs == 36 else 4 if references or returnarray else 3 if wait or heap else 2, int(handler is not None), 0, len(words)))
        data.extend(pack("H"*len(words), *words))
        if handler:
            align()
            start_pc, target = handler
            data.extend(pack("IHH", start_pc, 3, 1))
            data.extend(leb(1) + leb(1) + leb(types.index(exception)) + leb(target))
        return off

    ctor = code(1, 1, [0x1070, idx[activity, "<init>"], 0, 0x0e])
    # v0 為 View，v1 為顏色，v3、v4 為 this 與 Bundle。
    body = [0x206f, idx[activity, "onCreate"], 0x43, 0x22, types.index(view),
            0x2070, idx[view, "<init>"], 0x30]
    handler = None
    if references:
        body += [0x305b, 0]  # iput-object v0, v3, view，交由 JNI 讀取
        # 在 v1 建立 byte[1]，v2 建立 View[1] 並放入 v0 的 View。
        # 只有 JNI 回傳同一個 View 且改寫位元組為 12 才能得到預期像素。
        body += [0x11a, strings.index("pixel"), 0x1071, idx[system, "loadLibrary"], 1,
                 0x315b, 3, 0x1412, 0x4123, types.index("[B"), 0x4223, types.index("[Landroid/view/View;"),
                 0x315b, 1, 0x4423, types.index("[B"), 0x345b, 2,
                 0x412, 0x4d, 0x402, 0x4071, idx[app, "pixel"], 0x3021, 0x20c,
                 0x2032, 3, 0x0e,
                 # 讀回 JNI 的整數和 float[] 首元素，確認兩者都已交還 DEX。
                 0x3252, 4, 0x413, 0xff13, 0x4232, 3, 0x0e,
                 0x3254, 5, 0x412, 0x244, 0x402, 0x415, 0x3f00, 0x4232, 3, 0x0e, 0x412,
                 0x148, 0x401, 0x3254, 2, 0x248, 0x402, 0x2132, 3, 0x0e, 0x214, 0x0500, 0xff07, 0x21b6]
    elif assets:
        # 超過 16,384 個碼元的方法仍須執行末端的 JNI 呼叫並交回正確像素。
        body.extend([0x1212] * 20000)  # const/4 v2, 1
        # DEX 先讀取紅色分量，再將 AssetManager 與讀到的位元組交給同架構原生方法。
        body += [0x11a, strings.index("pixel"), 0x1071, idx[system, "loadLibrary"], 1,
                 0x106e, idx[activity, "getAssets"], 3, 0x10c,
                 0x21a, strings.index("palette/a.dat"), 0x206e, idx[manager, "open"], 0x21, 0x20c,
                 0x106e, idx[input_stream, "read"], 2, 0x40a, 0x106e, idx[input_stream, "close"], 2,
                 0x2071, idx[app, "pixel"], 0x41, 0x10a]
    elif heap:
        body = [0x5307,0x6407] + body
        body += [0x11a,strings.index("pixel"),0x1071,idx[system,"loadLibrary"],1,
                 0x7112,0x5212,0x2071,idx[app,"pixel"],0x21]
        # 陣列版本先取出第三個元素，再沿用非對齊的資料讀寫測試。
        body += [0x40c,0x2312,0x145,0x304] if heap=="heaparray" else [0x10b]
        if heap in ("heaplink","heapwrite"):
            body += [0x312,0x3071,idx[memory,"peekLong"],0x321,0x10b]
        if heap!="heaplink":
            body += [0x313,12,0x3071,idx[memory,"pokeByte"],0x321]
        body += [0x312,0x3071,idx[memory,"peekInt"],0x321,0x10a,0x5307]
    elif thrownew:
        body += [0x11a, strings.index("pixel"), 0x1071, idx[system, "loadLibrary"], 1,
                 0x1212, 0x2123, types.index("[B"), 0x212]
        handler = (len(body),len(body)+4)
        body += [0x1071,idx[app,"pixel"],1,0x0e,0x40d,0x148,0x201,0x214,0x0500,0xff07,0x21b6]
    elif returnarray:
        body = [0x5307,0x6407] + body
        body += [0x11a,strings.index("pixel"),0x1071,idx[system,"loadLibrary"],1,
                 # long[0] 的高低半部須原樣傳入 JNI。回寫的高半部與回傳的 byte[0] 相加。
                 0x1412,0x4423,types.index("[J"),0x118,0x1234,0x5678,0x9abc,0xdef0,
                 0x612,0x14c,0x604,0x116,7,0x5312,0x477,idx[app,"pixel"],1,
                 0x10c,0x245,0x604,0x148,0x601,0x31b0,0x214,0x0500,0xff07,0x21b6,0x5307]
    elif stack:
        body = [0x308,34,0x408,35] + body
        body += [0x11a,strings.index("pixel"),0x1071,idx[system, "loadLibrary"],1]
        for i,n in enumerate([7,5,1,0,10,11,1],1):
            body += [0x13 | (i<<8),n]
        for i in range(1,10):
            upper = struct.unpack("<I",struct.pack("<f",float(i)))[0] >> 16
            body += [0x15 | ((7+i)<<8),upper]
        for i in range(17,33):
            body += [0x13 | (i<<8),i]
        body += [0x2077,idx[app,"pixel"],1,0x10a,0x308,34]
    elif native:
        body += [0x11a, strings.index("pixel"), 0x1071, idx[system, "loadLibrary"], 1,
                 0x7112, 0x5212, 0x2071, idx[app, "pixel"], 0x21, 0x10a]
    elif catch:
        # 必須透過 IOException 捕捉 FileNotFoundException，才能以 REVERSE + 10 算出藍色分量。
        body += [0x122, types.index(stream), 0x21a, strings.index(missing)]
        handler = (len(body), len(body) + 4)
        body += [0x2070, idx[stream, "<init>"], 0x21, 0x0e, 0x10d,
                 0x160, 0, 0x1d8, 0x0a01, 0x214, 0x0500, 0xff07, 0x21b6]
    elif frames:
        body += [0x305b, 0, 0x71, idx[choreographer, "getInstance"], 0, 0x10c,
                 0x206e, idx[choreographer, "postFrameCallback"], 0x31, 0x112]
    elif worker:
        body += [0x305b, 0, 0x222, types.index(thread), 0x2070, idx[thread, "<init>"], 0x32,
                 0x106e, idx[thread, "start"], 2, 0x112]
    elif focus:
        # 使用另一個物件接收觀察者事件，Activity 本身不持有 view。
        body += [0x222, types.index(app), 0x1070, idx[app, "<init>"], 2, 0x205b, 0,
                 0x106e, idx[view, "getViewTreeObserver"], 0, 0x10c,
                 0x206e, idx[tree, "addOnWindowFocusChangeListener"], 0x21, 0x112]
    elif observer:
        # 掛接前把 View 存在 this.view，註冊 Activity 為繪製前監聽者。
        body += [0x305b, 0, 0x106e, idx[view, "getViewTreeObserver"], 0, 0x10c,
                 0x206e, idx[tree, "addOnPreDrawListener"], 0x31, 0x112]
    else:
        body += [0x114, 0x050c, 0xff07]
    body += [0x206e, idx[view, "setBackgroundColor"], 0x10,
             0x206e, idx[activity, "setContentView"], 3, 0x0e]
    create = code(36 if stack else 7 if returnarray or heap else 5, 2, body, handler)
    if focus:
        # Activity 與監聽者有相同的回呼簽章。改以單獨的監聽者驗證派送。
        focus_callback = code(5, 2, [
            0x3054, 0, 0x38, 16, 0x106e, idx[view, "getViewTreeObserver"], 0, 0x10c,
            0x206e, idx[tree, "removeOnWindowFocusChangeListener"], 0x31,
            0x114, 0x050b, 0xff07, 0x41b0, 0x206e, idx[view, "setBackgroundColor"], 0x10, 0x0e])
    if observer:
        # 從視窗取得合併後的觀察者，解除註冊，將實際寬度加到顏色再取消當次繪製。
        # 若尚未排版、沒有觸發回呼、重複呼叫到上限，則無法得到預期像素。
        predraw = code(4, 1, [
            0x3054, 0, 0x106e, idx[view, "getViewTreeObserver"], 0, 0x10c,
            0x206e, idx[tree, "removeOnPreDrawListener"], 0x31,
            0x106e, idx[view, "getWidth"], 0, 0x10a, 0x214, 0x014c, 0xff07, 0x21b0,
            0x206e, idx[view, "setBackgroundColor"], 0x10, 0x112, 0x10f])
    if frames:
        # 首次 doFrame 在排版之前，寬度是零。再次排程後，寬度為 960。
        # 不傳入鍵盤或滑鼠事件，直接由桌面計時器喚醒第二個畫格。
        do_frame = code(6, 3, [
            0x3054, 0, 0x106e, idx[view, "getWidth"], 0, 0x10a, 0x214, 0x050c, 0xff07,
            0x12b0, 0x206e, idx[view, "setBackgroundColor"], 0x20, 0x139, 9,
            0x71, idx[choreographer, "getInstance"], 0, 0x10c,
            0x206e, idx[choreographer, "postFrameCallback"], 0x31, 0x0e])
    if wait:
        # 保留 v0 的檢視和 v1 的底色。內層方法等候後回傳 192，外層加到藍色分量。
        run_worker = code(4, 1, [
            0x3054, 0, 0x114, 0x050c, 0xff07, 0x206e, idx[view, "setBackgroundColor"], 0x10,
            0x213, 192, 0x206e, idx[app, "waitForColor"], 0x23, 0x20a,
            0x21b0, 0x206e, idx[view, "setBackgroundColor"], 0x10, 0x0e])
        if wait == "park":
            # 同一方法先後兩次暫停，第二次仍使用原本的長整數與 blocker。
            nanos = 120_000_000
            park = [0x3071, idx[support, "parkNanos"], 0x103]
            resumed = code(5, 2, [0x17, nanos & 65535, nanos >> 16, *park, *park, 0x40f])
        else:
            # sleep 遭中斷時應由原呼叫位置的 catch 處理，回傳另一個顏色值。
            resumed = code(5, 2, [0x16, 240, 0x2071, idx[thread, "sleep"], 0x10,
                                  0x40f, 0x20d, 0x413, 100, 0x40f], (2, 6))
    elif worker:
        # 只有非主執行緒身分、不帶 Looper 的工作才能塗色。若在 start 當下執行會被清除。
        run_worker = code(4, 1, [
            0x71, idx[thread, "currentThread"], 0, 0x10c,
            0x71, idx[looper, "getMainLooper"], 0, 0x20c,
            0x106e, idx[looper, "getThread"], 2, 0x20c, 0x2132, 16,
            0x71, idx[looper, "myLooper"], 0, 0x20c, 0x239, 10,
            0x3054, 0, 0x114, 0x050c, 0xff07, 0x206e, idx[view, "setBackgroundColor"], 0x10, 0x0e])
    if reentry:
        # DEX 再次使用外層正在等待回呼的原生方法。回傳值經過兩次跨界。
        nested = code(2, 2, [0x2071,idx[app,"pixel"],0x10,0x0a,0x0f])
    cls = section(0x2000, 1)
    put(ci, "8I", types.index(app), 1, types.index(activity), interfaces, 0xffffffff, 0, cls, 0)
    data.extend(bytes([0, 6 if references else int(callbacks), 1+int(native)+int(reentry), 1+int(callbacks)+int(bool(wait))]))
    if callbacks or references:
        data.extend(leb(0) + leb(2))
        if references:
            data.extend((leb(1) + leb(2)) * 5)
    data.extend(leb(idx[app, "<init>"]) + leb(0x10001) + leb(ctor))
    if native:
        data.extend(leb(idx[app, "pixel"] - idx[app, "<init>"]) + leb(0x109) + leb(0))
    if reentry:
        data.extend(leb(idx[app,"roundTrip"]-idx[app,"pixel"])+leb(9)+leb(nested))
    previous = 0
    if frames:
        previous = idx[app, "doFrame"]
        data.extend(leb(previous) + leb(1) + leb(do_frame))
    data.extend(leb(idx[app, "onCreate"] - previous) + leb(1) + leb(create))
    if observer:
        data.extend(leb(idx[app, "onPreDraw"] - idx[app, "onCreate"]) + leb(1) + leb(predraw))
    if focus:
        data.extend(leb(idx[app, "onWindowFocusChanged"] - idx[app, "onCreate"]) + leb(1) + leb(focus_callback))
    if worker:
        data.extend(leb(idx[app, "run"] - idx[app, "onCreate"]) + leb(1) + leb(run_worker))
    if wait:
        data.extend(leb(idx[app, "waitForColor"] - idx[app, "run"]) + leb(1) + leb(resumed))
    table = section(0x1000, 1)
    data.extend(pack("I", len(sections)))
    for tag, count, off in sections:
        data.extend(pack("HHII", tag, 0, count, off))
        if 1 <= tag <= 6:
            put(48 + tag * 8, "II", count, off)
    put(0, "8s", b"dex\n035\0")
    put(32, "6I", len(data), 112, 0x12345678, 0, 0, table)
    put(104, "II", len(data)-start, start)
    data[12:32] = hashlib.sha1(data[32:]).digest()
    put(8, "I", zlib.adler32(data[12:]))
    return data


targets = {"x86_64": ("x86_64-linux-android", 62, 2),
           "arm64-v8a": ("aarch64-linux-android", 183, 2),
           "armeabi-v7a": ("arm-linux-androideabi", 40, 1)}
packed = ("aps2", "relr", "malformed")
callback_cases = ("arraycallback", "callbackwrite", "callbackoutside", "callbackexpired", "callbackchild")
platform_cases = {"references": ["libc.so"], "badref": ["libc.so"],
                  "assets": ["libc.so", "libandroid.so", "libz.so"],
                  "numeric": ["libc.so", "libm.so", "libz.so"],
                  "ndk": ["libc.so", "libmediandk.so", "libandroid.so"], "ndkcall": ["libandroid.so"],
                  **{key: ["libc.so"] for key in callback_cases},
                  "methods": ["libc.so"], "thrownew": ["libc.so"], "traps": ["libc.so"],
                  "fortify": ["libc.so"],
                  "format": ["libc.so", "liblog.so"], "files":["libc.so"], "threads": ["libc.so"], "stack": ["libc.so"], "returnarray": ["libc.so"], "heap": ["libc.so"], "heaparray": ["libc.so"], "heaplink":["libc.so"], "heapwrite":["libc.so"], "linker": ["libc.so", "libdl.so"]}
register = {"registered": None, "invalidbind": "找不到 JNI 宣告", "badversion": "回傳不支援的版本",
            "badpointer": "入口不在可執行區段"}
cases = {**{key: ["arm64-v8a", "x86_64"] for key in (*register, *packed, *platform_cases)},"control": [], "catch": [], "observer": [], "frames": [], "focus": [], "worker": [], "park": [], "sleep": [], "all": list(targets), **{abi: [abi] for abi in targets},
         "linked": ["arm64-v8a"], "dependency": ["arm64-v8a"], "missing": ["arm64-v8a"], "wrong": ["arm64-v8a"]}


def arm64_probe(repo, tmp, apk):
    # 僅使用 androidrecomp 的同架構 ELF 模組，不使用轉譯器或主機 libc 轉接。
    # 測試目標只來自本次編譯的 APK，禁止以此探針讀取外部 APK。
    if platform.machine() not in ("arm64", "aarch64"):
        raise RuntimeError("必須使用 ARM64 實機")
    for name, digest in [
        ("elf_image.cpp", "4347b1ec15002ed7e8c263682420f5bede81eead0cc2ee88400d8be72cedd425"),
        ("elf_image.h", "a58d0b72a540fe31f7b00214d6466bbbdfd4170f4b74c60b46444f7e88437e66"),
    ]:
        data = (repo / "runtime" / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError("請使用 androidrecomp 4a2004953e396fca04e940c300cad7c9f5fa77f3")
        page = str(os.sysconf("SC_PAGE_SIZE")).encode()
        (tmp / name).write_bytes(data.replace(b"kPageSize = 4096;", b"kPageSize = " + page + b";"))
    with ZipFile(apk) as z:
        if z.read("lib/arm64-v8a/libpixel.so") != (tmp / "arm64-v8a.so").read_bytes():
            raise ValueError("測試 APK 的 ELF 內容不同")
    tool = tmp / "arm64-probe"
    subprocess.run(["c++", "-std=c++17", "-I", tmp, Path(__file__).with_name("android_elf_smoke.cpp"),
                    tmp / "elf_image.cpp", "-o", tool], check=True)
    subprocess.run([tool, tmp / "arm64-v8a.so"], check=True, timeout=10)


def build(dest, sdk, tmp):
    dest.mkdir(parents=True, exist_ok=True)
    tools = sorted((sdk / "build-tools").glob("*/aapt"))[-1].parent
    android = sorted((sdk / "platforms").glob("android-*/android.jar"))[-1]
    manifest = tmp / "AndroidManifest.xml"
    manifest.write_text("""<manifest package="org.example" android:versionCode="1"
        xmlns:android="http://schemas.android.com/apk/res/android">
      <application><activity android:name=".Direct" android:exported="true">
        <intent-filter><action android:name="android.intent.action.MAIN"/>
        <category android:name="android.intent.category.LAUNCHER"/></intent-filter>
      </activity></application></manifest>""")
    subprocess.run([tools / "aapt", "package", "-M", manifest, "-I", android, "-F", tmp / "base.apk"], check=True)
    with ZipFile(tmp / "base.apk") as z:
        axml = z.read("AndroidManifest.xml")
    c = tmp / "pixel.c"
    c.write_text("""
    unsigned Java_org_example_Direct_pixel(void *env, void *type, unsigned a, unsigned b) {
        return 0xff000000u | (a << 16) | (b << 8) | (a + b);
    }
    """)
    for abi, (triple, machine, bits) in targets.items():
        lib = tmp / (abi + ".so")
        subprocess.run(["zig", "cc", "-target", triple, "-nostdlib", "-shared", "-fPIC", "-Os",
                        "-fno-stack-protector", "-Wl,--hash-style=both", "-Wl,-z,now", "-Wl,-z,max-page-size=16384", c, "-o", lib], check=True)
        elf = lib.read_bytes()
        assert elf[:6] == b"\x7fELF" + bytes([bits, 1])
        assert struct.unpack_from("<HH", elf, 16) == (3, machine)
    # 關聯庫提供加法與全域值，建構子把偏移量歸零。四種重定位都由原生連結器產生。
    dep = tmp / "libadd.so"
    flags = ["zig", "cc", "-target", "aarch64-linux-android", "-nostdlib", "-shared", "-fPIC", "-Os",
             "-fno-stack-protector", "-Wl,-z,now", "-Wl,-z,max-page-size=16384"]
    # 根庫有同名匯出時必須優先。相依庫自身的 JNI_OnLoad 不得視為根庫的載入回呼。
    c.write_text("""
    unsigned bias=1;
    unsigned add(unsigned a, unsigned b) { return a + b; }
    int JNI_OnLoad(void *vm,void *reserved) { return -1; }
    unsigned Java_org_example_Direct_pixel(void *env, void *type, unsigned a, unsigned b) {
        return 0xff000000u | (a << 16) | (b << 8) | (a + b + bias - 1u);
    }
    """)
    subprocess.run([*flags, "-Wl,-soname,libadd.so", c, "-o", dep], check=True)
    c.write_text("""
    extern unsigned bias;
    extern unsigned add(unsigned,unsigned);
    unsigned *volatile reference=&bias;
    __attribute__((constructor)) static void init(void) { bias=0; }
    unsigned Java_org_example_Direct_pixel(void *env, void *type, unsigned a, unsigned b) {
        return 0xff000000u | (a << 16) | (b << 8) | (add(a,b)+*reference);
    }
    """)
    subprocess.run([*flags, c, dep, "-o", tmp / "linked.so"], check=True)
    # 這個根庫只有相依關係，真正的 JNI 入口在 libadd.so。
    c.write_text("extern unsigned bias; unsigned *volatile keep=&bias;")
    subprocess.run([*flags, c, dep, "-o", tmp / "dependency.so"], check=True)
    c.write_text("unsigned bias=0;")
    subprocess.run([*flags, c, "-o", tmp / "wrong.so"], check=True)
    ndk = Path(os.getenv("ANDROID_NDK_HOME", sdk / "ndk/27.2.12479018"))
    usr = next((ndk / "toolchains/llvm/prebuilt").glob("*/sysroot/usr"))
    c.write_text("""
    #include <jni.h>
    #include <stdlib.h>
    #include <sys/system_properties.h>
    #include <math.h>
    #include <errno.h>
    #include <string.h>
    #include <pthread.h>
    #include <time.h>
    #include <unistd.h>
    static unsigned runs;
    static void count_once(void) { runs++; }
    static void property(const prop_info *info, void *userdata) {
        char key[PROP_NAME_MAX], value[PROP_VALUE_MAX];
        if (__system_property_read(info, key, value) > 0 && !strcmp(key, "ro.build.version.sdk")
            && !strcmp(value, "28")) *(int*)userdata = 1;
    }
    static int android_libc(void) {
        struct timespec time;
        int matched=0;
        pthread_key_t key;
        static pthread_once_t once=PTHREAD_ONCE_INIT;
        if (clock_gettime(CLOCK_MONOTONIC, &time) || time.tv_nsec<0 || time.tv_nsec>=1000000000) return 0;
        if (clock_gettime(-1, &time)!=-1 || errno!=EINVAL || !*strerror(errno)) return 0;
        if (getpagesize()<4096 || getpid()<=0) return 0;
        if (__system_property_foreach(property, &matched) || !matched) return 0;
        if (pthread_key_create(&key, NULL) || pthread_getspecific(key)!=NULL) return 0;
        if (pthread_setspecific(key,&matched) || pthread_getspecific(key)!=&matched || pthread_key_delete(key)) return 0;
        if (pthread_once(&once,count_once) || pthread_once(&once,count_once) || runs!=1) return 0;
        return 1;
    }
    static jint pixel(JNIEnv *env, jclass type, jint a, jint b) {
        char value[PROP_VALUE_MAX];
        JavaVM *vm = NULL;
        if (!android_libc()) return 2;
        if ((*env)->GetJavaVM(env, &vm) != JNI_OK || !vm ||
            !(*env)->IsSameObject(env, type, (*env)->FindClass(env,"org/example/Direct"))) return 0;
        if (__system_property_get("ro.build.version.sdk",value) != 2 || atoi(value) != 28) return 1;
        return 0xff000000u | (a << 16) | (b << 8) | ((unsigned)sqrt(a*a) + b);
    }
    JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
        JNIEnv *env = NULL;
        if ((*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
        jclass type = (*env)->FindClass(env, "org/example/Direct");
        if (!type) return JNI_ERR;
        JNINativeMethod m = {"pixel", "(II)I", (void*)pixel};
        #ifdef INVALIDBIND
        m.signature = "(IJ)I";
        #endif
        #ifdef BADPOINTER
        m.fnPtr = (void*)&m;
        #endif
        if ((*env)->RegisterNatives(env, type, &m, 1) != JNI_OK) return JNI_ERR;
        // 原生庫可於 JNI_OnLoad 結束前回呼剛註冊的靜態方法。
        jmethodID method = (*env)->GetStaticMethodID(env, type, "pixel", "(II)I");
        jvalue args[] = {{.i = 3}, {.i = 8}};
        if (!method || (*env)->CallStaticIntMethodA(env, type, method, args) != (jint)0xff03080b) return JNI_ERR;
        #ifdef BADVERSION
        return 0x999;
        #else
        return (*env)->GetVersion(env);
        #endif
    }
    """)
    for abi in cases["registered"]:
        triple = targets[abi][0]
        libdir = usr / "lib" / triple / "28"
        for scenario, libraries in platform_cases.items():
            unit = "heaplink" if scenario == "heapwrite" else "arraycallback" if scenario in callback_cases else scenario
            source = Path(__file__).with_name("android_native") / (unit + ".c")
            subprocess.run([*flags[:3], triple, *flags[4:], "-fno-builtin", "-Werror", "-Wall",
                            *(["-fno-emulated-tls"] if scenario == "threads" else []),
                            *([f"-DLOAN_TEST={callback_cases.index(scenario)}"] if scenario in callback_cases else []),
                            "-U__ANDROID_API__", "-D__ANDROID_API__=28", "-isystem", usr / "include" / triple, "-isystem", usr / "include",
                            source, *(libdir / lib for lib in libraries), "-o", tmp / (scenario + abi + ".so")], check=True)
        for scenario in register:
            subprocess.run([*flags[:3], triple, *flags[4:], "-fno-builtin", "-Wno-deprecated-declarations", "-D" + scenario.upper(),
                            "-isystem", usr / "include" / triple, "-isystem", usr / "include",
                            c, libdir / "libc.so", libdir / "libm.so",
                            "-o", tmp / (scenario + abi + ".so")], check=True)
    # Zig 的 cc 驅動不會傳遞所有壓縮選項，使用 Rust 工具鏈隨附的主機版 LLD 連結。
    sysroot = Path(subprocess.check_output(["rustc", "--print", "sysroot"], text=True).strip())
    host = next(line.split()[1] for line in subprocess.check_output(["rustc", "-vV"], text=True).splitlines()
                if line.startswith("host: "))
    linker = sysroot / "lib/rustlib" / host / "bin/rust-lld"
    c.write_text("""
    static __thread unsigned bias = 7;
    static __thread unsigned adjust;
    static unsigned two = 2;
    static unsigned *volatile values[4] = {&two, &two, &two, &two};
    __attribute__((constructor)) static void setup(void) { adjust=bias; bias-=*values[3]; }
    unsigned Java_org_example_Direct_pixel(void *env,void *self,unsigned a,unsigned b) {
        return 0xff000000u | (adjust<<16) | (bias<<8) | (a+b);
    }
    """)
    for abi in cases["aps2"]:
        obj = tmp / f"{abi}.o"
        subprocess.run(["zig", "cc", "-target", targets[abi][0], "-c", "-fPIC", "-Os",
                        "-fno-stack-protector", "-fno-emulated-tls", c, "-o", obj], check=True)
        for mode in ("aps2", "relr"):
            output = tmp / (mode + abi + ".so")
            options = ["--pack-dyn-relocs=android+relr", "--use-android-relr-tags"] if mode == "aps2" else [
                "--pack-dyn-relocs=relr"]
            subprocess.run([linker, "-flavor", "gnu", "-shared", "-z", "now", "-z", "max-page-size=16384",
                            *options, obj, "-o", output], check=True)
            if mode == "aps2":
                data = output.read_bytes()
                assert b"APS2" in data
                (tmp / ("malformed" + abi + ".so")).write_bytes(data.replace(b"APS2", b"BAD!", 1))
    # 實際用 D8 產生雙向 JNI 測試，讓各型別的陣列讀寫與方法描述符一併受驗證。
    source = Path(__file__).with_name("android_native") / "Direct.java"
    subprocess.run(["javac", "--release", "8", "-encoding", "UTF-8", "-cp", android,
                    "-d", tmp, source, source.with_name("Memory.java")], check=True)
    subprocess.run([tools / "d8", "--min-api", "28", "--lib", android, "--output", tmp,
                    tmp / "org/example/Direct.class"], check=True)
    for name, abis in cases.items():
        path = dest / (name + ".apk")
        with ZipFile(path, "w") as archive:
            archive.writestr("AndroidManifest.xml", axml)
            if name in callback_cases:
                archive.write(tmp / "classes.dex", "classes.dex")
            else:
                archive.writestr("classes.dex", dex(bool(abis), name == "catch", name == "observer", name == "frames",
                                                      name in ("references", "badref"), name == "assets", name == "focus", name == "worker",
                                                      name if name in ("park", "sleep") else None, name == "stack", name == "returnarray", name if name in ("heap", "heaparray", "heaplink", "heapwrite") else False, name == "methods", name == "thrownew"))
            if name == "assets":
                archive.writestr("assets/text.txt", b"a"*65535 + b"\r\n\n" + "分頁\r結尾".encode())
                archive.writestr("assets/palette/b.dat", bytes([5, 13, 55, 89]))
                archive.writestr("assets/palette/nested/item", b"other")
                archive.writestr("assets/palette/a.dat", bytes([7, 19, 23]), compress_type=ZIP_DEFLATED)
            for abi in abis:
                linked = name in ("linked", "missing", "wrong")
                source = "dependency" if name == "dependency" else "linked" if linked else (name if name in register or name in packed or name in platform_cases else "") + abi
                archive.write(tmp / (source + ".so"), f"lib/{abi}/libpixel.so")
                if name in ("linked", "dependency", "wrong"):
                    archive.write(dep if name != "wrong" else tmp / "wrong.so", f"lib/{abi}/libadd.so")
        subprocess.run([tools / "dexdump", "-c", path], check=True, stdout=subprocess.DEVNULL)


    # 同名資產取分割檔，其他檔案仍來自主 APK。由原生程式讀出兩邊的值再核對像素。
    manifest.write_text("""<manifest package="org.example" android:versionCode="1" split="config.test"
        xmlns:android="http://schemas.android.com/apk/res/android"><application android:hasCode="false"/></manifest>""")
    split = tmp / "split.apk"
    subprocess.run([tools / "aapt", "package", "-f", "-M", manifest, "-I", android, "-F", split], check=True)
    with ZipFile(split, "a") as archive:
        archive.writestr("assets/palette/a.dat", bytes([8, 19, 23]), compress_type=ZIP_DEFLATED)
    with ZipFile(dest / "assets.xapk", "w") as archive:
        archive.writestr("manifest.json", json.dumps(dict(package_name="org.example", version_code=1,
            split_apks=[dict(file="base.apk", id="base"), dict(file="split.apk", id="config.test")])))
        archive.write(dest / "assets.apk", "base.apk")
        archive.write(split, "split.apk")


def frame_smoke(cli, apk):
    client, worker = socket.socketpair()
    client.settimeout(5)
    proc = subprocess.Popen([cli, "--android-worker", apk], stdin=worker)
    worker.close()
    try:
        with client, client.makefile("rb") as channel:
            assert channel.read(20) == pack("5I", 1, 0, 0, 960, 540)
            second = (204, 8, 7) if apk.stem == "frames" else (204, 5, 7)
            # park 首次到期仍停在內層方法的第二次等待，兩次期限都必須喚醒。
            colors = [(12, 5, 7)] * (2 if apk.stem == "park" else 1) + [second]
            for color in colors:
                assert channel.read(20) == pack("5I", 2, 0, 0, 960, 540)
                pixels = channel.read(960 * 540 * 4)
                assert pixels[:3] == pixels[-4:-1] == bytes(color), (apk, pixels[:3], color)
                assert channel.read(20) == pack("5I", 4, 0, 0, 0, 0)
        assert proc.wait(timeout=5) == 0
        print(apk.stem, "桌面畫格自動喚醒與重新排程通過")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def linux_thread_filters():
    # 不傳入 ELF。等候助手進入通訊階段，再從父程序核對所有執行緒。
    def status(path):
        return dict(line.split(":", 1) for line in path.read_text().splitlines() if ":" in line)

    baseline = int(status(Path("/proc/self/status")).get("Seccomp_filters", "0"))
    local, child = socket.socketpair()
    with local, child, subprocess.Popen(
        ["/opt/agenticos/agenticos-android-native", "--library", "libpixel.so", "org.example"],
        stdin=child, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env={}, cwd="/"
    ) as proc:
        try:
            end = time.monotonic() + 4
            while time.monotonic() < end and proc.poll() is None:
                tasks = list(Path(f"/proc/{proc.pid}/task").glob("*/status"))
                if len(tasks) == 5:
                    info = [status(task) for task in tasks]
                    if all(int(s["Seccomp"]) == 2
                           and int(s.get("NoNewPrivs", "1")) == 1
                           and int(s.get("Seccomp_filters", baseline + 1)) > baseline for s in info):
                        print("Linux 載入與工作執行緒均已套用系統呼叫限制")
                        return
                time.sleep(0.02)
            raise AssertionError("Linux 原生助手執行緒限制未同步")
        finally:
            if proc.poll() is None:
                proc.kill()


def smoke(cli, folder, required, arm32):
    def run(*args):
        p = subprocess.run([cli, "--android", *args, "--json"], capture_output=True, timeout=20)
        assert p.returncode >= 0, (args, p.returncode)
        result = json.loads(p.stdout)
        assert (p.returncode == 0) == ("error" not in result), result
        return result

    status = run("--status")
    host = status["host_abi"]
    capable = status["native_helper_present"]
    assert not required or capable, "必須在已安裝原生助手的實機執行"
    assert not arm32 or status["arm32_native"], "實機缺少 AArch32 支援"
    if capable and platform.system() == "Linux":
        linux_thread_filters()
    for name, abis in cases.items():
        apk = folder / (name + ".apk")
        info = run("--check", apk)
        assert info["libraries_by_abi"] == {abi: 1 + int(name in ("linked", "dependency", "wrong")) for abi in abis}
        assert not info["elf_issues_by_abi"]
        selected = host if host in abis else None
        if not selected and "armeabi-v7a" in abis and host == "arm64-v8a" and status["arm32_native"]:
            selected = "armeabi-v7a"
        assert info["selected_native_abi"] == selected, info
        result = run("--direct", apk)
        if abis and not selected:
            assert "同架構原生庫" in result["error"], result
            print(name, "已拒絕不相容架構")
        elif abis and not capable:
            assert "原生助手" in result["error"] or "Linux 同架構" in result["error"], result
            print(name, "已選取", selected, "，缺少實機或助手，跳過 JNI 執行")
        elif name == "fortify":
            assert "原生助手退出（exit status: 125）" in result["error"], result
            print(name, "已拒絕超出宣告容量的複製")
        elif name in ("callbackoutside", "callbackexpired", "callbackchild"):
            assert "原生位置不在 JNI 回傳的配置範圍內" in result["error"], result
            print(name, "拒絕越界或回呼結束後存取")
        elif name in ("heapwrite", "callbackwrite"):
            assert "間接取得的原生資料僅供讀取" in result["error"], result
            print(name, "拒絕寫入間接取得的配置")
        elif name == "badref":
            assert "JNI 回傳未授權的工作階段參照" in result["error"], result
            print(name, "已拒絕本次呼叫以外的物件參照")
        elif name == "ndkcall":
            assert "尚未支援 NDK 函式 AChoreographer_getInstance" in result["error"], result
            print(name, "未實作的 NDK 函式在實際呼叫時停止")
        elif name == "traps":
            assert "尚未支援 JNI 介面 MonitorEnter" in result["error"], result
            print(name, "已識別尚未支援的 JNI 函式")
        elif name == "malformed":
            assert "重定位檔頭錯誤" in result["error"], result
            print(name, "已拒絕錯誤的 APS2 檔頭")
        elif register.get(name):
            assert register[name] in result["error"], result
            print(name, "已拒絕無效 JNI 註冊或版本")
        elif name in ("missing", "wrong"):
            expected = "libadd.so" if name == "missing" else "缺少 ELF 符號 add"
            assert expected in result["error"], result
            if name == "wrong":
                assert result["link_error"] == dict(library="libpixel.so", missing_count=1,
                                                   symbols=["add"], truncated=False), result
            print(name, "已拒絕缺少相依庫或符號的程式")
        else:
            assert result.get("registered_natives") == int(name in register), (name, result)
            assert result["loaded_libraries"] == int(bool(abis)), result
            assert result["selected_native_abi"] == selected
            assert result["frames"][0]["center"] == [7, 5, 12], result
            if name == "assets":
                split = run("--direct", folder / "assets.xapk")
                assert split["frames"][0]["center"] == [8, 5, 13], split
                print("XAPK 分割檔資產覆蓋與主檔回退通過")
            if name == "format":
                assert any("sum=12:2.5" in line for line in result["diagnostics"]), result
                assert any("native-sum=12" in line and "score=35" in line for line in result["diagnostics"])
            if name == "files":
                assert any("native-file-ok" in line for line in result["diagnostics"])
            print(name, selected or "純 DEX", "像素通過")
    for name in ("frames", "park", "sleep"):
        frame_smoke(cli, folder / (name + ".apk"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--build", action="store_true", help="使用原生 Android SDK 工具及 Zig 建立測試 APK")
    parser.add_argument("--arm64-loader", type=Path, help="加測 androidrecomp 的同架構 ELF 載入器，需搭配 --build")
    parser.add_argument("--require-native", action="store_true")
    parser.add_argument("--require-arm32", action="store_true")
    args = parser.parse_args()
    if args.arm64_loader and not args.build:
        parser.error("--arm64-loader 僅限搭配 --build")
    if args.build:
        with tempfile.TemporaryDirectory() as d:
            build(args.folder, Path(os.getenv("ANDROID_HOME", Path.home() / "Library/Android/sdk")), Path(d))
            if args.arm64_loader:
                arm64_probe(args.arm64_loader, Path(d), args.folder / "all.apk")
    smoke(args.cli.resolve(), args.folder, args.require_native or args.require_arm32, args.require_arm32)
