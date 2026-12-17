"""把分帳表貼進 XLSX，存檔重開後驗證姓名、轉帳及數值加總。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from spreadsheet_paste_smoke import command


def export(**extra):
    request = dict(decimals=2, include_tsv=True,
                   people=[dict(name="001", paid="81.50"), dict(name="=1+1", paid="0")],
                   payments=[dict(to="001", amount="10.25", **{"from": "=1+1"})], **extra)
    out = subprocess.check_output([sys.argv[2], "--split-bill"], input=json.dumps(request), text=True)
    return json.loads(out)


with TemporaryDirectory() as folder:
    for who in (None, "=1+1"):
        result = export(statement_for=who)
        tsv = result["tsv"]
        book = Path(folder)/("個人.xlsx" if who else "全體.xlsx")
        paste = dict(sheet=0, row=1, column=1, tsv=tsv)
        edits = [dict(sheet=0, row=4, column=c, input=f"=SUM({col}2:{col}3)")
                 for c, col in [(7, "G"), (9, "I")]]
        assert command("save", "-", book, paste=paste, edits=edits)["saved"]
        rows = command("read", book)["cells"]
        assert [r[0]["display"] for r in rows[1:3]] == (["=1+1", ""] if who else ["001", "=1+1"])
        assert rows[1 if who else 2][7]["display"] == "10.25"
        assert float(rows[3][6]["display"]) == (40.75 if who else 81.5)
        assert float(rows[3][8]["display"]) == (-30.5 if who else 0)
        ledger = Path(folder)/("個人轉帳.xlsx" if who else "全員轉帳.xlsx")
        paste["tsv"] = result["ledger_tsv"]
        edits = [dict(sheet=0, row=4, column=c, input=f"=SUM({col}2:{col}3)")
                 for c, col in [(3, "C"), (4, "D")]]
        assert command("save", "-", ledger, paste=paste, edits=edits)["saved"]
        rows = command("read", ledger)["cells"]
        assert all([cell["display"] for cell in r[:2]] == ["=1+1", "001"] for r in rows[1:3])
        assert [float(c["display"]) for c in rows[3][2:4]] == [10.25, 30.5]
print("全體與個人分帳表貼入 XLSX 後重開、姓名保留與金額加總通過")
