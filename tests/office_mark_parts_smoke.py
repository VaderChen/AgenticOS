#!/usr/bin/env python3
"""以標準函式庫驗證 OOXML 字元格式、複雜文字及超連結的保留。"""
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "linux" / "office"))
import preserve

W, A, P, R = preserve.W, preserve.A, preserve.P, preserve.R
tag = preserve.tag


def fixture(path, kind):
    if kind == "docx":
        # 文件使用預設命名空間，超連結使用獨立前綴，選取範圍橫跨三個文字節點。
        part = "word/document.xml"
        xml = f'''<document xmlns="{W}" xmlns:ref="{R}" xmlns:k="urn:vendor"><body>
        <p><pPr><shd xmlns:x="{W}" x:fill="F0F0F0"/><spacing/><outlineLvl/></pPr><r><t>旁</t></r><hyperlink ref:id="rId8"><r k:source="原" k:note="甲&#10;乙&#9;丙">
        <rPr><rFonts xmlns:x="{W}" x:ascii="Arial"/><i/><color xmlns:x="{W}" x:val="DC0000" x:themeColor="accent2" x:themeTint="BB"/><u xmlns:x="{W}" x:val="double" x:color="AD0033"/></rPr>
        <t>甲🙂</t><!--樣式間的附註--><t>乙 </t></r></hyperlink><r><t>旁</t></r></p>
        <p/><p><r><t>原文</t></r></p></body></document>'''
        ident = "body/1"
    else:
        part = "ppt/slides/custom.xml"
        xml = f'''<p:sld xmlns:p="{P}" xmlns:d="{A}" xmlns:ref="{R}" xmlns:k="urn:vendor"><p:cSld><p:spTree><p:sp><p:txBody>
        <d:p><d:pPr marL="234" algn="l"><d:buChar char="•"/></d:pPr><d:r><d:t>旁</d:t></d:r><d:r k:source="原" k:note="甲&#10;乙&#9;丙"><d:rPr i="1" u="dbl" lang="zh-TW"><d:ln/><d:solidFill><d:schemeClr val="accent2"><d:lumMod val="80000"/></d:schemeClr></d:solidFill><d:highlight><d:schemeClr val="accent3"><d:tint val="60000"/></d:schemeClr></d:highlight><d:latin typeface="Arial"/><d:hlinkClick ref:id="rId8"/></d:rPr>
        <d:t>甲🙂乙 </d:t></d:r><d:r><d:t>旁</d:t></d:r><d:endParaRPr/></d:p>
        <d:p/><d:p><d:r><d:t>原文</d:t></d:r></d:p></p:txBody></p:sp></p:spTree></p:cSld></p:sld>'''
        ident = "slide/1/1/1"
    with ZipFile(path, "w") as archive:
        archive.writestr("[Content_Types].xml", "<Types/>")
        archive.writestr("customXml/unrelated.xml", "<untouched/>")
        if kind == "pptx":
            archive.writestr("ppt/presentation.xml", f'<p:presentation xmlns:p="{P}" xmlns:r="{R}"><p:sldIdLst><p:sldId r:id="slide"/></p:sldIdLst></p:presentation>')
            archive.writestr("ppt/_rels/presentation.xml.rels", f'<Relationships xmlns="{preserve.PKG}"><Relationship Id="slide" Type="{R}/slide" Target="slides/custom.xml"/></Relationships>')
        archive.writestr(part, xml)
    return part, ident


def check_alignment(ns):
    # 直接測試空段落、方向繼承與第三方屬性，包含值內恰有同名屬性的情形。
    def apply(xml, mode):
        part = preserve.XmlPart(xml, (tag(ns,"pPr"), tag(W,"jc"), *preserve.AFTER_JC_TAGS))
        preserve.patch_alignment(part, ns, part.root, {"text":"", "alignment":mode})
        return part.bytes()

    for body in ["<p/>","<p><pPr/></p>"]:
        xml = body.replace("<p", f'<p xmlns="{ns}"',1).encode()
        for mode in ["center","right","justify","left","inherit"]:
            xml = apply(xml, mode)
            assert preserve.paragraph_alignment(ET.fromstring(xml),ns) == mode
    if ns == W:
        source=f'<z:p xmlns:z="{W}"><z:pPr><z:jc z:val="start"/></z:pPr></z:p>'.encode()
        assert preserve.paragraph_alignment(ET.fromstring(apply(apply(source,"center"),"start")),ns)=="start"
        special=source.replace(b'"start"',b'"distribute"')
    else:
        source=f"""<p xmlns="{A}" xmlns:v="urn:test"><pPr v:note=" algn='r'" algn = 'l' marL="18"/></p>""".encode()
        assert apply(source,"center") == source.replace(b" algn = 'l'", b' algn="ctr"')
        special=source.replace(b"algn = 'l'",b"algn='dist'")
    try:
        apply(special,"center")
    except ValueError as error:
        assert str(error)=="text_style_boundary"
    else:
        raise AssertionError("不應覆寫不支援的段落對齊")


