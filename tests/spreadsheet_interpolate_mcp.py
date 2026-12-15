"""線性內插的四向選取、非數值邊界、預覽、儲存與版本保護。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp


def check(path):
    command("save", "-", path)
    revision = command("read", path)["revision"]
    original = path.read_bytes()
    lanes = [
        ["", "-0.3", "", "0.1", "", "0.4", ""],
        ["1", "", "", "2", "", "", "1"],
        ["8", "", "=1+1", "", "4", "", "0"],
        ["1", "", "'2", "", "3", "", "註記"],
    ]
    expected = [
        ["", "-0.3", "-0.1", "0.1", "0.25", "0.4", ""],
        ["1", "1.33333333333333", "1.66666666666667", "2", "1.66666666666667", "1.33333333333333", "1"],
        ["8", "", "=1+1", "", "4", "2", "0"],
        ["1", "", "2", "", "3", "", "註記"],
    ]
    for direction, vertical in [("down", True), ("up", True), ("left", False), ("right", False)]:
        fill = dict(sheet=0, row=1, column=1, bottom=7 if vertical else 4,
                    right=4 if vertical else 7, direction=direction, interpolate=True)
        edits = [dict(sheet=0, row=1+(i if vertical else j), column=1+(j if vertical else i), input=v)
                 for j, lane in enumerate(lanes) for i, v in enumerate(lane) if v]
        req = dict(revision=revision, fill=fill, edits=edits)
        result = command("read", path, **req)
        assert len(result["filled"]["changes"]) == 7
        for j, lane in enumerate(expected):
            values = [result["cells"][i if vertical else j][j if vertical else i]["input"] for i in range(7)]
            assert values == lane, (direction, values)
    for extra in [dict(series=True), dict(growth=True), dict(blanks_only=True), dict(date_step="month"),
                  dict(serial=True), dict(cycle=2), dict(right=2), dict(bottom=2049)]:
        command("update", path, **dict(req, fill=dict(fill, **extra)), fail=True)
    req["edits"].append(dict(sheet=0, row=5, column=1, input="=E1*4"))
    assert mcp("spreadsheet_read", path, req)["cells"][4][0]["display"] == "1"
    assert original == path.read_bytes()
    assert mcp("spreadsheet_update", path, req)["saved"]
    saved = path.read_bytes()
    command("update", path, **req, fail=True)
    assert path.read_bytes() == saved
    cells = command("read", path)["cells"]
    assert cells[4][0]["display"] == "1"
    assert [c["input"] for c in cells[0][:7]] == expected[0]
    print("線性內插四向填滿、分段、公式、MCP 預覽、寫入與版本保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder) / "內插.xlsx")
