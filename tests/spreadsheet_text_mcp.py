"""核對試算表文字整理的型別、預覽、更新及版本防護。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile
from xml.etree import ElementTree as ET

from spreadsheet_paste_smoke import command
from spreadsheet_cycle_mcp import mcp


def check(folder):
    path = folder / "匯入資料.xlsx"
    values = ["'  a  b　", "'  0012 ", "'  =1+2 ", "42", "=A4+1", "TRUE", "'  ", "'Straße"]
    edits = [dict(sheet=0, row=i, column=1, input=v) for i,v in enumerate(values, 1)]
    command("save", "-", path, edits=edits)
    rev = command("read", path)["revision"]
    area = dict(sheet=0, row=1, column=1, bottom=9, right=1)

    def preview(mode):
        reply = command("read", path, revision=rev, text_transform=dict(area, mode=mode))
        return {c["row"]:c["after"] for c in reply["transformed"]["changes"]}

    assert preview("upper") == {1:"'  A  B　", 8:"'STRASSE"}
    assert preview("lower") == {8:"'straße"}
    assert preview("trim") == {1:"'a  b", 2:"'0012", 3:"'=1+2", 7:""}
    request = dict(revision=rev, text_transform=dict(area, mode="compact"))
    command("read", path, fail=True, text_transform=request["text_transform"])
    command("read", path, fail=True, **request, fill=dict(area, direction="down"))
    command("read", path, fail=True, revision=rev, text_transform=dict(area, bottom=2049, mode="upper"))
    assert command("read", path)["revision"] == rev
    args = dict(path=str(path), request=json.dumps(request))
    tools = ["spreadsheet_read","spreadsheet_update"]
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized")]
    for i,name in enumerate(tools, 2):
        calls.append(dict(id=i, method="tools/call", params=dict(name=name, arguments=args)))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in calls)
    raw = subprocess.check_output([sys.argv[1],"--mcp","--allow",",".join(tools)], text=True, input=data, timeout=60)
    results = {r["id"]:r["result"] for r in map(json.loads, raw.splitlines())}
    assert not results[2]["isError"] and not results[3]["isError"], results
    changes = results[2]["structuredContent"]["transformed"]["changes"]
    assert {c["row"]:c["after"] for c in changes} == {1:"'a b",2:"'0012",3:"'=1+2",7:""}
    assert results[3]["structuredContent"]["saved"]
    cells = [row[0] for row in command("read", path)["cells"][:8]]
    assert [c["input"].lstrip("'") for c in cells] == ["a b","0012","=1+2","42","=A4+1","TRUE","","Straße"], cells
    assert cells[1]["display"] == "0012" and cells[2]["display"] == "=1+2"
    assert cells[4]["formula"] and cells[4]["display"] == "43"
    with ZipFile(path) as archive:
        root = ET.fromstring(archive.read("xl/worksheets/sheet1.xml"))
        for address in ("A2", "A3"):
            node = root.find(f".//{{*}}c[@r='{address}']")
            assert node.get("t") in ("s","inlineStr") and node.find("{*}f") is None
    command("read", path, fail=True, **request)
    path = folder / "數值轉換.xlsx"
    values = ["'42", "'  +12.50　", "'-0.25", "'0", "'0012", "'1234567890123456",
              "'1,200", "'1e4", "'=1+2", "'2026-12-16", "5", "=SUM(A1:A11)", "'1.2.3"]
    command("save", "-", path, edits=[dict(sheet=0,row=i,column=1,input=v)
                                      for i,v in enumerate(values,1)])
    rev = command("read", path)["revision"]
    area["bottom"] = len(values)
    assert preview("number") == {1:"42",2:"12.5",3:"-0.25",4:"0"}
    assert command("read", path)["revision"] == rev
    numeric = dict(revision=rev, text_transform=dict(area, mode="number"))
    assert mcp("spreadsheet_update", path, numeric)["saved"]
    reopened = command("read", path)["cells"]
    assert reopened[11][0]["display"] == "59.25", reopened[11][0]
    assert reopened[0][0]["input"] == "42", reopened[0][0]
    assert reopened[4][0]["display"] == "0012"
    with ZipFile(path) as archive:
        root = ET.fromstring(archive.read("xl/worksheets/sheet1.xml"))
        for i in range(1, 11):
            node = root.find(f".//{{*}}c[@r='A{i}']")
            assert node.get("t", "n") in (("n",) if i <= 4 else ("s","inlineStr")), i
    path = folder / "英數寬度.xlsx"
    values = ["'００１A", "'=１+２", "'中文。ｶ  Z", "23", "=A4+1"]
    command("save", "-", path, edits=[dict(sheet=0,row=i,column=1,input=v)
                                      for i,v in enumerate(values,1)])
    for mode, expected in [("halfwidth", ["001A","=1+2","中文。ｶ  Z"]),
                           ("fullwidth", ["００１Ａ","=１+２","中文。ｶ  Ｚ"])]:
        rev = command("read",path)["revision"]
        request = dict(revision=rev,text_transform=dict(area,mode=mode))
        assert mcp("spreadsheet_update",path,request)["saved"]
        cells = [row[0] for row in command("read",path)["cells"][:5]]
        assert [c["display"] for c in cells] == expected + ["23","24"], cells
        assert cells[4]["formula"] and not cells[1].get("formula")
    path = folder / "產品清單.xlsx"
    values = ["'jANE-dOE 42tH", "'\t=2+3", "'中文\nabc", "23", "=A4+1"]
    command("save", "-", path, edits=[dict(sheet=0,row=i,column=1,input=v)
                                      for i,v in enumerate(values,1)])
    for mode, expected in [("clean", ["jANE-dOE 42tH","=2+3","中文abc"]),
                           ("proper", ["Jane-Doe 42Th","=2+3","中文abc"])]:
        rev = command("read",path)["revision"]
        request = dict(revision=rev,text_transform=dict(area,mode=mode))
        assert mcp("spreadsheet_read",path,request)["transformed"]["changes"]
        assert command("read",path)["revision"] == rev
        assert mcp("spreadsheet_update",path,request)["saved"]
        cells = [row[0] for row in command("read",path)["cells"][:5]]
        assert [c["display"] for c in cells] == expected + ["23","24"], cells
        assert cells[4]["formula"] and not cells[1].get("formula")
    print("九種文字整理、加總、型別保留、版本防護與 MCP 預覽及更新通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(folder))
