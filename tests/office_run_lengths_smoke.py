#!/usr/bin/env python3
"""以一般桌面帳號執行 python3 tests/office_run_lengths_smoke.py /絕對路徑/agenticos。"""
import tempfile
import sys
from pathlib import Path
from xml.dom import Node
from xml.dom.minidom import parseString
from zipfile import ZipFile

from office_slide_shapes_smoke import A, office

W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
WORDS = ("A🙂", "", "粗2", "z")
LENGTHS = [len(text) for text in WORDS]


def mixed_fixture(seed, target, part, ns):
    with ZipFile(seed) as original, ZipFile(target, "w") as modified:
        for info in original.infolist():
            data = original.read(info)
            if info.filename == part:
                xml = parseString(data)
                paragraph = xml.getElementsByTagNameNS(ns, "p")[0]
                for item in list(paragraph.childNodes):
                    if item.nodeType != Node.ELEMENT_NODE or item.localName != "pPr":
                        paragraph.removeChild(item)
                def make(name):
                    qname = f"{paragraph.prefix}:{name}" if paragraph.prefix else name
                    return xml.createElementNS(ns, qname)
                for i, text in enumerate(WORDS):
                    run = paragraph.appendChild(make("r"))
                    if i in (1, 2):
                        properties = run.appendChild(make("rPr"))
                        style = "i" if i == 1 else "b"
                        if ns == A:
                            properties.setAttribute(style, "1")
                        else:
                            properties.appendChild(make(style))
                    run.appendChild(make("t")).appendChild(xml.createTextNode(text))
                data = xml.toxml(encoding="UTF-8")
            modified.writestr(info, data)


def spans(path, part, ns):
    with ZipFile(path) as archive:
        paragraph = parseString(archive.read(part)).getElementsByTagNameNS(ns, "p")[0]
    result = []
    for run in paragraph.getElementsByTagNameNS(ns, "r"):
        styles = run.getElementsByTagNameNS(ns, "rPr")
        text = run.getElementsByTagNameNS(ns, "t")[0]
        result.append(("".join(node.data for node in text.childNodes), styles[0].toxml() if styles else ""))
    return result


def test(binary, root, kind):
    ns, part = (W, "word/document.xml") if kind == "docx" else (A, "ppt/slides/slide1.xml")
    seed = root / ("範本." + kind)
    source = root / ("混合樣式." + kind)
    assert office(binary, "save", kind, seed, request={"edits": []})["saved"]
    mixed_fixture(seed, source, part, ns)
    initial_spans = spans(source, part, ns)
    original = "".join(WORDS)
    full = office(binary, "read", source)
    block = next(block for block in full["blocks"] if block["text"] == original)
    locator = block["id"]
    assert block["editable"] and block["runLengths"] == LENGTHS

    for mode, expected in [("fullwidth", ["Ａ🙂", "", "粗２", "ｚ"]), ("halfwidth", WORDS)]:
        edit = dict(part=1, id=locator, before=full["blocks"][0]["text"], width=mode)
        request = dict(revision=full["revision"], edits=[edit])
        office(binary, "update", source, request=request)
        full = office(binary, "read", source)
        assert full["blocks"][0]["text"] == "".join(expected)
        assert spans(source, part, ns) == [(word, style) for word, (_, style) in zip(expected, initial_spans)]

    def change(before, text, revision, lengths=None):
        edit = {"part": 1, "id": locator, "before": before, "text": text}
        if lengths is not None:
            edit["runLengths"] = lengths
        return {"edits": [edit], "revision": revision}

    changed = office(binary, "update", source, request=change(original, "測試", full["revision"]))
    short = office(binary, "read", source)["blocks"][0]
    assert short["text"] == "測試" and short["runLengths"] == [2, 0, 0, 0]
    unchanged = source.read_bytes()
    for wrong in ([5, 0], [1, 0, 0, 1], [0] * 8193):
        try:
            office(binary, "update", source, request=change("測試", original, changed["revision"], wrong))
        except RuntimeError:
            pass
        else:
            raise AssertionError("不相符的文字節點長度不應通過")
        assert source.read_bytes() == unchanged
    restore = change("測試", original, changed["revision"], LENGTHS)
    pending = office(binary, "read", source, request={**restore, "preview": True})
    assert source.read_bytes() == unchanged and pending["blocks"][0]["runLengths"] == LENGTHS
    restored = office(binary, "update", source, request=restore)
    reopened = office(binary, "read", source, request={"preview": True})
    assert reopened["blocks"][0] == pending["blocks"][0] and reopened["preview"] == pending["preview"]
    assert spans(source, part, ns) == initial_spans

    # 字串完全相同，只有 emoji 由第一個節點移到原有的空白斜體節點。
    altered = [1, 1, 2, 1]
    office(binary, "update", source, request=change(original, original, restored["revision"], altered))
    assert office(binary, "read", source)["blocks"][0]["runLengths"] == altered
    final = spans(source, part, ns)
    assert [s[0] for s in final] == ["A", "🙂", "粗2", "z"]
    assert [s[1] for s in final] == [s[1] for s in initial_spans]
    print(f"{kind} 的粗體、斜體、空白文字節點及 emoji 分布經儲存、復原及重開比對一致。")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as location:
        for kind in ("docx", "pptx"):
            test(Path(sys.argv[1]).resolve(), Path(location), kind)
