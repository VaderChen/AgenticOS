"""用真正的 XLSX 與本機 MCP 驗證運算、平鋪、預覽、檔案保護和重新計算。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp


def deferred(name, **params):
    wire = [
        dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(method="tools/call", id=2, params=dict(name="agenticos.call",
             arguments=dict(name=name, arguments=params))),
    ]
    out = subprocess.check_output([sys.argv[1], "--mcp", "--allow", name, "--defer-tools"],
        input="".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in wire),
        text=True, timeout=30)
    reply = json.loads(out.splitlines()[-1])["result"]
    assert not reply["isError"], reply
    return reply["structuredContent"]


def check(path):
    def cell(r, c, value):
        return dict(sheet=0, row=r, column=c, input=value)

    command("save", "-", path, edits=[
        cell(1, 1, "120"), cell(1, 2, "60"), cell(2, 1, "=B1+20"), cell(2, 2, "40"),
        cell(3, 1, "=SUM(A1:B2)"), cell(4, 1, "'00123"), cell(4, 2, "FALSE"),
        cell(5, 1, "0.1"), cell(5, 2, "0.3"), cell(6, 1, '="not a number"'),
        cell(7, 1, "1"), cell(7, 2, "=10/A7"),
    ])
    original = path.read_bytes()
    rev = command("read", path)["revision"]
    base = dict(sheet=0, row=1, column=1, bottom=2, right=2, tsv="1.05", operation="multiply")

    def preview(**kw):
        return command("read", path, revision=rev, paste=dict(base, **kw))

    for op, expected in [
        ("add", ["123", "63", "86", "43"]),
        ("subtract", ["117", "57", "74", "37"]),
        ("multiply", ["360", "180", "600", "120"]),
        ("divide", ["40", "20", "13.33333333", "13.33333333"]),
    ]:
        result = preview(operation=op, tsv="3")
        assert len(result["pasted"]["changes"]) == 4
        cells = result["cells"]
        assert cells[1][0]["formula"] and "B1+20" in cells[1][0]["input"]
        for c, value in zip([v for row in cells[:2] for v in row[:2]], expected):
            assert abs(float(c["display"]) - float(value)) < 1e-5, c
    # 只修改三格，對調之後的空格不能覆蓋舊值。後續公式會因 B1 改變而重算。
    patch = preview(operation="add", tsv="1\t2\n\t4", transpose=True, skip_blanks=True)
    assert len(patch["pasted"]["changes"]) == 3
    assert [c["display"] for row in patch["cells"][:2] for c in row[:2]] == ["121", "60", "82", "44"]
    assert preview(row=5, bottom=5, tsv="0.2", operation="add")["cells"][4][0]["input"] == "0.3"
    assert preview(row=5, bottom=5, tsv="0.1", operation="divide")["cells"][4][1]["input"] == "3"
    assert preview(tsv="\t", skip_blanks=True)["pasted"]["changes"] == []
    assert len(preview(row=10, bottom=1033, tsv="2")["pasted"]["changes"]) == 2048
    assert preview(row=10, bottom=10, tsv="2", operation="subtract")["cells"][9][0]["input"] == "-2"
    assert preview(row=10, bottom=10, tsv="0.0333333333333333", operation="add",
                   values_only=True)["pasted"]["changes"][0]["after"] == "0.0333333333333333"
    # 重複的每個區塊依原來的公式座標位移。只換位置，不交換絕對欄列參照。
    origin = dict(sheet=0, row=1, column=1, text=[1])
    area = dict(sheet=0, row=8, column=3, bottom=11, right=4, tsv="=B1+$A$1\t00123",
                origin=origin, transpose=True)
    tiled = command("read", path, revision=rev, paste=area)["cells"]
    assert [tiled[i][j]["input"] for i in (7, 9) for j in (2, 3)] == [
        "=D8+$A$1", "=E8+$A$1", "=D10+$A$1", "=E10+$A$1"]
    assert all(tiled[i][j]["display"] == "00123" for i in (8, 10) for j in (2, 3))
    # 原範圍 2×2。驗證最後一格出錯時也不會寫入前面三格。
    for kw in [dict(tsv="1\t2\n3\t0", operation="divide"), dict(tsv="1\t2\n3\tx"),
               dict(tsv="=3"), dict(tsv="00003"), dict(tsv="0", operation="divide"),
               dict(row=4, bottom=4), dict(row=6, bottom=6), dict(tsv="1\t2\t3"),
               dict(row=7, bottom=7, operation="subtract", tsv="1"),
               dict(bottom=3, tsv="2\n3"), dict(right=None), dict(bottom=0),
               dict(bottom=1048576, right=16384), dict(right=16385), dict(operation="unknown"),
               dict(tsv="3", origin=dict(origin, text=[0])),
               dict(tsv="x"*8000, bottom=512, operation=None)]:
        command("update", path, revision=rev, fail=True, paste=dict(base, **kw))
        assert path.read_bytes() == original
    request = dict(revision=rev, paste=base)
    result = mcp("spreadsheet_read", path, request)
    formula = result["pasted"]["changes"][2]
    assert formula["operand"] == "1.05" and formula["before_value"] == 80
    assert abs(formula["after_value"] - 87.15) < 1e-9
    params = dict(path=str(path), request=json.dumps(request))
    second = deferred("spreadsheet_read", **params)
    assert second["pasted"] == result["pasted"]
    copy = path.with_name("副本.xlsx")
    assert deferred("spreadsheet_save", output=str(copy), **params)["saved"]
    assert command("read", copy)["cells"][2][0]["display"] == "318.15"
    assert path.read_bytes() == original
    assert mcp("spreadsheet_update", path, request)["saved"]
    after = command("read", path)
    for out in (result, after):
        assert [c["display"] for row in out["cells"][:2] for c in row[:2]] == ["126", "63", "87.15", "42"]
        assert out["cells"][2][0]["display"] == "318.15"
        assert out["cells"][1][0]["formula"]
    updated = path.read_bytes()
    command("update", path, fail=True, **request)
    assert updated == path.read_bytes() and updated != original
    for query in ("試算表選擇性貼上", "Excel paste special", "形式を選択して貼り付け", "선택하여 붙여넣기"):
        result = subprocess.check_output([sys.argv[1], "--find-tools", query, "--json", "--limit", "3"],
                                         text=True, timeout=15)
        names = [row["tool"]["name"] for row in json.loads(result)["matches"]]
        assert "spreadsheet_update" in names, (query, names)
    print("四則運算、十進位、轉置與平鋪、文字型別、公式位移與重算、整批退回、MCP 預覽及版本保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder) / "選擇性貼上.xlsx")
