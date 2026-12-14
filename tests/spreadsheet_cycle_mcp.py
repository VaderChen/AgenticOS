"""核對四向循環填滿與 MCP 預覽、寫入及重新開啟後的公式。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from spreadsheet_paste_smoke import command


def mcp(name, path, request):
    args = dict(path=str(path), request=json.dumps(request))
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),
             dict(id=2, method="tools/call", params=dict(name=name, arguments=args))]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
    out = subprocess.check_output([sys.argv[1], "--mcp", "--allow", name],
                                  input=wire, text=True, timeout=30)
    result = json.loads(out.splitlines()[-1])["result"]
    assert not result["isError"], result
    return result["structuredContent"]


def check(path):
    command("save", "-", path)
    original = path.read_bytes()
    revision = command("read", path)["revision"]
    for direction, (dr, dc) in dict(down=(1, 0), up=(-1, 0), left=(0, -1), right=(0, 1)).items():
        r, c = 1 + 6 * (dr < 0), 1 + 6 * (dc < 0)
        fill = dict(sheet=0, row=1, column=1, bottom=7 if dr else 2, right=7 if dc else 2,
                    direction=direction, cycle=3)
        edits = [dict(sheet=0, row=r+dr*i+abs(dc)*j, column=c+dc*i+abs(dr)*j, input=value)
                 for j, seed in enumerate([["早", "晚", "休"], ["10", "", "0"]])
                 for i, value in enumerate(seed + ["原值"]*4)]
        req = dict(revision=revision, fill=fill, edits=edits)
        result = command("read", path, **req)
        assert len(result["filled"]["changes"]) == 8
        for j, expected in enumerate([["早", "晚", "休"], ["10", "", "0"]]):
            values = [result["cells"][r-1+dr*i+abs(dc)*j][c-1+dc*i+abs(dr)*j]["input"].lstrip("'")
                      for i in range(7)]
            assert values == (expected*3)[:7], (direction, values)
    for bad in [dict(cycle=1), dict(cycle=0), dict(cycle=7), dict(series=True), dict(blanks_only=True)]:
        command("update", path, revision=revision, fill=dict(fill, **bad), edits=edits, fail=True)
    assert path.read_bytes() == original

    edits = [dict(sheet=0, row=i, column=1, input=value)
             for i, value in enumerate(["10", "=A1+$B$1", "20"], 1)]
    fill = dict(sheet=0, row=1, column=1, bottom=8, right=1, direction="down", cycle=3)
    req = dict(revision=revision, fill=fill, edits=edits)
    preview = mcp("spreadsheet_read", path, req)
    assert preview["cells"][7][0]["input"] == "=A7+$B$1"
    assert path.read_bytes() == original
    assert mcp("spreadsheet_update", path, req)["saved"]
    saved = command("read", path)
    assert [row[0]["input"] for row in saved["cells"][:8]] == [
        "10", "=A1+$B$1", "20", "10", "=A4+$B$1", "20", "10", "=A7+$B$1"]
    before = path.read_bytes()
    command("update", path, **req, fail=True)
    assert path.read_bytes() == before
    print("四向循環、多列、空格、部分週期、MCP 預覽與公式存檔、過期版本拒寫通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder) / "輪班.xlsx")
