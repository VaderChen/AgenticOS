"""核對原始來源、四向同距判定、相對公式及 MCP 寫回。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp


def check(path):
    command("save", "-", path)
    rev = command("read", path)["revision"]
    original = path.read_bytes()
    for direction in ("down", "up", "right", "left"):
        vertical = direction in ("down", "up")
        forward = direction in ("down", "right")
        fill = dict(sheet=0, row=1, column=1, bottom=7 if vertical else 3,
                    right=3 if vertical else 7, direction=direction, nearest=True)
        edits = [dict(sheet=0, row=i if vertical else 1, column=1 if vertical else i, input=v)
                 for i, v in [(2, "北"), (6, "南")]]
        edits.append(dict(sheet=0, row=4 if vertical else 2, column=2 if vertical else 4, input="0"))
        req = dict(revision=rev, edits=edits, fill=fill)
        result = command("read", path, **req)
        assert len(result["filled"]["changes"]) == 11
        for lane in range(3):
            cells = [result["cells"][i if vertical else lane][lane if vertical else i]["input"].lstrip("'")
                     for i in range(7)]
            expected = [["北"]*3 + ["北" if forward else "南"] + ["南"]*3, ["0"]*7, [""]*7]
            assert cells == expected[lane], (direction, lane, cells)
    for extra in [dict(trend=True), dict(series=True), dict(blanks_only=True), dict(interpolate=True),
                  dict(cycle=2), dict(right=1), dict(right=2049)]:
        command("update", path, **dict(req, fill=dict(fill, **extra)), fail=True)
    req = dict(revision=rev, fill=dict(sheet=0, row=1, column=1, bottom=6, right=1,
               direction="down", nearest=True),
               edits=[dict(sheet=0, row=2, column=1, input="=B2+$C$1"),
                      dict(sheet=0, row=5, column=1, input='=""')])
    preview = mcp("spreadsheet_read", path, req)
    assert path.read_bytes() == original
    assert mcp("spreadsheet_update", path, req)["saved"]
    for result in [preview, command("read", path)]:
        assert [row[0]["input"] for row in result["cells"][:6]] == [
            "=B1+$C$1", "=B2+$C$1", "=B3+$C$1", '=""', '=""', '=""']
    command("update", path, **req, fail=True)
    print("就近填滿四方向、同距、空欄、公式、MCP 預覽、寫回與版本衝突通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder) / "nearest.xlsx")
