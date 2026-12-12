#!/usr/bin/env python3
"""以一般使用者執行 python3 tests/office_append_smoke.py /絕對路徑/agenticos。"""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from office_slide_shapes_smoke import office


def refused(binary, action, *args, request):
    try:
        office(binary, action, *args, request=request)
    except RuntimeError:
        return
    raise AssertionError("應拒絕未通過驗證的結構修改")


def complex_word(source, target):
    # 區塊內容控制項由 Writer 展開為正文段落，但其內部段落不是 w:body 的直接子項。
    with ZipFile(source) as original, ZipFile(target, "w") as result:
        for member in original.infolist():
            data = original.read(member)
            if member.filename == "word/document.xml":
                at = data.index(b"<w:p", data.index(b"<w:body>"))
                marker = b"<w:sdt><w:sdtPr/><w:sdtContent><w:p><w:r><w:t>original</w:t></w:r></w:p></w:sdtContent></w:sdt>"
                data = data[:at] + marker + data[at:]
            result.writestr(member, data)


def test(binary, root, kind):
    def call(action, *args, **request):
        return office(binary, action, *args, request=request)

    first = "body/1" if kind == "docx" else "slide/1/1/1"
    edits = [{"part": 1, "id": first, "before": "", "text": "原有文字"}]
    seed = root / ("new." + kind)
    append = ["", " 新增 <&> 😀 "]
    draft = call("read", kind, append=append, edits=edits, part=999, offset=55,
                 select_last=True, preview=kind == "pptx")
    last = draft["blocks"][0]
    assert last["editable"] and last["text"] == append[-1] and draft["next_offset"] is None
    if kind == "pptx":
        assert draft["parts"] == draft["part"] == draft["preview"]["page"] == 3
    else:
        assert draft["part"] == 1 and draft["offset"] == 2
    edits.append({"part": draft["part"], "id": last["id"], "before": append[-1], "text": "異動後文字"})
    call("save", kind, seed, append=append, edits=edits)
    path = seed
    if kind == "docx":
        path = root / "complex.docx"
        complex_word(seed, path)
    info = call("read", path, select_last=True)
    assert info["blocks"][0]["text"] == "異動後文字" and info["blocks"][0]["editable"]
    original = path.read_bytes()
    revision = info["revision"]
    tail = ["搜尋字一", "搜尋字二"]
    search = {"query": "搜尋字", "limit": 1}
    results = call("read", path, append=tail, revision=revision, search=search)
    assert len(results["matches"]) == 1 and results["next_cursor"]
    cursor = {**search, "cursor": results["next_cursor"]}
    assert call("read", path, append=tail, revision=revision, search=cursor)["matches"][0]["id"] != results["matches"][0]["id"]
    refused(binary, "read", path, request={"revision": revision, "append": ["變更", *tail], "search": cursor})
    refused(binary, "update", path, request={"revision": revision, "append": ["多行\n資料"]})
    assert path.read_bytes() == original

    view = call("read", path, append=tail, select_last=True, revision=revision)
    assert view["blocks"][0]["text"] == tail[-1] and view["blocks"][0]["editable"]
    edit = {"part": view["part"], "id": view["blocks"][0]["id"], "before": tail[-1], "text": "已儲存"}
    refused(binary, "update", path, request={"revision": revision, "append": tail, "edits":[dict(edit, before="不符合")]})
    assert path.read_bytes() == original
    call("update", path, revision=revision, append=tail, edits=[edit])
    saved = path.read_bytes()
    assert call("read", path, select_last=True)["blocks"][0]["text"] == "已儲存"
    refused(binary, "update", path, request={"revision": revision, "append": tail})
    assert path.read_bytes() == saved
    if kind == "docx":
        with ZipFile(path) as archive:
            body = ET.fromstring(archive.read("word/document.xml")).find("{*}body")
            tags = [child.tag.rsplit("}", 1)[-1] for child in body]
            assert tags[-1] == "sectPr"
            assert [p.find("{*}r/{*}t").text for p in body.findall("{*}p")[-2:]] == [tail[0], edit["text"]]
    print(kind.upper(), "通過新增、原生讀回、草稿搜尋與游標、存回、版本衝突與失敗保留原檔。")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        for extension in ("docx", "pptx"):
            test(Path(sys.argv[1]).resolve(), Path(folder), extension)
