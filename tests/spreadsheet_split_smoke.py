"""驗證 Excel 文字分欄的快照、目的地保護、另存及本機代理程式。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from spreadsheet_cycle_mcp import command, mcp
from spreadsheet_special_smoke import deferred


def rejected_update(path, request, allowed):
    args = dict(path=str(path), request=json.dumps(request))
    calls = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),
             dict(method="tools/call", id=2, params=dict(name="spreadsheet_update", arguments=args))]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **call))+"\n" for call in calls)
    out = subprocess.check_output([sys.argv[1], "--mcp", "--allow", allowed],
                                  input=wire, text=True, timeout=30)
    response = json.loads(out.splitlines()[-1])
    assert response["id"] == 2 and response["result"]["isError"], response


def check(folder):
    path, copy = folder / "匯入資料.xlsx", folder / "已分欄.xlsx"

    def cell(r, c, value):
        return dict(sheet=0, row=r, column=c, input=value)

    records = ['001,"鉛筆, 2B",=1+2', '002,"A""B",2026-01-01', '003,  本子  ', '004,,FALSE']
    command("save", "-", path, edits=[
        *[cell(i, 1, "'" + text) for i, text in enumerate(records, 2)],
        cell(6, 1, '="005,公式,007"'), cell(2, 6, "=LEN(B2)"), cell(7, 1, "'甲，，  乙  ，丙"),
        cell(8, 1, '\'不完整,"欄位'), cell(9, 1, "'006,\"跨\n列\",+12"), cell(10, 1, "=1/0"),
        cell(11, 1, "'1,2"), cell(2, 8, "舊資料"), cell(3, 8, '=IF(1=1,"","")'),
    ])
    original = path.read_bytes()
    rev = command("read", path)["revision"]
    base = dict(sheet=0, row=2, bottom=6, column=1, delimiter=",", trim=True)

    def read(**options):
        return command("read", path, revision=rev, split_text=dict(base, **options))

    def output(report):
        return [[c["display"] for c in row[1:4]] for row in report["cells"][1:6]]

    expected = [["001", "鉛筆, 2B", "=1+2"], ["002", 'A"B', "2026-01-01"],
                ["003", "本子", ""], ["004", "", "FALSE"], ["005", "公式", "007"]]
    preview = read()
    block = preview["split"]
    assert output(preview) == expected, output(preview)
    assert (block["row"], block["column"], block["bottom"], block["right"]) == (2, 2, 6, 4)
    assert len(block["changes"]) == 13 and not block["unchanged"]
    assert not preview["cells"][1][3]["formula"] and preview["cells"][1][5]["display"] == "3"
    quoted = command("read", path, revision=rev, edits=[cell(2, 1, """'001, "鉛筆, 2B" ,=1+2""")], split_text=base)
    assert output(quoted) == expected
    assert read(trim=False)["cells"][3][2]["display"] == "  本子  "
    assert read(row=7, bottom=7, delimiter="，", merge_delimiters=True)["split"]["right"] == 4
    assert read(row=7, bottom=7, delimiter="，")["split"]["right"] == 5
    assert read(row=9, bottom=9)["cells"][8][2]["display"] == "跨\n列"
    # 包含來源重疊、短列消除舊值與目的地公式原本顯示空白的情形。
    moved = read(destination=dict(row=3, column=1), overwrite=True)
    assert [[c["display"] for c in line[:3]] for line in moved["cells"][2:7]] == expected
    replaced = read(destination=dict(row=2, column=8), overwrite=True)
    assert any(c["before"].startswith("=IF") for c in replaced["split"]["changes"])
    partial = command("read", path, revision=rev, split_text=dict(base, overwrite=True),
                      edits=[cell(4, 4, "不要留下"), cell(2, 2, "'001")])["split"]
    assert any(c["before"] == "'不要留下" and not c["after"] for c in partial["changes"])
    assert partial["unchanged"] == [dict(row=2, column=2, after="'001")]
    for bad in [dict(delimiter=""), dict(delimiter="xx"), dict(delimiter='"'), dict(delimiter="\n"),
                dict(delimiter=";"), dict(row=8, bottom=8), dict(bottom=1), dict(row=10, bottom=11),
                dict(destination=dict(row=2, column=1)), dict(destination=dict(row=2, column=8)),
                dict(destination=dict(row=3, column=8)), dict(destination=dict(row=1048575, column=2)),
                dict(destination=dict(row=2, column=16383)), dict(destination=dict(row=2147483647, column=2)),
                dict(sheet=99), dict(bottom=10000), dict(right=2)]:
        command("update", path, fail=True, revision=rev, split_text=dict(base, **bad))
    for conflict in [dict(paste=dict(sheet=0, row=2, column=2, tsv="1")),
                     dict(edits=[cell(4, 4, "不應覆寫")]), dict(go_to="A1"),
                     dict(summary_range=dict(sheet=0, row=1, column=1, bottom=2, right=2))]:
        command("read", path, revision=rev, split_text=base, fail=True, **conflict)
    command("read", path, split_text=base, fail=True)
    assert path.read_bytes() == original
    # 單筆來源的寬度也必須受結果總格數限制。
    limit = dict(base, row=11, bottom=1034, destination=dict(row=20, column=3))
    assert read(**limit)["split"]["bottom"] == 1043
    command("read", path, revision=rev, split_text=dict(limit, bottom=1035), fail=True)
    request = dict(revision=rev, split_text=base)
    params = dict(path=str(path), request=json.dumps(request))
    assert mcp("spreadsheet_read", path, request)["split"] == block
    assert deferred("spreadsheet_read", **params)["split"] == block
    rejected_update(path, request, "spreadsheet_read")
    blocked = dict(request, split_text=dict(base, destination=dict(row=2, column=8)))
    rejected_update(path, blocked, "spreadsheet_update")
    assert path.read_bytes() == original
    print("MCP 限唯讀及未核准覆寫時均拒絕寫回，原始位元組不變")
    assert deferred("spreadsheet_save", output=str(copy), **params)["saved"]
    assert path.read_bytes() == original
    assert mcp("spreadsheet_update", path, request)["saved"]
    for saved in (path, copy):
        after = command("read", saved)
        assert output(after) == expected and not after["cells"][1][3]["formula"]
        assert after["cells"][1][5]["display"] == "3"
        assert after["cells"][5][0]["formula"]
        assert [row[0]["display"] for row in after["cells"][1:5]] == records
    update = path.read_bytes()
    command("update", path, fail=True, **request)
    assert update == path.read_bytes() and update != original
    for prefix, cases in [("spreadsheet_read", ("預覽試算表文字分欄", "preview Excel text to columns")),
                          ("spreadsheet_save", ("試算表分欄另存新檔",)),
                          ("spreadsheet_update", ("試算表文字分欄", "Excel text to columns", "Excel 区切り位置", "Excel 텍스트 나누기"))]:
        for query in cases:
            raw = subprocess.check_output([sys.argv[1], "--find-tools", query, "--json", "--limit", "1"],
                                          text=True, timeout=15)
            assert json.loads(raw)["matches"][0]["tool"]["name"] == prefix, (query, raw[:120])
    print("分欄引號、前導零、文字型別、重算、重疊、覆寫與版本保護、2048 格界線、四語工具搜尋及一般與按需 MCP 通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder))
