"""以正式 CLI 與 MCP 驗證等比數列、跨列填滿及原檔保護。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp


def check(path):
    command("save", "-", path)
    original = path.read_bytes()
    revision = command("read", path)["revision"]
    expected = [["0.1", "0.3", "0.9", "2.7", "8.1"],
                ["8", "-4", "2", "-1", "0.5"],
                ["-1", "0", "0", "0", "0"]]
    for direction, (dr, dc) in dict(down=(1, 0), up=(-1, 0), left=(0, -1), right=(0, 1)).items():
        r, c = 1 + 4 * (dr < 0), 1 + 4 * (dc < 0)
        fill = dict(sheet=0, row=1, column=1, bottom=5 if dr else 3, right=5 if dc else 3,
                    direction=direction, growth=True)
        edits = [dict(sheet=0, row=r+dr*i+abs(dc)*j, column=c+dc*i+abs(dr)*j, input=value)
                 for j, lane in enumerate(expected) for i, value in enumerate(lane[:2])]
        req = dict(revision=revision, fill=fill, edits=edits)
        preview = command("read", path, **req)
        assert len(preview["filled"]["changes"]) == 9
        for j, lane in enumerate(expected):
            values = [preview["cells"][r-1+dr*i+abs(dc)*j][c-1+dc*i+abs(dr)*j]["input"] for i in range(5)]
            assert values == lane, (direction, values)
    for pair in [("0","2"), ("3","1"), ("'2","4"), ("=2","4"), ("1","1000000000000"), ("1","")]:
        bad = edits[:-2] + [dict(cell, input=v) for cell, v in zip(edits[-2:], pair)]
        command("update", path, **dict(req, edits=bad), fail=True)
    for extra in [dict(series=True), dict(cycle=2), dict(blanks_only=True), dict(serial=True),
                  dict(date_step="month"), dict(right=2)]:
        command("update", path, **dict(req, fill=dict(fill, **extra)), fail=True)
    req["edits"].append(dict(sheet=0, row=4, column=1, input="=D1*3"))
    preview = mcp("spreadsheet_read", path, req)["cells"]
    assert preview[3][0]["display"] == "8.1", preview[3][0]
    assert path.read_bytes() == original
    assert mcp("spreadsheet_update", path, req)["saved"]
    saved = path.read_bytes()
    command("update", path, **req, fail=True)
    assert path.read_bytes() == saved
    cells = command("read", path)["cells"]
    assert [cell["input"] for cell in cells[0][:5]] == expected[0]
    assert cells[3][0]["display"] == "8.1"
    print("等比數列四向填滿、獨立公比、數值精度、預覽、儲存與失敗保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder) / "等比.xlsx")
