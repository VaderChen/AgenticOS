#!/usr/bin/env python3
"""使用正式 CLI 核對文件搜尋、分頁游標、長段落及未儲存修改。"""
import sys
import tempfile
from pathlib import Path
from zipfile import ZipFile
from xml.dom.minidom import parseString
from office_slide_shapes_smoke import build_fixture, office

W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"


def word_fixture(seed, path):
    with ZipFile(seed) as original, ZipFile(path, "w") as result:
        for info in original.infolist():
            data = original.read(info)
            if info.filename == "word/document.xml":
                xml = parseString(data)
                p = xml.getElementsByTagNameNS(W, "p")[0]
                words = ["😀 Find[Me] fINd[me]"] + ["段落"] * 27 + ["預定修改", "長" * 4000 + "Find[me]"]
                for text in words:
                    block = p.parentNode.insertBefore(xml.createElementNS(W, "w:p"), p)
                    run = block.appendChild(xml.createElementNS(W, "w:r"))
                    run.appendChild(xml.createElementNS(W, "w:t")).appendChild(xml.createTextNode(text))
                p.parentNode.removeChild(p)
                data = xml.toxml(encoding="UTF-8")
            result.writestr(info, data)


def refused(operation, message):
    try:
        operation()
    except RuntimeError as error:
        assert message in str(error), str(error)
    else:
        raise AssertionError("應拒絕失效的查詢或游標")


def replace_hit(binary, root, kind):
    path, target = root / ("取代." + kind), root / ("副本." + kind)
    key = "body/1" if kind == "docx" else "slide/1/1/1"
    initial = {"part": 1, "id": key, "before": "", "text": "甲😀乙乙尾",
               "marks": [{"start": 2, "end": 3, "bold": True},
                         {"start": 3, "end": 4, "italic": True}]}
    office(binary, "save", kind, path, request={"edits": [initial]})
    original = path.read_bytes()
    found = office(binary, "read", path, request={"search": {"query": "乙"}})
    first, second = found["matches"]
    assert (first["start"], second["start"]) == (3, 4)
    change = {name: first[name] for name in ("start", "end", "matched")}
    edit = {"part": 1, "id": key, "before": initial["text"]}
    def save(**fields):
        return office(binary, "save", path, target, request={
            "revision": found["revision"], "edits": [dict(edit, replace=dict(change, **fields))]})
    refused(lambda: save(start=2, text="無效"), "取代位置無效")
    refused(lambda: save(matched="錯", text="無效"), "取代範圍")
    assert not target.exists()
    assert save(text="")["saved"]
    result = office(binary, "read", target)
    block = result["blocks"][0]
    assert block["text"] == "甲😀乙尾"
    mark = next(m for m in block["marks"] if m["start"] <= 2 < m["end"])
    assert mark["italic"] and not mark.get("bold")
    edit.update(before=block["text"], replace=dict(change, text="新🎵"))
    assert office(binary, "update", target, request={"revision": result["revision"], "edits": [edit]})["saved"]
    block = office(binary, "read", target)["blocks"][0]
    assert block["text"] == "甲😀新🎵尾"
    assert any(m["start"] == 2 and m["end"] == 4 and m.get("italic") for m in block["marks"])
    plan = office(binary, "read", path, request={"search":{"query":"乙", "replace_all":"乙🎼"}})
    assert plan["count"] == 2 and len(plan["edits"]) == 1
    assert plan["edits"][0]["text"] == "甲😀乙🎼乙🎼尾"
    batch = root / ("批次." + kind)
    assert office(binary, "save", path, batch, request={"revision":plan["revision"], "edits":plan["edits"]})["saved"]
    updated = office(binary, "read", batch)["blocks"][0]
    assert updated["text"] == "甲😀乙🎼乙🎼尾"
    for key, a, b in [("bold",2,4), ("italic",4,6)]:
        assert any(m.get(key) and (m["start"],m["end"]) == (a,b) for m in updated["marks"])
    deleted = office(binary, "read", path, request={"search":{"query":"乙", "replace_all":""}})
    assert deleted["count"] == 2 and deleted["edits"][0]["text"] == "甲😀尾"
    assert path.read_bytes() == original
    print(kind, "全部取代、相鄰樣式及批次刪除通過", flush=True)
    print(kind, "取代、刪除、相鄰樣式、UTF-16 和錯誤保護通過", flush=True)


