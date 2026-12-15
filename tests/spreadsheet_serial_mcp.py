"""核對四向文字編號、精確進位、錯誤原子性與 XLSX 儲存後的文字型別。"""
import sys
from pathlib import Path
from zipfile import ZipFile
from xml.etree import ElementTree as ET
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp


def check(path):
    command("save", "-", path)
    original = path.read_bytes()
    revision = command("read", path)["revision"]
    for direction, (dr, dc) in dict(down=(1,0), up=(-1,0), left=(0,-1), right=(0,1)).items():
        r, c = 1 + 3*(dr < 0), 1 + 3*(dc < 0)
        fill = dict(sheet=0, row=1, column=1, bottom=4 if dr else 2, right=4 if dc else 2,
                    direction=direction, serial=True)
        edits = [dict(sheet=0, row=r+abs(dc)*j, column=c+abs(dr)*j, input=value)
                 for j, value in enumerate(["北區2026-009號", "'099"])]
        result = command("read", path, revision=revision, fill=fill, edits=edits)
        assert len(result["filled"]["changes"]) == 6
        for j in range(2):
            values = [result["cells"][r-1+dr*i+abs(dc)*j][c-1+dc*i+abs(dr)*j]["input"].removeprefix("'")
                      for i in range(4)]
            assert values == [str(99+i).zfill(3) if j else f"北區2026-{9+i:03}號" for i in range(4)], values
    for bad in [dict(cycle=2),dict(series=True),dict(blanks_only=True)]:
        command("update", path, revision=revision, fill=dict(fill, **bad), edits=edits, fail=True)
    for source in ["", "123", "無編號", "=1+2", "'"+("9"*8191)]:
        command("update", path, revision=revision, fill=fill, edits=[edits[0],dict(edits[1],input=source)], fail=True)
    assert path.read_bytes() == original
    fill = dict(sheet=0,row=2,column=1,bottom=2,right=3,direction="down",serial=True)
    edits = [dict(sheet=0,row=1,column=i,input=s) for i,s in enumerate(
        ["'"+"9"*45, "'=A9", "文件🚀-099版"],1)]
    req = dict(fill=fill, edits=edits, revision=revision)
    expected = ["1"+"0"*45, "=A10", "文件🚀-100版"]
    def verify(result):
        row = result["cells"][1][:3]
        assert [v["input"].removeprefix("'") for v in row] == expected, row
        assert row[1]["formula"] is False and row[1]["display"] == "=A10", row
    verify(command("read", path, **req))
    if "--cli" not in sys.argv:
        verify(mcp("spreadsheet_read", path, req))
        assert path.read_bytes() == original
        assert mcp("spreadsheet_update", path, req)["saved"]
    else:
        command("update",path,**req)
    verify(command("read",path))
    with ZipFile(path) as archive:
        xml = ET.fromstring(archive.read("xl/worksheets/sheet1.xml"))
        for ref in ["A2","B2","C2"]:
            cell = xml.find(f".//{{*}}c[@r='{ref}']")
            assert cell.get("t") in ("s","inlineStr") and cell.find("{*}f") is None
    saved = path.read_bytes()
    command("update",path,**req,fail=True)
    assert path.read_bytes() == saved
    print("編號四向填滿、多列、進位、公式形文字、存檔重開與失敗保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder) / "編號.xlsx")
