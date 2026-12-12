#!/usr/bin/env python3
"""以 Agentic Office 正式 CLI 驗證 Word 及 PowerPoint 字元格式的草稿和存檔。"""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from xml.dom.minidom import parseString
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from office_slide_shapes_smoke import office


def read_marks(path, kind, text):
    """獨立從 OOXML 讀回粗體、斜體與底線，核對補充平面字元占一個位置。"""
    ns = ("http://schemas.openxmlformats.org/wordprocessingml/2006/main" if kind == "docx"
          else "http://schemas.openxmlformats.org/drawingml/2006/main")
    tag = "{" + ns + "}"
    member = "word/document.xml" if kind == "docx" else "ppt/slides/slide1.xml"
    with ZipFile(path) as archive:
        assert archive.testzip() is None
        root = ET.fromstring(archive.read(member))
    for paragraph in root.iter(tag + "p"):
        runs = paragraph.findall(tag + "r")
        words = ["".join(t.text or "" for t in run.findall(tag + "t")) for run in runs]
        if "".join(words) != text:
            continue
        result = []
        for run, word in zip(runs, words):
            props = run.find(tag + "rPr")
            flags = []
            for key in ("b", "i"):
                value = None
                if props is not None and kind == "pptx":
                    value = props.get(key)
                elif props is not None:
                    property_node = props.find(tag + key)
                    if property_node is not None:
                        value = property_node.get(tag + "val", "true")
                flags.append(value in ("true", "1", "on"))
            line = None
            if props is not None:
                if kind == "pptx":
                    line = props.get("u")
                elif props.find(tag + "u") is not None:
                    line = props.find(tag + "u").get(tag + "val")
            assert line in (None, "none", "single" if kind == "docx" else "sng")
            flags.append(line not in (None, "none"))
            result.extend([tuple(flags)] * len(word))
        return result
    raise AssertionError("缺少預期的段落")


def states(block):
    flags = [[False, False, False] for _ in block["text"]]
    for mark in block.get("marks", []):
        for index in range(mark["start"], mark["end"]):
            for bit, key in enumerate(("bold", "italic", "underline")):
                if key in mark:
                    flags[index][bit] = mark[key]
    return list(map(tuple, flags))


def rejected(binary, source, revision, edit):
    try:
        office(binary, "update", source, request={"revision": revision, "edits": [edit]})
    except RuntimeError:
        return
    raise AssertionError("應拒絕錯誤的版本或文字格式")


def mixed_scripts(binary, seed, target):
    """同一個 Word 文字區段可針對複雜文字系統指定不同的字型。"""
    namespace = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
    with ZipFile(seed) as source, ZipFile(target, "w") as result:
        for info in source.infolist():
            data = source.read(info)
            if info.filename == "word/document.xml":
                with parseString(data) as tree:
                    body = tree.getElementsByTagNameNS(namespace, "body")[0]
                    fragment = (f'<w:p xmlns:w="{namespace}"><w:r><w:rPr><w:b w:val="0"/><w:bCs/>'
                                '</w:rPr><w:t>A東راستB</w:t></w:r></w:p>')
                    with parseString(fragment) as extra:
                        body.insertBefore(tree.importNode(extra.documentElement, True), body.firstChild)
                    data = tree.toxml(encoding="utf-8")
            result.writestr(info, data)
    block = office(binary, "read", target)["blocks"][0]
    assert block["text"] == "A東راستB" and block["marks"] == [{"start": 2, "end": 6, "bold": True}]