def test(binary, root):
    for kind in ("docx", "pptx"):
        replace_hit(binary, root, kind)
    seed, path = root / "seed.docx", root / "sample.docx"
    office(binary, "save", "docx", seed, request={})
    word_fixture(seed, path)
    initial = path.read_bytes()
    view = office(binary, "read", path, request={"offset": 24})
    edit = {"part": 1, "id": view["blocks"][4]["id"], "before": "預定修改", "text": "草稿 Find[Me]"}
    base = {"revision": view["revision"], "edits": [edit]}
    query = {"query": "find[me]", "limit": 1}

    def search(query, **changes):
        return office(binary, "read", path, request={**base, **changes, "search": query})
    result = search(query)
    token = result["next_cursor"]
    assert token and len(result["matches"]) == 1
    for flag in ("case_sensitive", "whole_word"):
        refused(lambda: search({**query, flag: True, "cursor": token}), "重新搜尋")
    exact = search({"query": "Find[Me]", "case_sensitive": True, "whole_word": True})
    assert [hit["offset"] for hit in exact["matches"]] == [0, 28]
    assert not search({"query": "ind", "whole_word": True})["matches"]
    assert len(search({"query": "find[me]", "whole_word": True})["matches"]) == 3
    assert not search({"query": "段", "whole_word": True})["matches"]
    refused(lambda: search({**query, "query": "Me", "cursor": token}), "重新搜尋")
    refused(lambda: search({**query, "cursor": token}, edits=[]), "重新搜尋")
    refused(lambda: search({**query, "cursor": token}, revision=None, edits=[]), "版本")
    refused(lambda: office(binary, "update", path, request={**base, "search": query}), "僅可用於讀取")

    found = list(result["matches"])
    while result["next_cursor"]:
        result = search({**query, "cursor": result["next_cursor"]})
        found.extend(result["matches"])
        assert len(found) <= 4
    assert [(hit["part"], hit["offset"], hit["start"], hit["end"]) for hit in found] == [
        (1, 0, 3, 11), (1, 0, 12, 20), (1, 28, 3, 11), (1, 29, 4000, 4008)
    ]
    for hit in found:
        span = hit["snippet"].encode("utf-16-le")[hit["snippet_start"]*2:hit["snippet_end"]*2]
        assert span.decode("utf-16-le") == hit["matched"]
    for hit in (found[2], found[3]):
        focus = {"id": hit["id"], "start": hit["start"]}
        page = office(binary, "read", path, request={**base, "part": hit["part"], "offset": hit["offset"], "focus": focus})
        block = page["blocks"][0]
        assert block["id"] == hit["id"]
        start = hit["start"] - block.get("text_start", 0)
        stop = hit["end"] - block.get("text_start", 0)
        assert block["text"].encode("utf-16-le")[start*2:stop*2].decode("utf-16-le") == hit["matched"]
    assert not block["editable"] and path.read_bytes() == initial
    refused(lambda: search({"query": "find[me]", "replace_all": "新"}), "唯讀")
    refused(lambda: search({"query": "段落", "replace_all": "新", "limit": 1}), "分頁")
    refused(lambda: search({"query": "段落", "replace_all": "新\n行"}), "單行")
    refused(lambda: search({"query": "段", "replace_all": "字" * 2730}), "編輯容量")
    plan = search({"query": "Find[Me]", "whole_word": True, "case_sensitive": True, "replace_all": "新🎵"})
    assert plan["count"] == 2 and len(plan["edits"]) == 2
    assert plan["edits"][0]["text"] == "😀 新🎵 fINd[me]"
    assert plan["edits"][1]["text"] == "草稿 新🎵"
    assert path.read_bytes() == initial
    assert not search({"query": "完全無此字"})["matches"]
    assert not search({"query": "預定修改"})["matches"]
    boundary = office(binary, "read", "docx", request={"edits":[{"part":1,"id":"body/1","before":"","text":"尚未儲存"}],
                                                        "search":{"query":"未儲存"}})
    assert boundary["revision"] is None and boundary["matches"][0]["start"] == 1
    changed = dict(edit, text="外部版本")
    office(binary, "update", path, request={**base, "edits":[changed]})
    refused(lambda: search({**query, "cursor": token}), "版本已變更")
    print("DOCX 通過文字範本、大小寫、UTF-16 位置、跨頁、長段落、空結果、草稿、無存檔的新文件與過期游標核對。")

    ppt_seed, presentation = root / "seed.pptx", root / "sample.pptx"
    office(binary, "save", "pptx", ppt_seed, request={"edits":[{"part":1,"id":"slide/1/1/1","before":"","text":"原文"}]})
    build_fixture(ppt_seed, presentation)
    hits = office(binary, "read", presentation, request={"search":{"query":"原文"}})["matches"]
    assert [(hit["part"], hit["offset"], hit["id"]) for hit in hits] == [(1,0,"slide/1/1/1"), (2,0,"slide/2/2/1")]
    plan = office(binary, "read", presentation, request={"search":{"query":"原文","replace_all":"跨頁"}})
    assert plan["count"] == 2 and [e["part"] for e in plan["edits"]] == [1,2]
    table = office(binary, "read", presentation, request={"search":{"query":"表格"}})["matches"]
    assert len(table) == 1 and (table[0]["id"], table[0]["offset"]) == ("slide/2/4/1:1/1",2)
    print("PPTX 通過跨投影片與表格定位，並與編輯器一致略過空白圖表區塊。")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as root:
        test(Path(sys.argv[1]).resolve(), Path(root))
