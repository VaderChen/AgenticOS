"""以正式 CLI 建立 16 色測試檔，再獨立核對文字標示與字色。"""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from office_format_smoke import office, rejected
from office_font_color_smoke import colors

PALETTE = [
    ("black", "000000"), ("blue", "0000FF"), ("cyan", "00FFFF"), ("green", "00FF00"),
    ("magenta", "FF00FF"), ("red", "FF0000"), ("yellow", "FFFF00"), ("white", "FFFFFF"),
    ("darkBlue", "000080"), ("darkCyan", "008080"), ("darkGreen", "008000"), ("darkMagenta", "800080"),
    ("darkRed", "800000"), ("darkYellow", "808000"), ("darkGray", "808080"), ("lightGray", "C0C0C0"),
]


def highlights(path, kind):
    word = kind == "docx"
    ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if word else "drawingml") + "/2006/main}"
    with ZipFile(path) as package:
        doc = ET.fromstring(package.read("word/document.xml" if word else "ppt/slides/slide1.xml"))
    result = []
    for run in doc.iter(ns+"r"):
        markers = run.findall(ns+"rPr/"+ns+"highlight")
        assert len(markers) <= 1
        value = None
        if markers:
            value = markers[0].get(ns+"val") if word else markers[0].find(ns+"srgbClr").get("val")
        for node in run.findall(ns+"t"):
            result.extend([value] * len(node.text or ""))
    return result


def check(binary, folder, kind):
    path = folder / ("原件." + kind)
    output = folder / ("副本." + kind)
    text = "甲😀乙ABC0123456789"
    assert len(text) == len(PALETTE)
    marks = [{"start": 0, "end": len(text), "fontColor": "#113355", "bold": True, "fontSize": 16.5}]
    marks.extend({"start": i, "end": i+1, "highlight": "#"+rgb.lower()} for i, (_, rgb) in enumerate(PALETTE))
    edit = {"part": 1, "id": "body/1" if kind == "docx" else "slide/1/1/1", "before": "", "text": text,
            "marks": marks}
    assert office(binary, "save", kind, path, request={"edits": [edit]})["saved"]
    original = path.read_bytes()
    expected = [pair[0 if kind == "docx" else 1] for pair in PALETTE]
    assert highlights(path, kind) == expected
    doc = office(binary, "read", path)
    assert [m["highlight"] for m in doc["blocks"][0]["marks"]] == ["#"+v for _, v in PALETTE]
    edit["before"] = text
    for bad in ["#123456", "#ff0", "yellow", False, 1]:
        rejected(binary, path, doc["revision"], dict(edit, marks=[{"start": 1, "end": 2, "highlight": bad}]))
    edit["marks"] = [{"start": 1, "end": 4, "highlight": "#FFFF00"},
                     {"start": 1, "end": 3, "highlight": "inherit"}]
    request = {"revision": doc["revision"], "edits": [edit]}
    preview = office(binary, "read", path, request=dict(request, preview=True))
    assert preview["preview"]["width"] > 0
    assert office(binary, "save", path, output, request=request)["saved"]
    assert path.read_bytes() == original
    expected[1:4] = [None, None, expected[6]]
    assert highlights(output, kind) == expected
    assert office(binary, "update", path, request=request)["saved"]
    assert highlights(path, kind) == expected
    assert colors(path, kind) == ["113355"] * len(text)
    block = office(binary, "read", path)["blocks"][0]
    assert block["text"] == text
    assert all(m["fontSize"] == 16.5 and m["bold"] for m in block["marks"])
    assert [m.get("highlight") for m in block["marks"] for _ in range(m["start"], m["end"])][1:4] == [None, None, "#FFFF00"]
    print(kind, "16 色螢光筆、預覽、另存、原檔更新、重疊選取、清除、XML 與錯誤保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as temp:
        for kind in ("docx", "pptx"):
            check(sys.argv[1], Path(temp), kind)