def inherited_line(binary, seed, target):
    """段落繼承的底線必須能夠局部取消，且不能改動範本樣式。"""
    ns = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
    with ZipFile(seed) as source, ZipFile(target, "w") as result:
        for info in source.infolist():
            data = source.read(info)
            if info.filename in ("word/document.xml", "word/styles.xml"):
                with parseString(data) as tree:
                    if info.filename == "word/styles.xml":
                        parent = tree.documentElement
                        xml = (f'<w:style xmlns:w="{ns}" w:type="paragraph" w:styleId="QAUnderline">'
                               '<w:name w:val="QAUnderline"/><w:rPr><w:u w:val="double"/></w:rPr></w:style>')
                    else:
                        parent = tree.getElementsByTagNameNS(ns, "body")[0]
                        xml = (f'<w:p xmlns:w="{ns}"><w:pPr><w:pStyle w:val="QAUnderline"/></w:pPr>'
                               '<w:r><w:t>A😀東B</w:t></w:r></w:p>')
                    with parseString(xml) as extra:
                        node = tree.importNode(extra.documentElement, True)
                        if parent is tree.documentElement:
                            parent.appendChild(node)
                        else:
                            parent.insertBefore(node, parent.firstChild)
                    data = tree.toxml(encoding="utf-8")
            result.writestr(info, data)
    opened = office(binary, "read", target)
    block = opened["blocks"][0]
    assert block["text"] == "A😀東B" and all(style[2] for style in states(block))
    with ZipFile(target) as archive:
        styles = archive.read("word/styles.xml")
    edit = {"part": 1, "id": block["id"], "before": block["text"], "text": block["text"],
            "marks": [{"start": 1, "end": 3, "underline": False}]}
    assert office(binary, "update", target, request={"revision": opened["revision"], "edits": [edit]})["saved"]
    with ZipFile(target) as archive:
        assert styles == archive.read("word/styles.xml")
    saved = office(binary, "read", target)["blocks"][0]
    assert [style[2] for style in states(saved)] == [True, False, False, True]


def verify_baseline(binary, source, root, kind):
    path = root / ("上下標." + kind)
    text = "標😀Ab尾"
    docx = kind == "docx"
    member = "word/document.xml" if docx else "ppt/slides/slide1.xml"
    ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if docx else "drawingml") + "/2006/main}"
    opened = office(binary, "read", source)
    edit = {"part": 1, "id": opened["blocks"][0]["id"], "before": text, "text": text,
            "marks": [{"start": 1, "end": 4, "baseline": "superscript"},
                      {"start": 2, "end": 3, "baseline": "subscript"}]}
    for action, expected in [("save", "NSDSN"), ("update", "NSNSN")]:
        args = [source, path] if action == "save" else [path]
        assert office(binary, action, *args, request={"revision": opened["revision"], "edits": [edit]})["saved"]
        opened = office(binary, "read", path)
        actual = list("NNNNN")
        names = {"normal": "N", "superscript": "S", "subscript": "D"}
        for mark in opened["blocks"][0].get("marks", []):
            for pos in range(mark["start"], mark["end"]):
                actual[pos] = names[mark.get("baseline", "normal")]
        assert "".join(actual) == expected, (kind, actual, expected)
        with ZipFile(path) as z:
            xml = ET.fromstring(z.read(member))
        direct = ""
        for run in xml.iter(ns + "r"):
            flag = "N"
            if docx:
                align = run.find(ns + "rPr/" + ns + "vertAlign")
                if align is not None:
                    flag = {**names, "baseline": "N"}[align.get(ns + "val")]
            else:
                props = run.find(ns + "rPr")
                if props is not None:
                    flag = {"0": "N", "30000": "S", "-25000": "D"}[props.get("baseline", "0")]
            direct += flag * len(run.findtext(ns + "t", ""))
        assert direct == expected, (kind, direct, expected)
        assert read_marks(path, kind, text) == read_marks(source, kind, text)
        edit["marks"] = [{"start": 2, "end": 3, "baseline": "normal"}]


