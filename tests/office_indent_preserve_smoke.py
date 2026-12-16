"""驗證既有段落的首行、懸掛縮排和不支援的直接設定。"""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "linux/office"))
from preserve import A, W, XmlPart, paragraph_indent, patch_indent, tag


def paragraph(ns, attributes):
    props = (f'<x:pPr><x:ind {attributes}/></x:pPr>' if ns == W
             else f'<x:pPr {attributes}/>')
    data = f'<x:p xmlns:x="{ns}">{props}<x:r><x:t>正文</x:t></x:r></x:p>'
    return XmlPart(data.encode(), (tag(ns, "pPr"), tag(W, "ind")))


for ns, attrs in [(W, 'x:firstLine="120"'), (W, 'x:hanging="240"'),
                  (A, 'indent="-228600" lvl="2" algn="ctr"')]:
    part = paragraph(ns, attrs)
    patch_indent(part, ns, part.root, {"text": "正文", "indentLeft": "18"}, ["indentLeft"])
    new = XmlPart(part.bytes()).root
    assert paragraph_indent(new, ns, "indentLeft") == "18"
    for original, updated in zip(part.root.iter(), new.iter()):
        assert original.attrib.items() <= updated.attrib.items()

for ns, attrs in [(W, 'x:leftChars="150"'), (W, 'x:start="240"'),
                  (W, 'x:left="-120"'), (A, 'marL="12701"'), (A, 'marL="1270000"')]:
    part = paragraph(ns, attrs)
    assert paragraph_indent(part.root, ns, "indentLeft") == "unsupported"
    try:
        patch_indent(part, ns, part.root, {"text": "正文", "indentLeft": "0"}, ["indentLeft"])
    except ValueError as exc:
        assert str(exc) == "text_style_boundary" and not part.patches
    else:
        raise AssertionError(attrs)
    patch_indent(part, ns, part.root, {"text": "正文", "indentRight": "6"}, ["indentRight"])
    result = XmlPart(part.bytes()).root
    assert paragraph_indent(result, ns, "indentRight") == "6"
    assert paragraph_indent(result, ns, "indentLeft") == "unsupported"

print("DOCX 與 PPTX 保留首行、懸掛、層級、自訂縮排與單側修改通過")

for ns, attrs in [(W, 'x:left="480" x:hanging="360"'), (A, 'marL="304800" indent="-228600"')]:
    part = paragraph(ns, attrs)
    assert paragraph_indent(part.root, ns, "indentFirst") == "-18"
    for value in ("12", "-7", "0", "inherit"):
        patch_indent(part, ns, part.root, {"text":"正文","indentFirst":value}, ["indentFirst"])
        part = XmlPart(part.bytes(), (tag(ns, "pPr"), tag(W, "ind")))
        assert paragraph_indent(part.root, ns, "indentFirst") == value
        assert paragraph_indent(part.root, ns, "indentLeft") == "24"
        if ns == W:
            attrs = part.root.find(".//" + tag(W,"ind")).attrib
            assert not (tag(W,"firstLine") in attrs and tag(W,"hanging") in attrs)

for ns, attrs in [(W,'x:firstLineChars="200"'),(W,'x:hangingChars="150"'),
                  (W,'x:firstLine="120" x:hanging="60"'),(A,'indent="-12701"')]:
    part = paragraph(ns, attrs)
    assert paragraph_indent(part.root,ns,"indentFirst") == "unsupported"
    patch_indent(part,ns,part.root,{"text":"正文","indentLeft":"6"},["indentLeft"])
    new = XmlPart(part.bytes()).root
    for original, updated in zip(part.root.iter(),new.iter()):
        assert original.attrib.items() <= updated.attrib.items()
print("切換首行、懸掛、歸零、繼承及保留字元縮排通過")
