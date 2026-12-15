"""核對試算表文字整理的型別、預覽、更新及版本防護。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile
from xml.etree import ElementTree as ET

from spreadsheet_paste_smoke import command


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
    print("四種文字整理、型別保留、版本防護與 MCP 預覽及更新通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(folder))
