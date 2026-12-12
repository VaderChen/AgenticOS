"""以正式 CLI 及獨立 XML 解析驗證直接字級和繼承。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET
from zipfile import ZipFile
import sys

from office_format_smoke import office, read_marks, rejected


def sizes(path, kind):
    word = kind == "docx"
    ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if word else "drawingml") + "/2006/main}"
    with ZipFile(path) as package:
        doc = ET.fromstring(package.read("word/document.xml" if word else "ppt/slides/slide1.xml"))
    values = []
    for run in doc.iter(ns+"r"):
        props = run.find(ns+"rPr")
        size = None
        if props is not None:
            if word:
                sz = props.find(ns+"sz")
                if sz is not None:
                    size = sz.get(ns+"val")
                assert props.find(ns+"szCs") is None if size is None else props.find(ns+"szCs").get(ns+"val") == size
            else:
                size = props.get("sz")
        for text in run.findall(ns+"t"):
            values.extend([int(size) if size else None] * len(text.text or ""))
    return values


def check(binary, root, kind):
    word = kind == "docx"
    text = "甲😀B乙"
    points = 16.5 if word else 16.23
    units = 33 if word else 1623
    path = root / ("測試." + kind)
    edit = {"part": 1, "id": "body/1" if word else "slide/1/1/1", "before": "", "text": text,
            "marks": [{"start": 0, "end": 4, "fontSize": 12, "bold": True},
                      {"start": 1, "end": 3, "fontSize": points, "underline": True}]}
    assert office(binary, "save", kind, path, request={"edits": [edit]})["saved"]
    normal = 24 if word else 1200
    assert sizes(path, kind) == [normal, units, units, normal]
    doc = office(binary, "read", path)
    marks = doc["blocks"][0]["marks"]
    assert [m["fontSize"] for m in marks] == [12, points, 12], marks
    edit["before"] = text
    before = path.read_bytes()
    for bad in [-1, 0.5, 401, True, "12", 10.25 if word else 10.001]:
        rejected(binary, path, doc["revision"], dict(edit, marks=[{"start": 1, "end": 2, "fontSize": bad}]))
    assert path.read_bytes() == before
    edit["marks"] = [{"start": 1, "end": 2, "fontSize": 0}]
    request = {"revision": doc["revision"], "edits": [edit]}
    draft = office(binary, "read", path, request=dict(request, preview=True))
    assert draft["preview"]["width"] > 0
    assert office(binary, "update", path, request=request)["saved"]
    assert sizes(path, kind) == [normal, None, units, normal]
    assert read_marks(path, kind, text) == [(True, False, i in (1, 2)) for i in range(4)]
    reopened = office(binary, "read", path)["blocks"][0]
    assert reopened["text"] == text
    assert [m.get("fontSize") for m in reopened["marks"]] == [12, None, points, 12]
    print(kind, "字級、預覽、繼承、原檔更新、XML 與無效數值保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        for kind in ("docx", "pptx"):
            check(sys.argv[1], Path(folder), kind)
