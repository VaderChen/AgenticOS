"""在有 LibreOffice 的 Linux 一般帳號下，比對桌面首讀與獨立讀取文字、預覽的結果。"""
import json
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time


def invoke(mode, *args, body=None):
    raw = subprocess.check_output([sys.argv[1], mode, *map(str, args), "--stdin"],
                                  input=b"" if body is None else json.dumps(body).encode(),
                                  timeout=90)
    result = json.loads(raw)
    assert "error" not in result, result.get("error")
    return result


def measure(path, combined):
    start = time.monotonic()
    doc = invoke("--office-ui", "read", path, body=None if combined else {})
    if not combined:
        assert "preview" not in doc
        doc = invoke("--office-ui", "read", path, body={"revision": doc["revision"], "preview": True})
    elapsed = time.monotonic() - start
    assert doc["preview"]["page"] == 1 and doc["preview"]["png"]
    return elapsed, doc


with tempfile.TemporaryDirectory() as tmp:
    for kind in ("docx", "pptx"):
        path = Path(tmp) / ("測試." + kind)
        invoke("--office", "save", kind, path, body={"append": ["首頁", "內容", "結語"]})
        original = path.read_bytes()
        assert "preview" not in invoke("--office", "read", path)
        samples = {True: [], False: []}
        baseline = None
        for merged in [False, True, True, False]:
            seconds, document = measure(path, merged)
            samples[merged].append(seconds)
            if baseline is None:
                baseline = document
            assert document == baseline, kind
        assert path.read_bytes() == original
        print(kind, "分次讀取與合併讀取一致，耗時中位數",
              *(f"{statistics.median(samples[m]):.3f} 秒" for m in (False, True)))

    path = Path(tmp) / "連續翻頁.docx"
    invoke("--office", "save", "docx", path, body={"append": [f"第 {i} 段文字" for i in range(240)]})
    original = path.read_bytes()
    common = dict(part=1, preview=True, offset=24)
    start = time.monotonic()
    single = [invoke("--office", "read", path, body=dict(common, page=n)) for n in range(1, 5)]
    elapsed = time.monotonic() - start
    start = time.monotonic()
    batch = invoke("--office", "read", path, body=dict(common, page=1, preview_pages=[2, 3, 4]))
    merged = time.monotonic() - start
    extra = batch.pop("preview_pages")
    assert batch == single[0] and len(extra) == 3
    for item, page in zip(extra, single[1:]):
        assert item["part"] == 1 and item["page"] == page["preview"]["page"]
        assert item["revision"] == page["revision"]
        assert dict(batch, preview=item["preview"]) == page
    assert path.read_bytes() == original
    print(f"Word 四頁預覽逐頁比對通過，分開 {elapsed:.3f} 秒，合併 {merged:.3f} 秒")

    # 同一檔案、版本和草稿，單純翻頁只回傳預覽。
    status = json.loads(subprocess.check_output([sys.argv[1], "--office-ui", "status"]))
    assert status["docx_preview_only"]
    params = dict(common, page=1, preview_pages=[2, 3, 4], revision=batch["revision"])
    start = time.monotonic()
    light = invoke("--office-ui", "read", path, body=dict(params, preview_only=True))
    fast = time.monotonic() - start
    assert "blocks" not in light and light["preview"] == batch["preview"]
    assert light["preview_pages"] == extra
    print(f"純預覽四頁 {fast:.3f} 秒，略過 {len(batch['blocks'])} 個段落")
    # 主頁在中間，第一個附加頁超界，第二組的兩頁仍應依要求順序回傳。
    mixed = dict(params, preview_only=True, page=2, preview_pages=[999, 4, 1])
    result = invoke("--office-ui", "read", path, body=mixed)
    assert result["preview"] == single[1]["preview"]
    assert [row["preview"] for row in result["preview_pages"]] == [
        single[3]["preview"], single[0]["preview"]]
    selected = batch["blocks"][0]
    edit = dict(part=1, id=selected["id"], before=selected["text"], text="尚未儲存的修改")
    params.update(edits=[edit], page=2, preview_pages=[1])
    normal = invoke("--office-ui", "read", path, body=params)
    light = invoke("--office-ui", "read", path, body=dict(params, preview_only=True))
    assert light["preview"] == normal["preview"] and light["preview_pages"] == normal["preview_pages"]
    assert normal["blocks"][0]["text"] == edit["text"] and "blocks" not in light
    assert path.read_bytes() == original
    print("純預覽與一般預覽的草稿逐頁相符，原檔未變")
    for options in ({"revision": None}, {"revision": "stale"}, {"preview": False},
                    {"statistics": True}, {"select_last": True}):
        invalid = dict(params, preview_only=True)
        invalid.update(options)
        reply = subprocess.check_output([sys.argv[1], "--office-ui", "read", str(path), "--stdin"],
                                        input=json.dumps(invalid).encode(), timeout=10)
        assert "error" in json.loads(reply)
    print("無版本、過期版本與衝突請求均已拒絕")
