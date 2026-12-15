"""驗證正文排序的草稿、格式、局部範圍與版本保護。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
import json
import sys
import subprocess
import xml.etree.ElementTree as ET
from office_slide_shapes_smoke import office

binary = sys.argv[1]


def parts(path):
    with ZipFile(path) as archive:
        data = {k: archive.read(k) for k in archive.namelist()}
    root = ET.fromstring(data.pop("word/document.xml"))
    return data, [ET.tostring(p) for p in root.findall("./{*}body/{*}p")]


def texts(reply):
    return [row["text"] for row in reply["blocks"]]


with TemporaryDirectory() as tmp:
    source = Path(tmp) / "例子.docx"
    target = Path(tmp) / "排序.docx"
    initial = ["保留標題","項目2","項目10","項目０２","項目1","保留結尾"]
    office(binary, "save", "docx", source, request=dict(append=initial[1:],
           edits=[dict(id="body/1",part=1,before="",text=initial[0])]))
    rev = office(binary, "read", source)["revision"]
    office(binary, "update", source, request=dict(revision=rev,
           edits=[dict(id="body/2",part=1,before=initial[1],text=initial[1],alignment="center")]))
    original = source.read_bytes()
    source_parts, source_rows = parts(source)
    revision = office(binary, "read", source)["revision"]
    request = dict(revision=revision,paragraph_sort=dict(start=2,count=4))
    args = dict(path=str(source),request=json.dumps(request))
    calls = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),
             dict(id=2,method="tools/call",params=dict(name="office_read",arguments=args))]
    payload = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in calls)
    out = subprocess.check_output([binary,"--mcp","--allow","office_read"],input=payload,text=True,timeout=60)
    response = json.loads(out.splitlines()[-1])["result"]
    assert not response["isError"], response
    order = [0,4,1,3,2,5]
    assert texts(response["structuredContent"]) == [initial[i] for i in order], response
    office(binary,"save",source,target,request=request)
    assert parts(target) == (source_parts,[source_rows[i] for i in order])
    for bad in [dict(paragraph_sort=dict(start=1,count=1),revision=revision),
                dict(paragraph_sort=dict(start=5,count=3),revision=revision),
                dict(paragraph_sort=dict(start=1,count=3)),dict(request,revision=rev)]:
        try:
            office(binary,"update",source,request=bad)
        except RuntimeError:
            continue
        raise AssertionError(bad)
    assert source.read_bytes()==original
    request["paragraph_sort"]["descending"]=True
    office(binary,"update",source,request=request)
    assert texts(office(binary,"read",source))==[initial[i] for i in [0,2,1,3,4,5]]
    print("DOCX 自然排序、穩定等值順序、格式與範圍保留、版本拒絕及 MCP 預覽通過")
