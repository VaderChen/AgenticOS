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
    # 使用非排序的原段落順序，核對反轉後每段的文字與格式。
    flipped = Path(tmp) / "反轉.docx"
    flipped.write_bytes(original)
    flip = dict(start=2, count=4, reverse=True)
    args.update(path=str(flipped),request=json.dumps(dict(revision=office(binary,"read",flipped)["revision"],paragraph_sort=flip)))
    for tool in ["office_read", "office_update"]:
        calls[-1]["params"]["name"] = tool
        wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in calls)
        out = subprocess.check_output([binary,"--mcp","--allow",tool],input=wire,text=True,timeout=60)
        result = json.loads(out.splitlines()[-1])["result"]
        assert not result["isError"], result
        if tool == "office_read":
            assert texts(result["structuredContent"]) == [initial[i] for i in (0,4,3,2,1,5)]
            assert flipped.read_bytes() == original
    assert parts(flipped) == (source_parts,[source_rows[i] for i in (0,4,3,2,1,5)])
    office(binary,"update",flipped,request=dict(revision=office(binary,"read",flipped)["revision"],paragraph_sort=flip))
    assert parts(flipped) == (source_parts, source_rows)
    calls[-1]["params"]["name"] = "office_read"
    args["path"] = str(source)
    print("正文局部反轉、MCP 預覽與儲存、二次反轉還原格式通過")
    for bad in [dict(paragraph_sort=dict(flip,descending=True),revision=revision),
                dict(paragraph_sort=dict(start=1,count=1),revision=revision),
                dict(paragraph_sort=dict(start=5,count=3),revision=revision),
                dict(paragraph_sort=dict(start=1,count=3)),dict(request,revision=rev)]:
        try:
            office(binary,"update",source,request=bad)
        except RuntimeError:
            continue
        raise AssertionError(bad)
    assert source.read_bytes()==original
    # 搬移的目的地是完成後的首段，包含重疊範圍。
    move = dict(revision=revision,paragraph_move=dict(start=2,count=2,to=3))
    args["request"] = json.dumps(move)
    payload = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in calls)
    out = subprocess.check_output([binary,"--mcp","--allow","office_read"],input=payload,text=True,timeout=60)
    result = json.loads(out.splitlines()[-1])["result"]
    assert texts(result["structuredContent"]) == [initial[i] for i in [0,3,1,2,4,5]], result
    moved = Path(tmp)/"搬移.docx"
    office(binary,"save",source,moved,request=move)
    assert parts(moved) == (source_parts,[source_rows[i] for i in [0,3,1,2,4,5]])
    saved = office(binary,"read",moved)
    office(binary,"update",moved,request=dict(revision=saved["revision"],paragraph_move=dict(start=3,count=2,to=2)))
    assert parts(moved) == (source_parts,source_rows)
    for bad in [dict(move,revision=rev),dict(move,paragraph_sort=request["paragraph_sort"]),
                dict(move,paragraph_move=dict(start=1,count=2,to=6)),
                dict(move,paragraph_move=dict(start=2,count=1,to=0))]:
        try:
            office(binary,"update",source,request=bad)
        except RuntimeError:
            continue
        raise AssertionError(bad)
    assert source.read_bytes()==original
    print("Word 段落重疊搬移、MCP 預覽、另存、移回與防止錯誤覆寫通過")
    request["paragraph_sort"]["descending"]=True
    office(binary,"update",source,request=request)
    assert texts(office(binary,"read",source))==[initial[i] for i in [0,2,1,3,4,5]]
    print("DOCX 自然排序、穩定等值順序、格式與範圍保留、版本拒絕及 MCP 預覽通過")
