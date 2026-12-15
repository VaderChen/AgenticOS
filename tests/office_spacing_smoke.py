"""透過正式文件引擎預覽、另存及更新，獨立檢查 OOXML 行距。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from xml.etree import ElementTree as ET
from zipfile import ZipFile
import sys

from office_slide_shapes_smoke import office

binary = sys.argv[1]
with TemporaryDirectory() as root:
    for kind in ("docx", "pptx"):
        word = kind == "docx"
        dest = Path(root) / ("行距." + kind)
        member = "word/document.xml" if word else "ppt/slides/slide1.xml"
        ns = "{http://schemas.openxmlformats.org/" + ("wordprocessingml" if word else "drawingml") + "/2006/main}"
        text = "測試段落 😀"
        edit = dict(part=1, id="body/1" if word else "slide/1/1/1", before="", text=text,
                    indentLeft="18", indentRight="24", lineSpacing="1.5", spaceBefore="6", spaceAfter="12", alignment="center", marks=[dict(start=0,end=2,bold=True)])
        assert office(binary, "save", kind, dest, request=dict(edits=[edit]))["saved"]
        for value, coefficient in [("1.5",150),("2",200),("1.15",115),("1",100),("inherit",None)]:
            current = office(binary,"read",dest)
            block = current["blocks"][0]
            if value != "1.5":
                change = dict(part=1,id=block["id"],before=text,text=text,lineSpacing=value)
                args = dict(revision=current["revision"], edits=[change])
                if value == "2":
                    raw = dest.read_bytes()
                    preview = office(binary,"read",dest,request=dict(args,preview=True))
                    assert preview["blocks"][0]["lineSpacing"] == value and preview["preview"]["width"]>0
                    assert dest.read_bytes()==raw
                assert office(binary,"update",dest,request=args)["saved"]
                block = office(binary,"read",dest)["blocks"][0]
            assert block["lineSpacing"] == value and block["alignment"]=="center",block
            assert block["indentLeft"]=="18" and block["indentRight"]=="24", block
            assert block["spaceBefore"]=="6" and block["spaceAfter"]=="12", block
            assert block["text"]==text and block["marks"][0]["bold"]
            with ZipFile(dest) as archive:
                assert archive.testzip() is None
                para = next(ET.fromstring(archive.read(member)).iter(ns+"p"))
                props = para.find(ns+"pPr")
                if word:
                    ind=props.find(ns+"ind")
                    assert ind.get(ns+"left")=="360" and ind.get(ns+"right")=="480"
                    assert list(props).index(props.find(ns+"spacing")) < list(props).index(ind) < list(props).index(props.find(ns+"jc"))
                    node=props.find(ns+"spacing")
                    assert node.get(ns+"before")=="120" and node.get(ns+"after")=="240"
                    if coefficient:
                        assert node.get(ns+"line")==str(coefficient*240//100)
                        assert node.get(ns+"lineRule")=="auto"
                        assert list(props).index(node)<list(props).index(props.find(ns+"jc"))
                    else:
                        assert node is None or node.get(ns+"line") is None
                else:
                    assert props.get("marL")=="228600" and props.get("marR")=="304800"
                    node=props.find(ns+"lnSpc")
                    assert props.find(ns+"spcBef")[0].get("val")=="600"
                    assert props.find(ns+"spcAft")[0].get("val")=="1200"
                    assert list(props).index(props.find(ns+"spcBef")) < list(props).index(props.find(ns+"spcAft"))
                    if coefficient:
                        assert props[0] is node and node[0].get("val")==str(coefficient*1000)
                    else:
                        assert node is None
        for key in ("spaceBefore","spaceAfter","indentLeft","indentRight"):
            current=office(binary,"read",dest)
            change=dict(part=1,id=current["blocks"][0]["id"],before=text,text=text)
            raw=dest.read_bytes()
            for bad in ("-1","73","3.5","01",12):
                try:
                    office(binary,"update",dest,request=dict(revision=current["revision"],edits=[{**change,key:bad}]))
                except RuntimeError:
                    assert dest.read_bytes()==raw
                else:
                    raise AssertionError(bad)
            args=dict(revision=current["revision"],edits=[{**change,key:"inherit"}])
            assert office(binary,"update",dest,request=args)["saved"]
            block=office(binary,"read",dest)["blocks"][0]
            assert block[key]=="inherit"
            if key=="indentLeft":
                assert block["indentRight"]=="24"
            if key=="spaceBefore":
                assert block["spaceAfter"]=="12"
        print(kind,"左右縮排、段前、段後、四種行距、繼承、預覽、保留對齊與粗體通過",flush=True)
