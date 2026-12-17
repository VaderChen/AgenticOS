"""使用桌面同款匿名檔案，驗證 Word 翻頁、簡報縮圖、版本與草稿隔離。"""
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time


def invoke(*args, body=None, fd=None, reject=False):
    env = os.environ.copy()
    if fd is not None:
        env["AGENTICOS_OFFICE_CACHE_FD"] = str(fd)
    proc = subprocess.run([sys.argv[1], "--office-ui", *args, "--stdin"],
                          input=b"" if body is None else json.dumps(body).encode(),
                          env=env, pass_fds=() if fd is None else (fd,),
                          capture_output=True, timeout=60)
    if reject:
        assert proc.returncode or "error" in json.loads(proc.stdout)
        return
    proc.check_returncode()
    result = json.loads(proc.stdout)
    assert "error" not in result, result.get("error")
    return result


def check_scale(path, cache, params, baseline):
    stamp = os.fstat(cache).st_mtime_ns
    for edge in (96, 920):
        result = invoke("read", path, body=dict(params, preview_max_edge=edge), fd=cache)
        assert max(result["preview"][k] for k in ("width", "height")) == edge
    times = [[], []]
    for small in (False, True, True, False) * 3:
        body = dict(params, preview_max_edge=256) if small else params
        start = time.monotonic()
        result = invoke("read", path, body=body, fd=cache)
        times[small].append(time.monotonic() - start)
        if small:
            assert len(result["preview_pages"]) == len(baseline["preview_pages"])
            for item in [result] + result["preview_pages"]:
                assert max(item["preview"][k] for k in ("width", "height")) == 256
        else:
            assert result == baseline
        assert os.fstat(cache).st_mtime_ns == stamp
    print(path.suffix, "純預覽" if params["preview_only"] else "含編輯資料", "共用快取中位數，預設與縮圖（毫秒）",
          *(round(statistics.median(x)*1000, 1) for x in times))


with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "翻頁.docx"
    invoke("save", "docx", path, body=dict(append=[f"第 {n} 段文字" for n in range(240)]))
    original = path.read_bytes()
    cache = os.memfd_create("agenticos-office")
    other = os.memfd_create("agenticos-office")
    doc = invoke("read", path, fd=cache)
    assert os.pread(cache, 5, 64) == b"%PDF-"
    before = os.fstat(cache).st_mtime_ns
    params = dict(revision=doc["revision"], preview=True, preview_only=True, page=2,
                  preview_pages=[3, 4, 5])
    times = [[], []]
    for use in (False, True, True, False, False, True):
        start = time.monotonic()
        result = invoke("read", path, body=params, fd=cache if use else None)
        times[use].append(time.monotonic()-start)
        if not use:
            baseline = result
        assert result == baseline and len(result["preview_pages"]) == 3
    assert os.fstat(cache).st_mtime_ns == before and not os.fstat(other).st_size
    print("四頁預覽中位數，無快取與已快取", *(round(statistics.median(x), 3) for x in times))
    check_scale(path, cache, params, baseline)
    os.pwrite(cache, b"bad", 64)
    assert invoke("read", path, body=params, fd=cache) == baseline
    assert os.pread(cache, 5, 64) == b"%PDF-"
    block = next(b for b in doc["blocks"] if b["text"])
    edit = dict(part=1, id=block["id"], before=block["text"], text="更改段落")
    draft = dict(params, edits=[edit], page=1, preview_pages=[])
    changed = invoke("read", path, body=draft, fd=cache)
    assert changed["preview"] != doc["preview"]
    assert changed == invoke("read", path, body=draft, fd=other)
    assert invoke("read", path, body=params, fd=cache) == baseline
    assert path.read_bytes() == original
    path.write_bytes(original)
    invoke("read", path, body=params, fd=cache, reject=True)
    os.close(cache)
    os.close(other)
    print("快取重用、損壞重建、草稿與視窗隔離、舊版本拒絕通過")

