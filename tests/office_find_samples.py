"""建立搜尋用合成文件，或從既有檔獨立挑選一筆可核對的跨頁文字。"""
import json
import sys
from collections import Counter
from pathlib import Path

from docx import Document
from openpyxl import Workbook, load_workbook
from pptx import Presentation
from pptx.util import Inches

FIRST = "起點 Start 📝"
TARGET = "第二處 🎼 TargetMarker 混合文字"
COUNT = 70
LONG_BLOCK = "字" * 3500 + " 🧭 RangeKey 🎼 RangeKey 結尾"


def create(folder):
    folder.mkdir(exist_ok=True)
    paragraphs = [f"Signal {i:02}" for i in range(1, COUNT + 1)]
    document = Document()
    document.add_paragraph(FIRST)
    for text in paragraphs:
        document.add_paragraph(text)
    document.add_paragraph(TARGET)
    document.add_paragraph(LONG_BLOCK)
    document.save(folder / "source.docx")

    slides = Presentation()
    for group in [[FIRST], paragraphs, [TARGET, LONG_BLOCK]]:
        slide = slides.slides.add_slide(slides.slide_layouts[6])
        frame = slide.shapes.add_textbox(Inches(1), Inches(1), Inches(7), Inches(4)).text_frame
        for i, text in enumerate(group):
            paragraph = frame.paragraphs[0] if i == 0 else frame.add_paragraph()
            paragraph.text = text
    slides.save(folder / "source.pptx")

    workbook = Workbook()
    workbook.active["A1"] = FIRST
    hidden = workbook.create_sheet("隱藏頁")
    hidden.sheet_state = "hidden"
    hidden["A1"] = "Signal 隱藏頁應跳過"
    visible = workbook.create_sheet("遠端資料")
    for i, text in enumerate(paragraphs, 1):
        visible.cell(i, 2, text)
    visible["BC9876"] = TARGET
    visible["BC9877"] = "=65000+21"
    workbook.save(folder / "source.xlsx")


def inspect_sample(path):
    # 以獨立的相容程式庫取得來源位置與完整原文，讓搜尋與跳轉互相獨立驗證。
    entries = []
    if path.suffix == ".docx":
        entries = [(p.text, {"paragraph": i + 1}) for i, p in enumerate(Document(path).paragraphs)]
        choose = lambda location: location["paragraph"] > 24
    elif path.suffix == ".pptx":
        for i, slide in enumerate(Presentation(path).slides):
            for shape in slide.shapes:
                if shape.has_text_frame:
                    entries.extend((p.text, {"part": i + 1}) for p in shape.text_frame.paragraphs)
        choose = lambda location: location["part"] > 1
    elif path.suffix == ".xlsx":
        workbook = load_workbook(path, read_only=True, data_only=False)
        try:
            visible = [i for i, ws in enumerate(workbook.worksheets) if ws.sheet_state == "visible"]
            for i in visible:
                ws = workbook.worksheets[i]
                if ws.max_row and ws.max_column and ws.max_row * ws.max_column > 175000:
                    continue
                for row in ws.iter_rows():
                    for cell in row:
                        if cell.data_type in ("s", "inlineStr") and isinstance(cell.value, str):
                            entries.append((cell.value, {"sheet": i, "address": cell.coordinate}))
            choose = lambda location: location["sheet"] != visible[0]
        finally:
            workbook.close()
    else:
        raise ValueError("樣本格式不支援")

    def eligible(text):
        return 4 <= len(text) <= 50 and text == text.strip() and text.isprintable()

    counts = Counter(t.casefold() for t, _ in entries if eligible(t))
    for text, location in entries:
        if choose(location) and eligible(text) and counts[text.casefold()] == 1:
            if sum(text.casefold() in other.casefold() for other, _ in entries) == 1:
                return dict(text=text, **location)
    raise ValueError("樣本缺少可獨立核對的跨頁項目")


if __name__ == "__main__":
    if sys.argv[1] == "create":
        create(Path(sys.argv[2]))
    elif sys.argv[1] == "inspect":
        print(json.dumps(inspect_sample(Path(sys.argv[2])), ensure_ascii=False))
    else:
        raise ValueError("請指定 create 或 inspect")
