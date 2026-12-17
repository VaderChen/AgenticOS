"""不需啟動 LibreOffice，從 OOXML 檢查標題優先順序與無文字頁。"""
from io import BytesIO
from pathlib import Path
import sys
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "linux/office"))
import preserve
from slide_append import A, P, PKG, R, title_order


def shape(kind, *runs):
    text = "".join(f"<a:r><a:t>{value}</a:t></a:r>" for value in runs)
    return (f'<p:sp><p:nvSpPr><p:nvPr><p:ph type="{kind}"/></p:nvPr></p:nvSpPr>'
            f'<p:txBody><a:p>{text}</a:p></p:txBody></p:sp>')


pages = [shape("body", "封面"),
         shape("body", "A") + shape("ctrTitle", "Item ", "12"),
         shape("sldNum", "3") + shape("dt", "2026"),
         shape("ftr", "Z") + shape("body", "item ２"),
         shape("title", "ITEM 02"),
         "",
         shape("body", "結尾")]
with ZipFile(BytesIO(), "w") as archive:
    ids, links = [], []
    for i, shapes in enumerate(pages, 1):
        ids.append(f'<p:sldId id="{255+i}" r:id="r{i}"/>')
        links.append(f'<Relationship Id="r{i}" Type="{R}/slide" Target="slides/slide{i}.xml"/>')
        archive.writestr(f"ppt/slides/slide{i}.xml",
                         f'<p:sld xmlns:p="{P}" xmlns:a="{A}"><p:cSld><p:spTree>{shapes}</p:spTree></p:cSld></p:sld>')
    archive.writestr("ppt/presentation.xml",
                     f'<p:presentation xmlns:p="{P}" xmlns:r="{R}"><p:sldIdLst>{"".join(ids)}</p:sldIdLst></p:presentation>')
    archive.writestr("ppt/_rels/presentation.xml.rels",
                     f'<Relationships xmlns="{PKG}">{"".join(links)}</Relationships>')
    assert title_order(archive, preserve, None, 2, 5) == [1, 4, 5, 2, 3, 6, 7]
    assert title_order(archive, preserve, None, 2, 5, True) == [1, 2, 4, 5, 3, 6, 7]
    # 同值按目前頁序，無標題者只移至最後一個選取位置。
    draft = [1, 5, 3, 2, 4, 6, 7]
    assert title_order(archive, preserve, draft, selected=[5, 2, 4, 3]) == [1, 5, 4, 2, 3, 6, 7]
    assert title_order(archive, preserve, draft, selected=[5, 2, 4], descending=True) == [1, 2, 3, 5, 4, 6, 7]
    assert draft == [1, 5, 3, 2, 4, 6, 7]
    for bad in [[], [1], [2, 2], [0, 1], [1, 8]]:
        try:
            title_order(archive, preserve, None, selected=bad)
        except ValueError:
            continue
        raise AssertionError(bad)
print("標題優先、分段文字、頁尾與頁碼排除、同值與空白頁順序通過")
