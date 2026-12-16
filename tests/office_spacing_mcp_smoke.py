"""在具備 LibreOffice 的 Linux 測試帳號中，經 MCP 建立、修改及讀回縮排、行距與段距。"""
import json
from zipfile import ZipFile
import xml.etree.ElementTree as ET
import subprocess
import sys
from tempfile import TemporaryDirectory


def call(name, path, request, **fields):
    params = dict(name=name, arguments=dict(path=path, request=json.dumps(request), **fields))
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),dict(id=2, method="tools/call", params=params)]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in calls)
    out = subprocess.check_output([sys.argv[1], "--mcp", "--allow", name], text=True,input=data,timeout=55)
    reply = json.loads(out.splitlines()[-1])["result"]
    assert not reply["isError"],reply
    return reply["structuredContent"]


with TemporaryDirectory() as root:
    for kind, block_id in [("docx","body/1"),("pptx","slide/1/1/1")]:
        path = root+"/test."+kind
        edit = dict(part=1,id=block_id,before="",text="段落",indentFirst="12",indentLeft="0",indentRight="18",lineSpacing="1.15",spaceBefore="0",spaceAfter="12")
        flags = dict(keepNext="on",keepLines="off",pageBreakBefore="on",widowControl="off")
        if kind=="docx":
            edit.update(flags)
        assert call("office_save",kind,dict(edits=[edit]),output=path)["saved"]
        current = call("office_read",path,{})
        block = current["blocks"][0]
        assert block["lineSpacing"]=="1.15" and block["spaceBefore"]=="0" and block["spaceAfter"]=="12"
        assert block["indentFirst"]=="12" and block["indentLeft"]=="0" and block["indentRight"]=="18"
        if kind=="docx":
            assert all(block[k]==v for k,v in flags.items())
            with ZipFile(path) as doc:
                props=ET.fromstring(doc.read("word/document.xml")).find(".//{*}body/{*}p/{*}pPr")
                order=[node.tag.split("}")[-1] for node in props]
                indices=[order.index(k) for k in [*flags,"spacing","ind"]]
                assert indices==sorted(indices),order
        else:
            assert not flags.keys() & block.keys()
        change = dict(part=1,id=block["id"],before=block["text"],text=block["text"],indentFirst="-7",indentLeft="7",indentRight="inherit",spaceBefore="7",spaceAfter="inherit")
        if kind=="docx":
            change.update(keepNext="off",keepLines="on")
        assert call("office_update",path,dict(revision=current["revision"],edits=[change]))["saved"]
        block = call("office_read",path,{})["blocks"][0]
        assert block["lineSpacing"]=="1.15" and block["spaceBefore"]=="7" and block["spaceAfter"]=="inherit"
        assert block["indentLeft"]=="7" and block["indentRight"]=="inherit"
        assert block["indentFirst"]=="-7"
        current=call("office_read",path,{})
        reset=dict(part=1,id=block["id"],before=block["text"],text=block["text"],indentFirst="inherit")
        assert call("office_update",path,dict(revision=current["revision"],edits=[reset]))["saved"]
        final=call("office_read",path,{})["blocks"][0]
        assert final["indentFirst"]=="inherit" and final["indentLeft"]=="7"
        if kind=="docx":
            assert final["keepNext"]=="off" and final["keepLines"]=="on"
            assert final["pageBreakBefore"]=="on" and final["widowControl"]=="off"
            reset.pop("indentFirst")
            reset.update({key:"inherit" for key in flags})
            revision=call("office_read",path,{})["revision"]
            assert call("office_update",path,dict(revision=revision,edits=[reset]))["saved"]
            final=call("office_read",path,{})["blocks"][0]
            assert all(final[k]=="inherit" for k in flags)
            with ZipFile(path) as doc:
                props=ET.fromstring(doc.read("word/document.xml")).find(".//{*}body/{*}p/{*}pPr")
                assert all(props.find("{*}"+key) is None for key in flags)
            print("DOCX 分頁屬性順序、開關與繼承通過",flush=True)
        print(kind,"MCP 另存、修改及讀回縮排、行距與段距通過",flush=True)
