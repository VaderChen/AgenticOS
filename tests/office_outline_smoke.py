"""確認 Word 文件大綱與編輯器使用相同的段落位移。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from office_slide_shapes_smoke import office


def fixture(binary, root, long=False):
    seed = root / "seed.docx"
    office(binary, "save", "docx", seed, request={"append":["內文"]})
    with ZipFile(seed) as archive:
        files = {k:archive.read(k) for k in archive.namelist()}
    styles = b"""<w:style w:type="paragraph" w:styleId="Overview"><w:name w:val="Overview"/>
    <w:pPr><w:outlineLvl w:val="0"/></w:pPr></w:style>
    <w:style w:type="paragraph" w:styleId="Section"><w:name w:val="Section"/>
    <w:basedOn w:val="Overview"/></w:style>"""
    files["word/styles.xml"] = files["word/styles.xml"].replace(b"</w:styles>",styles+b"</w:styles>")
    def para(text, level=None):
        prop = "" if not level else ('<w:pStyle w:val="Section"/>' if level==1 else f'<w:outlineLvl w:val="{level-1}"/>')
        return f"<w:p><w:pPr>{prop}</w:pPr><w:r><w:t>{text}</w:t></w:r></w:p>"
    rows = [para("營運摘要",1),para("成長趨勢",2),para("各地區的營業額持續成長。"),
            '<w:tbl><w:tblGrid><w:gridCol w:w="3000"/></w:tblGrid><w:tr><w:tc>'+para("表格內標題",2)+'</w:tc></w:tr></w:tbl>',
            para("銷售分析",2),para("通路",3)]
    rows.extend(para(f"第 {n} 週") for n in range(1,26))
    rows.extend([para("下季規劃",1),para("產品開發",2),para("市場調查",3),para("進行使用者訪談。"),
                 para("里程碑",2),para("六月完成第一輪測試。"),para("附件",1),para("會議紀錄",2)])
    if long:
        rows.extend(para(f"章節 {n}",2) for n in range(260))
    body = files["word/document.xml"]
    files["word/document.xml"] = body[:body.index(b"<w:body>")+8]+''.join(rows).encode()+body[body.index(b"<w:sectPr"):]
    path = root / "季度營運計畫.docx"
    with ZipFile(path,"w") as dest:
        for name,data in files.items():
            dest.writestr(name,data)
    return path


def test(binary, root):
    path = fixture(binary, root, True)
    original = path.read_bytes()
    first = office(binary,"read",path,request={"outline":True})
    heads = first["outline"]
    assert [h["text"] for h in heads[:5]] == ["營運摘要","成長趨勢","銷售分析","通路","下季規劃"], heads[:6]
    assert [h["level"] for h in heads[:5]] == [1,2,2,3,1]
    assert len(heads)==256 and first["next_offset"]>256
    row = heads[4]
    loaded = office(binary,"read",path,request={"offset":row["offset"]})
    assert loaded["blocks"][0]["id"] == row["id"] and loaded["blocks"][0]["text"]==row["text"]
    query = dict(outline=True,offset=first["next_offset"],revision=first["revision"])
    messages = [{"id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}},
                {"method":"notifications/initialized"},
                {"id":2,"method":"tools/call","params":{"name":"office_read","arguments":{
                    "path":str(path),"request":json.dumps(query)}}}]
    data = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages)
    response = subprocess.check_output([binary,"--mcp","--allow","office_read"],input=data,text=True,timeout=60)
    last = json.loads(response.splitlines()[-1])["result"]["structuredContent"]
    assert last["next_offset"] is None and len(last["outline"])==14
    assert last["outline"][-1]["text"]=="章節 259"
    for bad in [dict(outline=True,offset=12),dict(outline=True,preview=True),dict(outline=True,statistics=True)]:
        try:
            office(binary,"read",path,request=bad)
        except RuntimeError:
            continue
        raise AssertionError(bad)
    assert path.read_bytes()==original
    print("DOCX 大綱繼承、直接層級、表格略過、跨段落跳轉與 MCP 分頁通過")
    blocks = office(binary,"read",path,request={})["blocks"]
    assert blocks[0]["outlineLevel"]=="inherit" and blocks[1]["outlineLevel"]=="2"
    def edit(i,level):
        b = blocks[i]
        return dict(part=1,id=b["id"],before=b["text"],text=b["text"],outlineLevel=level)
    for invalid in (edit(0,"10"),edit(0,"0"),edit(3,"3")):
        try:
            office(binary,"update",path,request=dict(revision=first["revision"],edits=[invalid]))
        except RuntimeError:
            continue
        raise AssertionError(invalid)
    edits = [edit(0,"body"),edit(1,"9"),dict(edit(2,"3"),text="營收概況",alignment="center",indentLeft="6",spaceAfter="9")]
    request = dict(revision=first["revision"],edits=edits)
    draft = office(binary,"read",path,request=dict(request,outline=True))
    assert [h["level"] for h in draft["outline"][:3]]==[9,3,2],draft["outline"][:4]
    assert draft["outline"][1]["text"]=="營收概況" and path.read_bytes()==original
    messages[-1]["params"] = {"name":"office_update","arguments":{"path":str(path),"request":json.dumps(request)}}
    data = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages)
    response = subprocess.check_output([binary,"--mcp","--allow","office_update"],input=data,text=True,timeout=60)
    assert json.loads(response.splitlines()[-1])["result"]["structuredContent"]["saved"]
    saved = office(binary,"read",path,request={})
    blocks = saved["blocks"]
    assert [b["outlineLevel"] for b in blocks[:3]] == ["body","9","3"]
    assert blocks[2]["alignment"]=="center" and blocks[2]["indentLeft"]=="6" and blocks[2]["spaceAfter"]=="9"
    with ZipFile(path) as archive:
        assert b'w:val="Section"' in archive.read("word/document.xml")
        with ZipFile(root/"seed.docx") as seed:
            assert all(archive.read(k)==seed.read(k) for k in seed.namelist() if k not in ("word/document.xml","word/styles.xml"))
    office(binary,"update",path,request=dict(revision=saved["revision"],edits=[edit(0,"inherit"),edit(2,"inherit")]))
    restored = office(binary,"read",path,request={"outline":True})
    assert [h["level"] for h in restored["outline"][:3]]==[1,9,2]
    print("大綱層級編輯、本文、繼承、格式合併、MCP 寫回及檔案保留通過")


if __name__=="__main__":
    if "--fixture" in sys.argv:
        fixture(sys.argv[1],Path("/tmp"))
    else:
        with TemporaryDirectory() as folder:
            test(sys.argv[1],Path(folder))
