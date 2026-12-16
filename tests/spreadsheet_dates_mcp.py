"""確認日期序列、跨月、四向填滿、儲存後日期型別及錯誤時的原檔保護。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from xml.etree import ElementTree as ET
from spreadsheet_cycle_mcp import command, mcp


def check(path):
    command("save", "-", path)
    original = path.read_bytes()
    revision = command("read", path)["revision"]
    for direction, dr, dc, unit, days in [
        ("up",-1,0,"month_start",["2023-12-31","2024-01-01","2024-02-01","2024-03-01"]),
        ("left",0,-1,"first_weekday",["2025-01-31","2025-02-03","2025-03-03","2025-04-01"]),
        ("down",1,0,"first_weekday",["2024-08-17","2024-09-02","2024-10-01","2024-11-01"]),
        ("right",0,1,"quarter_start",["2024-11-17","2025-01-01","2025-04-01","2025-07-01"]),
        ("down",1,0,"quarter_end",["2024-09-14","2024-12-31","2025-03-31","2025-06-30"]),
        ("down",1,0,"quarter",["2023-08-31","2023-11-30","2024-02-29","2024-05-31"]),
        ("up",-1,0,"year",["2024-02-29","2025-02-28","2026-02-28","2027-02-28"]),
        ("left",0,-1,"month_end",["2023-12-10","2024-01-31","2024-02-29","2024-03-31"]),
        ("right",0,1,"last_weekday",["2024-06-11","2024-07-31","2024-08-30","2024-09-30"]),
        ("down",1,0,"month",["2024-01-31","2024-02-29","2024-03-31","2024-04-30"]),
        ("up",-1,0,"weekday",["2025-01-03","2025-01-06","2025-01-07","2025-01-08"]),
        ("left",0,-1,"week",["2024-12-30","2025-01-06","2025-01-13","2025-01-20"]),
        ("right",0,1,"day",["2024-02-28","2024-02-29","2024-03-01","2024-03-02"])
    ]:
        r,c=1+3*(dr<0),1+3*(dc<0)
        fill=dict(sheet=0,row=1,column=1,bottom=4 if dr else 2,right=4 if dc else 2,
                  direction=direction,date_step=unit)
        edits=[dict(sheet=0,row=r+j*abs(dc),column=c+j*abs(dr),input=prefix+days[0])
               for j,prefix in enumerate(["","'"])]
        result=command("read",path,revision=revision,fill=fill,edits=edits)
        assert len(result["filled"]["changes"])==6
        for j in range(2):
            cells=[result["cells"][r-1+i*dr+j*abs(dc)][c-1+i*dc+j*abs(dr)]["display"] for i in range(4)]
            assert cells==days,cells
    for extra in [dict(cycle=2),dict(serial=True),dict(blanks_only=True),dict(series=True),dict(date_step="bad")]:
        command("update",path,revision=revision,fill=dict(fill,**extra),edits=edits,fail=True)
    for bad in ["'2025-02-29","'9999-12-31","=1+2","45678",""]:
        command("update",path,revision=revision,fill=fill,edits=[edits[0],dict(edits[1],input=bad)],fail=True)
    assert path.read_bytes()==original
    fill=dict(sheet=0,row=1,column=1,bottom=4,right=1,direction="down",date_step="month")
    edits=[dict(sheet=0,row=1,column=1,input="2024-01-31"),dict(sheet=0,row=1,column=2,input="=DAYS(A2,A1)"),
           dict(sheet=0,row=1,column=3,input="=A2-A1")]
    req=dict(revision=revision,fill=fill,edits=edits)
    preview=mcp("spreadsheet_read",path,req)["cells"]
    assert preview[0][2]["display"]=="29",preview[0][2]
    assert preview[1][0]["display"]=="2024-02-29"
    assert path.read_bytes()==original
    assert mcp("spreadsheet_update",path,req)["saved"]
    saved=path.read_bytes()
    command("update",path,**req,fail=True)
    assert path.read_bytes()==saved
    result=command("read",path)
    assert result["cells"][0][2]["display"]=="29",result["cells"][0][2]
    assert result["cells"][0][1]["display"]=="29",result["cells"][0][:2]
    assert result["cells"][2][0]["display"]=="2024-03-31",result["cells"][2][0]
    with ZipFile(path) as z:
        styles=z.read("xl/styles.xml")
        root=ET.fromstring(z.read("xl/worksheets/sheet1.xml"))
        cells=[root.find(f".//{{*}}c[@r='A{i}']") for i in range(1,5)]
        assert len({c.get("s") for c in cells})==1 and all(c.get("t","n")=="n" for c in cells)
    fill.update(row=5,bottom=5,date_step="weekday")
    result=command("read",path,revision=result["revision"],fill=fill)
    assert result["cells"][4][0]["display"]=="2024-05-01"
    command("update",path,revision=result["revision"],fill=fill)
    assert command("read",path)["cells"][4][0]["display"]=="2024-05-01"
    with ZipFile(path) as z:
        assert z.read("xl/styles.xml")==styles
    revision=command("read",path)["revision"]
    fill=dict(sheet=0,row=1,column=5,bottom=5,right=5,direction="down",date_step="year")
    edits=[dict(sheet=0,row=1,column=5,input="2024-02-29")]
    req=dict(revision=revision,fill=fill,edits=edits)
    saved=path.read_bytes()
    for unit in ("quarter","year","month_start","first_weekday","quarter_start","quarter_end","month_end","last_weekday"):
        command("update",path,revision=revision,fill=dict(fill,date_step=unit),
                edits=[dict(edits[0],input="'9999-11-30")],fail=True)
    preview=mcp("spreadsheet_read",path,req)
    assert preview["cells"][4][4]["display"]=="2028-02-29"
    assert path.read_bytes()==saved
    assert mcp("spreadsheet_update",path,req)["saved"]
    result=command("read",path)
    assert result["cells"][4][4]["display"]=="2028-02-29"
    fill.update(date_step="last_weekday",column=6,right=6)
    req=dict(revision=result["revision"],fill=fill,edits=[dict(edits[0],column=6,input="2024-02-12")])
    assert mcp("spreadsheet_update",path,req)["saved"]
    result=command("read",path)
    assert result["cells"][1][5]["display"]=="2024-03-29"
    assert result["cells"][4][5]["display"]=="2024-06-28"
    fill.update(date_step="quarter_end",column=7,right=7)
    req=dict(revision=result["revision"],fill=fill,edits=[dict(edits[0],column=7,input="2024-02-12")])
    assert mcp("spreadsheet_read",path,req)["cells"][1][6]["display"]=="2024-06-30"
    assert mcp("spreadsheet_update",path,req)["saved"]
    assert command("read",path)["cells"][4][6]["display"]=="2025-03-31"
    print("季度短月、閏年復原、月底與週末調整、溢位保護和 MCP 寫入通過")
    print("四向日期填滿、閏日、工作日、文字、日期計算、MCP 存檔與重開通過")


if __name__=="__main__":
    with TemporaryDirectory() as folder:
        check(Path(folder)/"日期.xlsx")
