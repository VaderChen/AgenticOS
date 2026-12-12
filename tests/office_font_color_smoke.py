"""從正式 CLI 修改字色，以獨立 XML 解析核對直接色、移除與原件保護。"""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from office_format_smoke import office, read_marks, rejected


def colors(path, kind):
    word = kind == "docx"
    ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if word else "drawingml") + "/2006/main}"
    with ZipFile(path) as package:
        doc = ET.fromstring(package.read("word/document.xml" if word else "ppt/slides/slide1.xml"))
    result = []
    for run in doc.iter(ns+"r"):
        value = None
        if word:
            node = run.find(ns+"rPr/"+ns+"color")
            if node is not None:
                value = node.get(ns+"val")
        else:
            node = run.find(ns+"rPr/"+ns+"solidFill/"+ns+"srgbClr")
            if node is not None:
                value = node.get("val")
        for text in run.findall(ns+"t"):
            result.extend([value] * len(text.text or ""))
    return result


def check(binary, folder, kind):
    path = folder / ("來源." + kind)
    copy = folder / ("另存." + kind)
    text = "甲😀B乙"
    edit = {"part": 1, "id": "body/1" if kind == "docx" else "slide/1/1/1", "before": "", "text": text,
            "marks": [{"start": 0, "end": 4, "fontColor": "#000000", "bold": True, "fontSize": 12.5},
                      {"start": 1, "end": 3, "fontColor": "#aabbcc", "underline": True},
                      {"start": 2, "end": 3, "fontColor": "#FFFFFF"}]}
    assert office(binary, "save", kind, path, request={"edits": [edit]})["saved"]
    assert colors(path, kind) == ["000000", "AABBCC", "FFFFFF", "000000"]
    original = path.read_bytes()
    doc = office(binary, "read", path)
    assert [m["fontColor"] for m in doc["blocks"][0]["marks"]] == ["#000000", "#AABBCC", "#FFFFFF", "#000000"]
    edit["before"] = text
    for bad in ["red", "#0", "000000", "#ABCDEF00", "#fg0000", "#123456\n", False, 1]:
        rejected(binary, path, doc["revision"], dict(edit, marks=[{"start": 0, "end": 1, "fontColor": bad}]))
    edit["marks"] = [{"start": 1, "end": 2, "fontColor": "inherit"}]
    request = {"revision": doc["revision"], "edits": [edit]}
    preview = office(binary, "read", path, request=dict(request, preview=True))
    assert preview["preview"]["width"] > 0
    assert office(binary, "save", path, copy, request=request)["saved"]
    assert path.read_bytes() == original
    assert colors(copy, kind) == ["000000", None, "FFFFFF", "000000"]
    assert office(binary, "update", path, request=request)["saved"]
    assert colors(copy, kind) == colors(path, kind)
    reopened = office(binary, "read", path)["blocks"][0]
    assert reopened["text"] == text and all(m["fontSize"] == 12.5 for m in reopened["marks"])
    assert [m.get("fontColor") for m in reopened["marks"]] == ["#000000", None, "#FFFFFF", "#000000"]
    assert read_marks(path, kind, text) == [(True, False, i in (1, 2)) for i in range(4)]
    print(kind, "文字顏色、重疊、繼承、預覽、另存、更新、XML 與錯誤保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as temp:
        for kind in ("docx", "pptx"):
            check(sys.argv[1], Path(temp), kind)