with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "放映.pptx"
    invoke("save", "pptx", path, body=dict(append=["春", "夏", "秋", "冬"]))
    original = path.read_bytes()
    cache = os.memfd_create("agenticos-office")
    doc = invoke("read", path, fd=cache)
    assert os.pread(cache, 5, 64) == b"%PDF-"
    assert [p["part"] for p in doc["preview_pages"]] == [2, 3, 4]
    for item in doc["preview_pages"]:
        assert item["revision"] == doc["revision"] and item["preview"]["page"] == item["part"]
        assert item["blocks"] and item["offset"] == 0
    assert doc["preview_pages"][1] == invoke("read", path, body=dict(
        part=3, page=3, preview=True, revision=doc["revision"]))
    print("首次開啟的簡報相鄰頁含可編輯資料，與單獨讀取相符")
    before = os.fstat(cache).st_mtime_ns
    params = dict(revision=doc["revision"], preview=True, preview_only=True,
                  page=3, part=3, preview_pages=[5, 99, 2])
    times = [[], []]
    for use in (False, True, True, False, False, True):
        start = time.monotonic()
        result = invoke("read", path, body=params, fd=cache if use else None)
        times[use].append(time.monotonic()-start)
        if not use:
            baseline = result
        assert result == baseline and "blocks" not in result
        assert [p["part"] for p in result["preview_pages"]] == [5, 2]
    assert os.fstat(cache).st_mtime_ns == before
    print("簡報三頁預覽中位數，無快取與已快取", *(round(statistics.median(x), 3) for x in times))
    check_scale(path, cache, params, baseline)
    full = invoke("read", path, body=dict(params, preview_only=False), fd=cache)
    assert full["blocks"] and full["preview"] == baseline["preview"]
    check_scale(path, cache, dict(params, preview_only=False), full)
    assert [p["preview"] for p in full["preview_pages"]] == [p["preview"] for p in baseline["preview_pages"]]
    draft = dict(params, slide_order=[1, 2, 5, 4, 3])
    changed = invoke("read", path, body=draft, fd=cache)
    assert changed["preview"]["png"] == baseline["preview_pages"][0]["preview"]["png"]
    assert changed["preview"] != baseline["preview"]
    assert invoke("read", path, body=params, fd=cache) == baseline
    invoke("read", path, body=dict(params, part=4), fd=cache, reject=True)
    assert path.read_bytes() == original
    os.close(cache)
    print("簡報純預覽、編輯模式、重排、缺頁與原件保留通過")

# 比對相同檔案與 PDF 快取下，逐張與沿翻頁方向讀取的完整編輯資料。
with tempfile.TemporaryDirectory() as folder:
    path = Path(folder) / "連續編輯.pptx"
    invoke("save", "pptx", path, body=dict(append=[f"簡報第 {i} 張" for i in range(2, 13)]))
    cache = os.memfd_create("agenticos-office")
    doc = invoke("read", path, fd=cache)
    stamp = os.fstat(cache).st_mtime_ns

    def read_slides(order):
        return invoke("read", path, fd=cache, body=dict(
            revision=doc["revision"], part=order[0], page=order[0],
            offset=0, preview=True, preview_pages=order[1:]))

    for order in ([5, 6, 7, 8], [12, 11, 10, 9]):
        start = time.monotonic()
        separate = [read_slides([n]) for n in order]
        elapsed = time.monotonic() - start
        start = time.monotonic()
        first = read_slides(order)
        combined = time.monotonic() - start
        rest = first.pop("preview_pages")
        assert [first, *rest] == separate
        assert all(page["blocks"] and page["preview"]["page"] == n
                   for page, n in zip(separate, order))
        assert os.fstat(cache).st_mtime_ns == stamp
        print("完整編輯資料", order, "逐頁與批次秒數", round(elapsed, 3), round(combined, 3))
    os.close(cache)
