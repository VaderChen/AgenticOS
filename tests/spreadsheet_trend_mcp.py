"""核對趨勢填滿依所有資料擬合，保留原值、公式與邊界。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp

with TemporaryDirectory() as folder:
    path = Path(folder) / "趨勢.xlsx"
    command("save", "-", path)
    original = path.read_bytes()
    revision = command("read", path)["revision"]
    lanes = [["1","5","3","","","=9","4",""], ["","0.1","","0.3","","'9","2",""]]
    expected = [["1","5","3","5","6","=9","4",""],["0","0.1","0.2","0.3","0.4","9","2",""]]
    for direction in ("left","right","up","down"):
        vertical = direction in ("up","down")
        fill = dict(sheet=0,row=1,column=1,bottom=8 if vertical else 2,
                    right=2 if vertical else 8,direction=direction,trend=True)
        edits = [dict(sheet=0,row=1+(i if vertical else j),column=1+(j if vertical else i),input=v)
                 for j,lane in enumerate(lanes) for i,v in enumerate(lane) if v]
        req = dict(revision=revision,fill=fill,edits=edits)
        result = command("read",path,**req)
        assert len(result["filled"]["changes"]) == 5, result["filled"]
        for j,lane in enumerate(expected):
            actual = [result["cells"][i if vertical else j][j if vertical else i]["input"] for i in range(8)]
            assert actual == lane, (direction,actual)
    for extra in [dict(interpolate=True),dict(series=True),dict(bottom=2),dict(bottom=2049)]:
        command("update",path,**dict(req,fill=dict(fill,**extra)),fail=True)
    assert mcp("spreadsheet_read",path,req)["cells"][4][0]["input"]=="6"
    assert path.read_bytes()==original
    assert mcp("spreadsheet_update",path,req)["saved"]
    command("update",path,**req,fail=True)
    assert command("read",path)["cells"][4][0]["input"]=="6"
    print("四向線性趨勢、分段、預覽及版本保護通過")
