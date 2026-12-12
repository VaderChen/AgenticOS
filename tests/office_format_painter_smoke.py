"""驗證 CLI 以讀回的文字效果跨格式套用，另存後獨立核對 XML。"""
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from office_format_smoke import office, read_marks

DEFAULT = dict(bold=False, italic=False, underline=False, strike=False, baseline="normal")


def effects_at(block, index):
    result = DEFAULT.copy()
    for mark in block.get("marks", []):
        if mark["start"] <= index < mark["end"]:
            result.update({key: mark[key] for key in DEFAULT if key in mark})
    return result


def check(binary, root):
    styles = {
        "docx": dict(DEFAULT, bold=True, underline=True, baseline="superscript"),
        "pptx": dict(DEFAULT, italic=True, strike=True, baseline="subscript"),
    }
    paths = {}
    text = "前😀文後"
    for kind, style in styles.items():
        target = root / ("原檔." + kind)
        paths[kind] = target
        edit = {"part": 1, "id": "body/1" if kind == "docx" else "slide/1/1/1",
                "before": "", "text": text, "alignment": "right",
                "marks": [dict(style, start=0, end=len(text))]}
        assert office(binary, "save", kind, target, request={"edits": [edit]})["saved"]

    for source, dest in [("docx", "pptx"), ("pptx", "docx")]:
        sample = office(binary, "read", paths[source])["blocks"][0]
        copied = effects_at(sample, 1)
        assert copied == styles[source]
        doc = office(binary, "read", paths[dest])
        block = doc["blocks"][0]
        edit = dict(part=doc["part"], id=block["id"], before=block["text"], text=block["text"],
                    marks=[dict(copied, start=1, end=3)])
        output = root / ("另存." + dest)
        assert office(binary, "save", paths[dest], output,
                      request={"revision": doc["revision"], "edits": [edit]})["saved"]
        saved = office(binary, "read", output)["blocks"][0]
        assert saved["text"] == text and saved["alignment"] == "right"
        expected = [styles[dest], copied, copied, styles[dest]]
        assert [effects_at(saved, i) for i in range(len(text))] == expected
        assert read_marks(output, dest, text) == [
            (v["bold"], v["italic"], v["underline"]) for v in expected]
        assert office(binary, "read", paths[dest])["revision"] == doc["revision"]
        print(source, "到", dest, "跨格式套用文字效果通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(sys.argv[1], Path(folder))
