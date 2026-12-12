#!/usr/bin/env python3
"""以一般桌面帳號執行 python3 tests/office_slide_shapes_smoke.py /絕對路徑/agenticos。"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path
from xml.dom.minidom import parseString
from zipfile import ZipFile

BASE = "http://schemas.openxmlformats.org"
P = BASE + "/presentationml/2006/main"
A = BASE + "/drawingml/2006/main"
C = BASE + "/drawingml/2006/chart"
R = BASE + "/officeDocument/2006/relationships"
PKG = BASE + "/package/2006/relationships"
TYPES = BASE + "/package/2006/content-types"


def office(binary, action, *paths, request=None):
    command = [str(binary), "--office", action, *map(str, paths)]
    if request is not None:
        command.append("--stdin")
    response = subprocess.run(command, input=json.dumps(request) if request is not None else None,
                              text=True, capture_output=True, timeout=50)
    if response.returncode:
        raise RuntimeError(response.stderr.strip())
    return json.loads(response.stdout)


def build_fixture(seed, output):
    """沿用寫檔器產生的主題、母片與版面，第二張投影片測四種不同的形狀。"""
    with ZipFile(seed) as archive:
        files = {name: archive.read(name) for name in archive.namelist()}
    def insert(part, parent_name, namespace, child, attributes):
        doc = parseString(files[part])
        parent = doc.documentElement if parent_name is None else doc.getElementsByTagNameNS(namespace, parent_name)[0]
        name = f"{parent.prefix}:{child}" if parent.prefix else child
        entry = doc.createElementNS(namespace, name)
        for key, val in attributes.items():
            entry.setAttribute(key, val)
        parent.appendChild(entry)
        files[part] = doc.toxml(encoding="UTF-8")

    # 既有簡報只有一張投影片。新增關聯時保留既有圖文的編號。
    ids = parseString(files["ppt/presentation.xml"]).getElementsByTagNameNS(P, "sldId")
    next_id = str(1 + max(int(entry.getAttribute("id")) for entry in ids))
    insert("ppt/presentation.xml", "sldIdLst", P, "sldId", {"id": next_id, "xmlns:r": R, "r:id": "qaSlide"})
    insert("ppt/_rels/presentation.xml.rels", None, PKG, "Relationship",
           {"Id": "qaSlide", "Type": R + "/slide", "Target": "slides/slide2.xml"})
    for name, kind in [("/ppt/slides/slide2.xml", "presentationml.slide"), ("/ppt/charts/qa.xml", "drawingml.chart")]:
        insert("[Content_Types].xml", None, TYPES, "Override",
               {"PartName": name, "ContentType": "application/vnd.openxmlformats-officedocument." + kind + "+xml"})

    rels = parseString(files["ppt/slides/_rels/slide1.xml.rels"])
    for relation in list(rels.getElementsByTagNameNS(PKG, "Relationship")):
        if relation.getAttribute("Type") != R + "/slideLayout":
            relation.parentNode.removeChild(relation)
    files["ppt/slides/_rels/slide2.xml.rels"] = rels.toxml(encoding="UTF-8")
    insert("ppt/slides/_rels/slide2.xml.rels", None, PKG, "Relationship",
           {"Id": "qaChart", "Type": R + "/chart", "Target": "../charts/qa.xml"})

    xfrm = '<a:off x="100000" y="100000"/><a:ext cx="2000000" cy="500000"/>'
    def frame(number, name, uri, drawing):
        return f'''<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id="{number}" name="{name}"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>
<p:xfrm>{xfrm}</p:xfrm><a:graphic><a:graphicData uri="{uri}">{drawing}</a:graphicData></a:graphic></p:graphicFrame>'''

    def shape(number, name, run):
        return f'''<p:sp><p:nvSpPr><p:cNvPr id="{number}" name="{name}"/><p:cNvSpPr txBox="1"/><p:nvPr/></p:nvSpPr>
<p:spPr><a:xfrm>{xfrm}</a:xfrm><a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr>
<p:txBody><a:bodyPr/><a:lstStyle/><a:p>{run}</a:p></p:txBody></p:sp>'''

    chart = frame(2, "圖表", C, '<c:chart r:id="qaChart"/>')
    table = frame(5, "表格", BASE + "/drawingml/2006/table", '''<a:tbl><a:tblPr/><a:tblGrid><a:gridCol w="2000000"/></a:tblGrid>
<a:tr h="500000"><a:tc><a:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:t>表格</a:t></a:r></a:p></a:txBody><a:tcPr/></a:tc></a:tr></a:tbl>''')
    files["ppt/slides/slide2.xml"] = f'''<p:sld xmlns:p="{P}" xmlns:a="{A}" xmlns:c="{C}" xmlns:r="{R}">
<p:cSld><p:spTree><p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>
{chart}{shape(3, "文字", "<a:r><a:t>原文</a:t></a:r>")}{shape(4, "空白文字方塊", "")}{table}
</p:spTree></p:cSld></p:sld>'''.encode()
    files["ppt/charts/qa.xml"] = f'''<c:chartSpace xmlns:c="{C}"><c:chart><c:plotArea><c:layout/><c:pieChart>
<c:ser><c:idx val="0"/><c:order val="0"/><c:val><c:numLit><c:formatCode>General</c:formatCode>
<c:ptCount val="1"/><c:pt idx="0"><c:v>8</c:v></c:pt></c:numLit></c:val></c:ser>
</c:pieChart></c:plotArea><c:plotVisOnly val="1"/></c:chart></c:chartSpace>'''.encode()
    with ZipFile(output, "w") as archive:
        for name, data in files.items():
            archive.writestr(name, data)


def test(binary, root):
    seed, source = root / "空白.pptx", root / "測試.pptx"
    assert office(binary, "save", "pptx", seed, request={"edits": []})["saved"]
    build_fixture(seed, source)
    with ZipFile(source) as archive:
        chart = archive.read("ppt/charts/qa.xml")
    first = office(binary, "read", source)
    assert first["parts"] == 2
    page = office(binary, "read", source, request={"part": 2, "revision": first["revision"]})
    expected = {"slide/2/2/1": "原文", "slide/2/3/1": "", "slide/2/4/1:1/1": "表格"}
    assert {item["id"]: item["text"] for item in page["blocks"]} == expected
    assert all(item["editable"] for item in page["blocks"])
    original = source.read_bytes()
    phantom = {"part": 2, "id": "slide/2/1/1", "before": "", "text": "圖表不含文字段落"}
    try:
        office(binary, "update", source, request={"revision": page["revision"], "edits": [phantom]})
    except RuntimeError as error:
        assert "格式邊界" in str(error) or "找不到指定" in str(error)
    else:
        raise AssertionError("寫入不存在的簡報文字區塊")
    assert source.read_bytes() == original
    edits = [{"part": 2, "id": ident, "before": old, "text": old + "已修改"} for ident, old in expected.items()]
    request = {"edits": edits, "revision": page["revision"]}
    draft = office(binary, "read", source, request={**request, "part": 2, "page": 2, "preview": True})
    assert office(binary, "update", source, request=request)["saved"]
    assert office(binary, "read", source)["parts"] == 2
    reopened = office(binary, "read", source, request={"part": 2, "page": 2, "preview": True})
    assert {item["id"]: item["text"] for item in reopened["blocks"]} == {e["id"]: e["text"] for e in edits}
    assert reopened["preview"] == draft["preview"] and reopened["preview"]["pages"] == 2
    with ZipFile(source) as archive:
        assert archive.read("ppt/charts/qa.xml") == chart
    print("圖表、真實文字索引、空白文字方塊及表格儲存後均核對成功。")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as location:
        test(Path(sys.argv[1]).resolve(), Path(location))