def check_spacing(ns):
    def apply(raw, mode):
        part = preserve.XmlPart(raw, (tag(ns,"pPr"),tag(W,"spacing"),tag(A,"lnSpc"),*preserve.AFTER_SPACING))
        preserve.patch_spacing(part, ns, part.root, {"text":"", "lineSpacing":mode})
        return part.bytes()

    if ns == W:
        raw = f'<p xmlns="{W}" xmlns:x="{W}"><pPr><spacing x:before="80" x:after="180" x:afterAutospacing="0"/><ind x:left="20"/></pPr></p>'.encode()
        special = raw.replace(b'x:before="80"', b'x:lineRule="exact" x:line="300"')
    else:
        raw = f'<p xmlns="{A}"><pPr><spcBef><spcPts val="500"/></spcBef><buNone/></pPr></p>'.encode()
        special = raw.replace(b'<spcBef>', b'<lnSpc><spcPts val="1800"/></lnSpc><spcBef>')
    for mode in ["1.15", "2", "inherit"]:
        raw = apply(raw,mode)
        node = ET.fromstring(raw)
        assert preserve.paragraph_spacing(node,ns)==mode
        props = node.find(tag(ns,"pPr"))
        if ns == W:
            assert all(props[0].get(tag(W,k))==v for k,v in
                       [("before","80"),("after","180"),("afterAutospacing","0")])
            assert props[1].get(tag(W,"left"))=="20"
        else:
            assert props[-2][0].get("val")=="500" and props[-1].tag==tag(A,"buNone")
    assert preserve.paragraph_spacing(ET.fromstring(special),ns)=="unsupported"
    try:
        apply(special,"1")
    except ValueError as error:
        assert str(error)=="text_style_boundary"
    else:
        raise AssertionError("不應覆寫固定行高")


