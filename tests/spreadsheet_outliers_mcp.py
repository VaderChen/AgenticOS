"""離群值的邊界、資料型別、跨表公式和稀疏範圍。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp

with TemporaryDirectory() as folder:
    path = Path(folder) / "測量.xlsx"
    inputs = ["=-10","0","3","3","4","5","5","8","10","'100","TRUE"]
    edits = [dict(sheet=1,row=i//2+1,column=i%2+1,input=x) for i,x in enumerate(inputs)]
    command("save","-",path,sheet_ops=[dict(op="add",name="Q'1")],edits=edits)
    original = path.read_bytes()
    area = dict(sheet=1,row=1,column=1,bottom=6,right=2)
    result = mcp("spreadsheet_read",path,dict(summary_range=area))
    assert result["outliers"] == dict(below=1,above=1,truncated=False,cells=[
        dict(address="A1",value=-10),dict(address="A5",value=10)]),result
    formulas = [dict(sheet=0,row=1,column=i,input=result["formulas"][key])
                for i,key in enumerate(["below","above"],1)]
    for value, expected in [("10",["1","1"]),("5",["1","0"])]:
        preview = command("read",path,revision=result["revision"],edits=formulas+[
            dict(sheet=1,row=5,column=1,input=value)])
        assert [x["display"] for x in preview["cells"][0][:2]] == expected
    empty = command("read",path,summary_range=dict(area,row=6))
    assert empty["outliers"] is None and "above" not in empty["formulas"]
    many = [dict(sheet=1,row=i+1,column=3,input="1" if i<35 else "0") for i in range(160)]
    data = command("read",path,revision=result["revision"],edits=many,
                   summary_range=dict(area,column=3,right=3,bottom=1048576))["outliers"]
    assert data["above"]==35 and data["below"]==0 and data["truncated"]
    assert len(data["cells"])==32 and data["cells"][-1]["address"]=="C32"
    assert path.read_bytes()==original
    print("離群值統計、跨表重算、空選區、整欄與截斷通過")