def verify_strike(binary, source, root, kind):
    """原始 XML 和引擎重讀必須對應到同一批字元。"""
    path = root / ("刪除線." + kind)
    text = "標😀Ab尾"
    docx = kind == "docx"
    member = "word/document.xml" if docx else "ppt/slides/slide1.xml"
    ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if docx else "drawingml") + "/2006/main}"

    def check(expected):
        block = office(binary, "read", path)["blocks"][0]
        actual = [False] * len(text)
        for mark in block.get("marks", []):
            for pos in range(mark["start"], mark["end"]):
                actual[pos] = mark.get("strike", False)
        assert actual == expected, (kind, actual, expected)
        with ZipFile(path) as z:
            xml = ET.fromstring(z.read(member))
        direct = []
        for run in xml.iter(ns + "r"):
            props = run.find(ns + "rPr")
            on = False
            if props is not None:
                if docx:
                    flag = props.find(ns + "strike")
                    on = flag is not None and flag.get(ns+"val", "1") == "1"
                else:
                    assert props.get("strike") in (None, "noStrike", "sngStrike")
                    on = props.get("strike") == "sngStrike"
            direct.extend([on] * len(run.findtext(ns + "t", "")))
        assert direct == expected
        assert read_marks(path, kind, text) == read_marks(source, kind, text)

    opened = office(binary, "read", source)
    edit = {"part":1, "id":opened["blocks"][0]["id"], "before":text, "text":text,
            "marks":[{"start":1, "end":4, "strike":True}]}
    assert office(binary, "save", source, path,
                  request={"revision":opened["revision"], "edits":[edit]})["saved"]
    check([False, True, True, True, False])
    edit["marks"] = [{"start":2, "end":3, "strike":False}]
    assert office(binary, "update", path,
                  request={"revision":office(binary, "read", path)["revision"], "edits":[edit]})["saved"]
    check([False, True, False, True, False])

    # 既有雙刪除線在修改斜體後仍應保留。只關閉選取範圍中的刪除線。
    double = root / ("雙刪除線." + kind)
    with ZipFile(path) as src, ZipFile(double, "w") as dst:
        for info in src.infolist():
            data = src.read(info)
            if info.filename == member:
                if docx:
                    data = data.replace(b"w:strike ", b"w:dstrike ")
                else:
                    data = data.replace(b"sngStrike", b"dblStrike")
            dst.writestr(info, data)
    for key in ("italic", "strike"):
        opened = office(binary, "read", double)
        block = opened["blocks"][0]
        crossed = [i for mark in block["marks"] if mark.get("strike")
                   for i in range(mark["start"], mark["end"])]
        assert crossed == [1, 3], (kind, crossed)
        edit["marks"] = [{"start":1, "end":2, key:key == "italic"}]
        assert office(binary, "update", double,
                      request={"revision":opened["revision"], "edits":[edit]})["saved"]
        with ZipFile(double) as z:
            xml = ET.fromstring(z.read(member))
        kept = []
        for run in xml.iter(ns+"r"):
            props = run.find(ns+"rPr")
            if props is None:
                continue
            if docx:
                flag = props.find(ns+"dstrike")
                if flag is not None:
                    assert props.find(ns+"strike") is None
                active = flag is not None and flag.get(ns+"val", "1")=="1"
            else:
                active = props.get("strike")=="dblStrike"
            if active:
                kept.append(run.findtext(ns+"t"))
        assert kept == (["😀","b"] if key=="italic" else ["b"]), kept


def verify_alignment(binary, source, root, kind):
    target = root / ("對齊."+kind)
    member = "word/document.xml" if kind=="docx" else "ppt/slides/slide1.xml"
    ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if kind=="docx" else "drawingml") + "/2006/main}"
    before = source.read_bytes()
    current = source
    for align,word,slide in [("center","center","ctr"),("left","left","l"),("justify","both","just"),("right","right","r"),("inherit",None,None)]:
        initial = office(binary,"read",current)
        item=initial["blocks"][0]
        edit=dict(part=1,id=item["id"],before=item["text"],text=item["text"],alignment=align)
        request=dict(revision=initial["revision"],edits=[edit])
        if current==source:
            rejected(binary,current,initial["revision"],dict(edit,alignment="wrong"))
            preview=office(binary,"read",current,request=dict(request,preview=True))
            assert preview["blocks"][0]["alignment"]==align and preview["preview"]["width"]>0
            assert office(binary,"save",current,target,request=request)["saved"]
        else:
            assert office(binary,"update",current,request=request)["saved"]
        current=target
        with ZipFile(target) as archive:
            props=next(ET.fromstring(archive.read(member)).iter(ns+"p")).find(ns+"pPr")
            if kind=="docx":
                jc=props.find(ns+"jc")
                assert (jc.get(ns+"val") if jc is not None else None)==word
            else:
                assert props.get("algn")==slide
        assert read_marks(target,kind,item["text"])==states(item)
    assert office(binary,"read",target)["blocks"][0]["alignment"]=="inherit"
    assert source.read_bytes()==before
    print(kind.upper(),"段落對齊、預覽、移除直接設定與原件保護通過",flush=True)


