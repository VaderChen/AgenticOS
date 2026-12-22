"""驗證試算表不重複清單在預覽、另存、更新及本機 MCP 間的行為一致。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from spreadsheet_cycle_mcp import command, mcp
from spreadsheet_special_smoke import deferred
from spreadsheet_split_smoke import rejected_update


def check(folder):
    path, copy = folder / "進貨.xlsx", folder / "最近進貨.xlsx"

    def cell(r, c, value):
        return dict(sheet=0, row=r, column=c, input=value)

    # 來源從 B2 開始。不同門市可以使用相同的商品編號。
    data = [["門市", "編號", "數量"], ["North", "'001", "18"], ["南店", "'001", "19"],
            ["　north ", "'001", "=D3*2"], ["North", "'002", "12"], [],
            ["南店", "'001", "30"], ["North", "'001", "9"]]
    edges = [["'1", "'=1+2"], ["1", "FALSE"], ["=1+0", "'FALSE"], ["TRUE", "3"],
             ["'TRUE", "4"], ["=1/0"], ["a|b", "c"], ["a", "b|c"], ["", "x"], ["", "y"]]
    command("save", "-", path, edits=[
        *[cell(r, c, v) for r, line in enumerate(data, 2) for c, v in enumerate(line, 2)],
        *[cell(r, c, v) for r, line in enumerate(edges, 12) for c, v in enumerate(line, 2)],
        cell(3, 9, "既有資料"), cell(4, 9, '=IF(1=1,"","")'), cell(1, 1, "=SUM(G3:G5)")])
    original = path.read_bytes()
    rev = command("read", path)["revision"]
    base = dict(sheet=0, row=2, column=2, bottom=9, right=4, columns=[2, 3],
                header=True, ignore_case=True, trim=True)

    def preview(**options):
        return command("read", path, revision=rev, distinct_rows=dict(base, **options))

    first = preview()["distinct"]
    assert first["source_rows"] == [2, 3, 4, 6] and first["input_rows"] == 7
    assert (first["kept_rows"], first["excluded_rows"], first["blank_rows"]) == (3, 4, 1)
    assert preview(keep="last")["distinct"]["source_rows"] == [2, 6, 8, 9]
    assert preview(keep="single")["distinct"]["source_rows"] == [2, 6]
    assert preview(ignore_case=False)["distinct"]["source_rows"] == [2, 3, 4, 5, 6]
    assert preview(trim=False)["distinct"]["source_rows"] == [2, 3, 4, 5, 6]
    assert preview(columns=[3])["distinct"]["source_rows"] == [2, 3, 6]
    assert preview(header=False, columns=[2, 3, 4])["distinct"]["kept_rows"] == 7
    all_cols = {k: v for k, v in base.items() if k != "columns"}
    assert command("read", path, revision=rev, distinct_rows=all_cols)["distinct"]["kept_rows"] == 6
    typed = preview(row=12, bottom=16, right=3, header=False, columns=[2])
    assert typed["distinct"]["source_rows"] == [12, 13, 15, 16]
    assert typed["cells"][11][4]["display"] == "=1+2" and not typed["cells"][11][4]["formula"]
    assert preview(row=18, bottom=19, header=False)["distinct"]["kept_rows"] == 2
    assert preview(row=20, bottom=21, header=False, columns=[2])["distinct"]["source_rows"] == [20]
    # 輸出保留原文，讀取草稿重算後的值，原公式與型別不變。
    staged = command("read", path, revision=rev, edits=[cell(3, 4, "21"), cell(4, 5, "　north ")],
                     distinct_rows=dict(base, bottom=6, keep="last"))
    assert staged["cells"][3][4]["display"] == "　north "
    assert staged["cells"][3][6]["display"] == "42" and not staged["cells"][3][6].get("formula")
    assert staged["cells"][4][3]["formula"]
    assert preview(destination=dict(row=2, column=9), overwrite=True)["distinct"]["changes"][3]["before"]
    for invalid in [
        dict(columns=[]), dict(columns=[2, 2]), dict(columns=[1]), dict(columns=[5]), dict(keep="other"),
        dict(sheet=99), dict(row=0), dict(right=1), dict(bottom=2), dict(right=16385), dict(bottom=17),
        dict(bottom=2147483647), dict(destination=dict(row=2, column=9)),
        dict(destination=dict(row=2, column=3), overwrite=True), dict(destination=dict(row=1, column=16383)),
        dict(destination=dict(row=1048576, column=1)), dict(row=7, bottom=7, header=False),
        dict(keep="single", columns=[2]), dict(unknown=True),
    ]:
        command("update", path, fail=True, revision=rev, distinct_rows=dict(base, **invalid))
    command("read", path, fail=True, distinct_rows=base)
    for extra in [dict(go_to="A1"), dict(split_text=dict(sheet=0, row=1, bottom=2, column=1, delimiter=",")),
                  dict(paste=dict(sheet=0, row=2, column=1, tsv="1"))]:
        command("read", path, fail=True, revision=rev, distinct_rows=base, **extra)
    limit = dict(row=2, bottom=2049, column=4, right=4, columns=[4], destination=dict(row=1, column=16384))
    assert preview(**limit)["distinct"]["right"] == 16384
    command("read", path, fail=True, revision=rev, distinct_rows=dict(base, **dict(limit, bottom=2050)))
    request = dict(revision=rev, distinct_rows=dict(base, keep="last"))
    params = dict(path=str(path), request=json.dumps(request))
    expected = preview(keep="last")["distinct"]
    assert mcp("spreadsheet_read", path, request)["distinct"] == expected
    assert deferred("spreadsheet_read", **params)["distinct"] == expected
    rejected_update(path, request, "spreadsheet_read")
    rejected_update(path, dict(request, distinct_rows=dict(base, destination=dict(row=3, column=9))), "spreadsheet_update")
    assert deferred("spreadsheet_save", output=str(copy), **params)["saved"]
    assert path.read_bytes() == original
    assert mcp("spreadsheet_update", path, request)["saved"]
    for file in (path, copy):
        with ZipFile(file) as archive:
            assert archive.testzip() is None
        rows = command("read", file)["cells"]
        assert [r[6]["display"] for r in rows[2:5]] == ["12", "30", "9"]
        assert rows[0][0]["display"] == "51" and rows[4][3]["formula"]
        assert rows[4][5]["display"] == "001" and rows[2][3]["display"] == "18"
    after = path.read_bytes()
    command("update", path, fail=True, **request)
    assert path.read_bytes() == after != original
    for tool, queries in [("spreadsheet_read", ["預覽試算表不重複清單", "preview distinct Excel rows"]),
                          ("spreadsheet_save", ["試算表不重複清單另存新檔"]),
                          ("spreadsheet_update", ["試算表去重", "Excel unique rows", "Excel 重複しない行の抽出", "Excel 고유 행 추출"])]:
        for query in queries:
            result = subprocess.check_output([sys.argv[1], "--find-tools", query, "--json", "--limit", "1"],
                                             text=True, timeout=15)
            assert json.loads(result)["matches"][0]["tool"]["name"] == tool, (query, result[:120])
    print("多欄去重、三種保留方式、型別區分、草稿重算、邊界和覆寫保護、另存、版本衝突、四語搜尋、一般與按需 MCP 通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder))
