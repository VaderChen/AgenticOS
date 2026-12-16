"""以 CLI、MCP 驗證 XLSX 凍結首列、首欄、跨頁標題與原件保留。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from xml.etree import ElementTree as ET
from spreadsheet_cycle_mcp import command, mcp


def parts(path):
    with ZipFile(path) as archive:
        return {name: archive.read(name) for name in archive.namelist()}


with TemporaryDirectory() as folder:
    book = Path(folder) / "營收.xlsx"
    freeze = dict(op="freeze", sheet=0, rows=2, columns=2)
    edits = [dict(sheet=0,row=r,column=c,input=text) for r,c,text in
             [(1,1,"表頭"),(2,13,"第二列"),(29,2,"第二欄"),(29,13,"=4*5")]]
    command("save","-",book,sheet_ops=[dict(op="add",name="分頁")],edits=edits)
    original = parts(book)
    revision = command("read",book)["revision"]
    op = dict(sheet_ops=[freeze],revision=revision)
    for invalid in [dict(rows=-1),dict(columns=16384),dict(sheet=7)]:
        command("update",book,fail=True,revision=revision,sheet_ops=[{**freeze,**invalid}])
    result = mcp("spreadsheet_read", book, dict(row=29,column=13,**op))
    meta = result["frozen"]
    assert meta["rows"] == meta["top"] == meta["columns"] == meta["left"] == 2, meta
    assert [meta["headers"][r][c] for r,c in [(0,0),(1,2),(2,1)]] == ["表頭","第二列","第二欄"]
    assert result["cells"][0][0]["display"] == "20"
    assert parts(book) == original
    assert mcp("spreadsheet_update", book, op)["saved"]
    changed = parts(book)
    diff = [name for name in original if original[name] != changed[name]]
    assert len(diff)==1 and diff[0].startswith("xl/worksheets/"),diff
    pane = ET.fromstring(changed[diff[0]]).find(".//{*}pane")
    assert pane.get("topLeftCell")=="C3" and pane.get("state")=="frozen"
    assert command("read",book,sheet=1)["frozen"]["rows"]==0
    command("update",book,fail=True,**op)
    for rows,columns in [(1,0),(0,1),(0,0)]:
        rev = command("read",book)["revision"]
        command("update",book,revision=rev,sheet_ops=[dict(freeze,rows=rows,columns=columns)])
        reply = command("read",book)["frozen"]
        assert (reply["rows"],reply["columns"]) == (rows,columns)
    assert ET.fromstring(parts(book)[diff[0]]).find(".//{*}pane") is None
    new = Path(folder) / "新表.xlsx"
    command("save","-",new,sheet_ops=[dict(op="add",name="第二頁"),dict(freeze,sheet=1),
            dict(op="rename",sheet=1,name="銷售")])
    assert command("read",new,sheet=1)["frozen"]["columns"]==2
    print("凍結窗格、跨頁欄列、MCP 預覽與更新、取消凍結、多表混合操作及原件保留通過")