def verify(binary, root, kind):
    normal, bold, italic = (False, False, False), (True, False, False), (False, True, False)
    all_three, italic_line = (True, True, True), (False, True, True)
    text = "標😀Ab尾"
    initial = {"part": 1, "id": ("body/1" if kind == "docx" else "slide/1/1/1"),
               "before": "", "text": text,
               "marks": [{"start": 1, "end": 4, "bold": True}, {"start": 2, "end": 5, "italic": True},
                        {"start": 3, "end": 4, "bold": False}, {"start": 2, "end": 4, "underline": True}]}
    expected = [normal, bold, all_three, italic_line, italic]
    path = root / ("新檔." + kind)
    copy = root / ("另存." + kind)
    draft = office(binary, "read", kind, request={"preview": True, "edits": [initial]})
    assert draft["preview"]["width"] > 0 and states(draft["blocks"][0]) == expected
    assert office(binary, "save", kind, path, request={"edits": [initial]})["saved"]
    assert read_marks(path, kind, text) == expected
    verify_alignment(binary, path, root, kind)
    verify_baseline(binary, path, root, kind)
    verify_strike(binary, path, root, kind)
    if kind == "docx":
        inherited_line(binary, path, root / "繼承底線.docx")
        mixed_scripts(binary, path, root / "混合文字系統.docx")
    opened = office(binary, "read", path)
    assert states(opened["blocks"][0]) == expected
    revision = opened["revision"]
    edit = dict(initial, before=text, text=text, marks=[{"start": 1, "end": 4, "bold": False}, {"start": 2, "end": 3, "underline": False}])
    before = path.read_bytes()
    for bad in ({"start": 0, "end": 1, "baseline": "bad"}, {"start": 0, "end": 1, "strike": "false"}, {"start": 0, "end": 6, "bold": True}, {"start": 0, "end": 0, "italic": True},
                {"start": 0, "end": 1, "underline": 1}, {"start": 0, "end": 1}, {"start": 0, "end": 1, "italic": "false"}):
        rejected(binary, path, revision, dict(edit, marks=[bad]))
    assert path.read_bytes() == before
    assert office(binary, "save", path, copy, request={"revision": revision, "edits": [edit]})["saved"]
    assert path.read_bytes() == before and read_marks(copy, kind, text) == [normal, normal, italic, italic_line, italic]
    assert states(office(binary, "read", copy)["blocks"][0]) == [normal, normal, italic, italic_line, italic]
    appended = office(binary, "read", path, request={"revision": revision, "append": ["新😀段落"], "select_last": True})
    added = {"part": appended["part"], "id": appended["blocks"][0]["id"], "before": "新😀段落",
             "text": "新😀段落", "marks": [{"start": 1, "end": 3, "italic": True}]}
    assert office(binary, "update", path,
                  request={"revision": revision, "append": ["新😀段落"], "edits": [added, edit]})["saved"]
    final = office(binary, "read", path, request={"select_last": True})
    assert final["blocks"][0]["text"] == added["text"]
    assert states(final["blocks"][0]) == [normal, italic, italic, normal]
    saved = path.read_bytes()
    rejected(binary, path, revision, edit)
    assert path.read_bytes() == saved and saved != before
    print(kind.upper(), "新檔、草稿預覽、重疊格式、局部取消刪除線、取消粗體與底線、另存、追加段落／投影片及版本衝突通過。", flush=True)


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        for ext in ("docx", "pptx"):
            verify(Path(sys.argv[1]).resolve(), Path(folder), ext)