def run(root, kind):
    ns = W if kind == "docx" else A
    check_alignment(ns)
    check_spacing(ns)
    source = root / ("before." + kind)
    part, ident = fixture(source, kind)
    text = "旁甲🙂乙 旁"
    marks = [{"start": 1, "end": 5, "bold": True}, {"start": 2, "end": 4, "italic": False},
             {"start": 3, "end": 4, "bold": False}, {"start": 2, "end": 4, "underline": False}]
    marks.extend([{"start": 2, "end": 4, "fontSize": 12.5}, {"start": 3, "end": 4, "fontSize": 0}])
    marks.extend([{"start": 2, "end": 4, "fontColor": "#00aaBC"}, {"start": 3, "end": 4, "fontColor": "inherit"}])
    marks.extend([{"start": 2, "end": 4, "highlight": "#ffff00"}, {"start": 3, "end": 4, "highlight": "inherit"}])
    edit = {"before": text, "text": text, "marks": marks}
    empty_id = ident[:-1] + "2"
    empty = {"before": "", "text": " 新🙂字 ", "marks": [{"start": 1, "end": 3, "italic": True}]}
    rewrite_id = ident[:-1] + "3"
    rewrite = {"before": "原文", "text": "新🙂物件", "marks": [{"start": 1, "end": 3, "bold": True}]}
    edit["lineSpacing"]="1.15"
    empty["lineSpacing"]="1.5"
    rewrite["lineSpacing"]="2"
    edit["alignment"]="justify"
    empty["alignment"]="right"
    rewrite["alignment"]="center"
    result = root / ("marked." + kind)
    preserve.save(source, result, kind, {1: {ident: edit, empty_id: empty, rewrite_id: rewrite}})
    with ZipFile(source) as original, ZipFile(result) as saved:
        assert saved.testzip() is None
        assert all(saved.read(n) == original.read(n) for n in original.namelist() if n != part)
        data = saved.read(part)
    if ns == W:
        assert data.count("<!--樣式間的附註-->".encode()) == 1
    root = ET.fromstring(data)
    first, second, third = root.findall(".//" + tag(ns, "p"))
    assert [preserve.paragraph_alignment(item,ns) for item in (first,second,third)] == ["justify","right","center"]
    assert [preserve.paragraph_spacing(item,ns) for item in (first,second,third)] == ["1.15","1.5","2"]
    props = first.find(tag(ns,"pPr"))
    if ns==W:
        assert props.find(tag(W,"shd")).get(tag(W,"fill")) == "F0F0F0"
        assert [child.tag for child in props] == [tag(W,k) for k in ("shd","spacing","jc","outlineLvl")]
    else:
        assert props.get("marL")=="234" and props.find(tag(A,"buChar")).get("char")=="•"
    assert preserve.paragraph_data(first, ns)[2] == [
        {"start": 1, "end": 2, "bold": True, "italic": True, "underline": True},
        {"start": 2, "end": 3, "fontSize": 12.5, "fontColor": "#00AABC", "highlight": "#FFFF00", "bold": True, "italic": False, "underline": False},
        {"start": 3, "end": 4, "bold": False, "italic": False, "underline": False},
        {"start": 4, "end": 5, "bold": True, "italic": True, "underline": True}]
    assert preserve.paragraph_data(second, ns)[:3:2] == (" 新🙂字 ", [{"start": 1, "end": 3, "italic": True}])
    assert preserve.paragraph_data(third, ns)[:3:2] == ("新🙂物件", [{"start": 1, "end": 3, "bold": True}])
    selected = [r for r in first.iter(tag(ns, "r")) if r.get("{urn:vendor}source") == "原"]
    assert len(selected) == 4
    assert "".join(t.text or "" for r in selected for t in r.findall(tag(ns, "t"))) == "甲🙂乙 "
    for index, run in enumerate(selected):
        assert run.get("{urn:vendor}note") == "甲\n乙\t丙"
        props = run.find(tag(ns, "rPr"))
        marker = props.find(tag(ns, "highlight"))
        if index == 1:
            if ns == W:
                assert marker.get(tag(W, "val")) == "yellow"
                assert list(props).index(marker) < list(props).index(props.find(tag(W,"u")))
            else:
                assert marker.find(tag(A,"srgbClr")).get("val") == "FFFF00"
                assert props[2] == marker
        elif ns == A and index in (0, 3):
            assert marker[0].get("val") == "accent3" and marker[0][0].get("val") == "60000"
        else:
            assert marker is None
        if ns == W:
            line = props.find(tag(ns, "u"))
            assert line.get(tag(ns, "color")) == "AD0033"
            assert line.get(tag(ns, "val")) == ("double" if index in (0, 3) else "none")
            assert props.find(tag(ns, "bCs")).get(tag(ns, "val")) == props.find(tag(ns, "b")).get(tag(ns, "val"))
            color = props.find(tag(W, "color"))
            if index == 1:
                assert color.attrib == {tag(W, "val"): "00AABC"}
            elif index == 2:
                assert color is None
            else:
                assert color.attrib == {tag(W, "val"): "DC0000", tag(W, "themeColor"): "accent2", tag(W, "themeTint"): "BB"}
            assert props.find(tag(ns, "rFonts")).get(tag(ns, "ascii")) == "Arial"
        else:
            fill = props.find(tag(A, "solidFill"))
            assert props[0].tag == tag(A, "ln")
            if index == 1:
                assert props[1] == fill and fill[0].tag == tag(A, "srgbClr") and fill[0].get("val") == "00AABC"
            elif index == 2:
                assert fill is None
            else:
                assert fill[0].get("val") == "accent2" and fill[0][0].get("val") == "80000"
            assert props.get("u") == ("dbl" if index in (0, 3) else "none")
            assert props.find(tag(ns, "hlinkClick")).get(tag(R, "id")) == "rId8"
            assert props.get("lang") == "zh-TW" and props.find(tag(ns, "latin")).get("typeface") == "Arial"
    if ns == W:
        link, = first.findall(tag(W, "hyperlink"))
        assert link.get(tag(R, "id")) == "rId8" and list(link) == selected
        assert selected[-1].find(tag(ns, "t")).get(preserve.XML_SPACE) == "preserve"
    print(kind + " 螢光筆、局部格式、重疊順序、繼承、超連結、其他屬性、空段落及 Unicode 核對通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        for fmt in ("docx", "pptx"):
            run(Path(folder), fmt)
