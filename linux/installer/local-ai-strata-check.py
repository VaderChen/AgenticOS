"""在無網路的低權限程序中比對原版與候選 GGUF。只讀資料，不套用範本。"""
import hashlib
import math
import os
import struct
import sys


def check(ok, msg):
    if not ok:
        raise ValueError(msg)


def header(path):
    with open(path, "rb") as f:
        size = os.fstat(f.fileno()).st_size

        def read(n):
            check(0 <= n <= 16 << 20 and f.tell() + n <= min(size, 128 << 20), "標頭越界")
            data = f.read(n)
            check(len(data) == n, "標頭截斷")
            return data

        def number(n=4):
            return int.from_bytes(read(n), "little")

        def string(limit=1024):
            n = number(8)
            check(n <= limit, "字串過長")
            return read(n).decode()

        def skip(t, n=1):
            if t == 8:
                for _ in range(n):
                    read(number(8))
            else:
                check(t in widths, "不支援的欄位型別")
                read(widths[t] * n)

        widths = dict(enumerate([1, 1, 2, 2, 4, 4, 4, 1]))
        widths.update({10: 8, 11: 8, 12: 8})
        check(read(8) == b"GGUF\x03\0\0\0", "需要 GGUF v3")
        nt, nk = number(8), number(8)
        check(0 < nt <= 100000 and 0 < nk <= 10000, "標頭筆數異常")
        meta = {}
        for _ in range(nk):
            key = string()
            check(key not in meta, "重複欄位")
            start = f.tell()
            t = number()
            if t == 9:
                elem, count = number(), number(8)
                check(count <= 2000000, "陣列過長")
                skip(elem, count)
            else:
                skip(t)
            length = f.tell() - start
            f.seek(start)
            value = read(length)
            if key == "general.alignment":
                check(value == struct.pack("<II", 4, 32), "非預期對齊")
            meta[key] = hashlib.sha256(value).digest()
        info = f.tell()
        tensors, ranges = {}, []
        blocks = {0:(1,4), 1:(1,2), 2:(32,18), 3:(32,20), 6:(32,22), 7:(32,24),
                  8:(32,34), 10:(256,84), 11:(256,110), 12:(256,144), 13:(256,176),
                  14:(256,210), 20:(32,18), 23:(256,136), 30:(1,2)}
        for _ in range(nt):
            name, rank = string(), number()
            check(name not in tensors and 1 <= rank <= 4, "張量名稱或階數異常")
            dims = tuple(number(8) for _ in range(rank))
            kind, offset = number(), number(8)
            check(kind in blocks, f"未知量化格式 {kind}")
            unit, width = blocks[kind]
            check(min(dims) > 0 and dims[0] % unit == 0, "張量維度異常")
            ranges.append((offset, offset + math.prod(dims) // unit * width))
            tensors[name] = dims
        pos = 0
        for begin, end in sorted(ranges):
            check(begin == (pos + 31) // 32 * 32, "張量重疊或空洞")
            pos = end
        remain = size - ((f.tell() + 31) // 32 * 32 + pos)
        check(0 <= remain < 32, f"檔案尾端長度異常 {remain}")
        return meta, tensors, info, f.tell()


def compare(stock, candidate, output=None):
    a, x, original, _ = header(stock)
    b, y, start, end = header(candidate)
    diff = {k for k in a.keys() | b.keys() if a.get(k) != b.get(k)}
    print("張量數", len(x), len(y), "差異欄位", sorted(diff)[:40], flush=True)
    check(x == y, "張量配置不符")
    check("general.architecture" in a and "general.architecture" not in diff, "架構不符")
    # 僅重建時捨棄量化工具註記與額外 BOS 宣告。詞表和架構仍須吻合。
    discarded = set()
    if output and "tokenizer.ggml.bos_token_id" not in a:
        discarded.add("tokenizer.ggml.bos_token_id")
    check(all(k in discarded or k.startswith(("general.", "quantize.", "tokenizer.chat_template", "atomic.abliterate.", "mradermacher."))
              or k in {"tokenizer.ggml.add_eos_token", "tokenizer.ggml.padding_token_id"} for k in diff),
          "架構參數或詞表不同")
    if output:
        # 只保留社群版的張量資料及格式，所有模型參數、詞表與範本來自原版。
        with open(stock, "rb") as src, open(candidate, "rb") as inp, open(output, "xb") as out:
            out.write(src.read(original))
            inp.seek(start)
            out.write(inp.read(end - start))
            out.write(bytes(-out.tell() % 32))
            out.flush()
            offset = (end + 31) // 32 * 32
            size = os.fstat(inp.fileno()).st_size
            while offset < size:
                n = os.sendfile(out.fileno(), inp.fileno(), offset, min(size - offset, 64 << 20))
                check(n > 0, "資料提早結束")
                offset += n
        check(header(output)[:2] == (a, x), "重建後檢查失敗")


if __name__ == "__main__":
    compare(*sys.argv[1:])
