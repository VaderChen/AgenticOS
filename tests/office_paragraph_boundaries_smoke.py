"""在記憶體建立 DOCX 正文，驗證排序不拆開表格、欄位及分節。"""
from io import BytesIO
from pathlib import Path
import sys
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "linux/office"))
from preserve import W, sort_paragraphs, move_paragraphs


def sort(inner, start=1, move=False, reverse=False):
    stream = BytesIO()
    with ZipFile(stream, "w") as archive:
        archive.writestr("word/document.xml", f'<w:document xmlns:w="{W}"><w:body>{inner}</w:body></w:document>')
    with ZipFile(stream) as archive:
        if move:
            return move_paragraphs(archive, start, 1, start+2)["word/document.xml"].decode()
        return sort_paragraphs(archive, start, 2, reverse=reverse)["word/document.xml"].decode()


a = '<w:p><w:r><w:t>Item2</w:t></w:r></w:p>'
b = '<w:p><w:r><w:rPr><w:b/></w:rPr><w:t>item10</w:t></w:r></w:p>'
assert '<w:tbl/>' + a + b in sort('<w:tbl/>' + b + a, 2)
for blocked in ['<w:tbl/>','<w:p><w:pPr><w:sectPr/></w:pPr></w:p>',
                '<w:p><w:fldSimple/></w:p>', '<w:p><w:ins/></w:p>', '<w:p><w:bookmarkStart/></w:p>']:
    for move, reverse in [(False, False), (True, False), (False, True)]:
        try:
            sort(b + blocked + a, move=move, reverse=reverse)
        except ValueError as exc:
            assert str(exc) == "text_style_boundary"
        else:
            raise AssertionError(blocked)
print("正文移動與排序保留原始格式並拒絕跨表格、分節、欄位、修訂與書籤")
