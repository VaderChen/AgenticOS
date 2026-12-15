"""驗證全距、含端點四分位距及離群界線的選區統計和跨表公式。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp

with TemporaryDirectory() as folder:
    path = Path(folder) / "統計.xlsx"
    inputs = ["-20", "=11*5", "0", "'007", "TRUE"]
    edits = [dict(sheet=1, row=i, column=1, input=v) for i, v in enumerate(inputs, 1)]
    command("save", "-", path, sheet_ops=[dict(op="add", name="Q'1")], edits=edits)
    original = path.read_bytes()
    area = dict(sheet=1, row=1, column=1, bottom=6, right=1)
    result = mcp("spreadsheet_read", path, dict(summary_range=area))
    expected = dict(range=75, iqr=37.5, lower_fence=-66.25, upper_fence=83.75)
    assert result["spread"] == expected, result
    formulas = [result["formulas"][key] for key in expected]
    assert all("'Q''1'!$A$1:$A$6" in f for f in formulas)
    preview = command("read", path, revision=result["revision"], edits=[
        dict(sheet=0, row=i, column=1, input=f) for i, f in enumerate(formulas, 1)])
    for row, value in zip(preview["cells"][:4], expected.values(), strict=True):
        assert float(row[0]["display"]) == value, row[0]
    for first, last, values in [(1,1,[0,0,-20,-20]), (4,6,[None]*4)]:
        data = command("read", path, summary_range=dict(area,row=first,bottom=last))
        assert data["spread"] == dict(zip(expected,values))
        assert all((k in data["formulas"]) == (first==1) for k in expected)
    assert path.read_bytes() == original
    print("CLI、MCP、跨表公式、單值與空選區通過")
