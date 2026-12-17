"""用正式 CLI 驗證矩形貼上、重疊編輯、原檔保護與版本衝突。"""
import json
import spreadsheet_names
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from xml.etree import ElementTree as ET


def command(action, *args, fail=False, **request):
    proc = subprocess.run([sys.argv[1], "--spreadsheet", action, *args, "--stdin"],
                          input=json.dumps(request), capture_output=True, text=True, timeout=60)
    if fail:
        assert proc.returncode, "應拒絕無效操作"
        return
    assert not proc.returncode, proc.stderr
    return json.loads(proc.stdout)


def imported_text(folder):
    # 直接建立沒有 quotePrefix 的 XLSX 字串，包括看起來像公式或數字的文字。
    seed, source, filled = (folder / name for name in ("範本.xlsx","純文字.xlsx","填入文字.xlsx"))
    assert command("save","-",seed,edits=[])["saved"]
    member = "xl/worksheets/sheet1.xml"
    labels = ["00123","=A1","2026-12-12","'測試","TRUE"]
    with ZipFile(seed) as original, ZipFile(source,"w") as output:
        for item in original.infolist():
            data = original.read(item)
            if item.filename == member:
                ns = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
                root = ET.fromstring(data)
                node = root.find(ns+"sheetData")
                node.clear()
                row = ET.SubElement(node, ns+"row", r="1")
                for i, text in enumerate(labels):
                    cell = ET.SubElement(row,ns+"c",r=chr(65+i)+"1",t="inlineStr")
                    inline = ET.SubElement(cell,ns+"is")
                    ET.SubElement(inline,ns+"t").text = text
                    if i == 1:
                        ET.SubElement(inline,ns+"phoneticPr",fontId="0",type="noConversion")
                row = ET.SubElement(node,ns+"row",r="2")
                rich = ET.SubElement(ET.SubElement(row,ns+"c",r="C2",t="inlineStr"),ns+"is")
                for index, value in enumerate(["粗體", "文字"]):
                    run = ET.SubElement(rich,ns+"r")
                    if index == 0:
                        ET.SubElement(ET.SubElement(run,ns+"rPr"), ns+"b")
                    ET.SubElement(run,ns+"t").text = value
                cell = ET.SubElement(row,ns+"c",r="F2")
                ET.SubElement(cell,ns+"v").text = "9"
                root.find(ns+"dimension").set("ref","A1:F2")
                ET.register_namespace("",ns[1:-1])
                data = ET.tostring(root, encoding="utf-8")
            output.writestr(item,data)
    original = command("read",source)
    revision = original["revision"]
    copied = command("read", source, revision=revision,
                     copy_range=dict(sheet=0,row=1,column=1,bottom=1,right=5))
    assert copied["tsv"].split("\t") == labels
    assert copied["origin"]["text"] == list(range(5))
    paste = dict(sheet=0,row=3,column=1,tsv=copied["tsv"],origin=copied["origin"])
    for invalid in ([5],[1,1],[3,2],[-1]):
        command("update",source,revision=revision,fail=True,
                paste=dict(paste,origin=dict(copied["origin"],text=invalid)))
    # 複製後更改來源仍應使用快照。覆蓋原本的文字也要能按型別復原。
    target = folder / "複製文字.xlsx"
    assert command("save",source,target,revision=revision,paste=paste,
                   edits=[dict(sheet=0,row=1,column=2,input="42")])["saved"]
    page = command("read",target)
    assert page["cells"][0][1]["display"] == "42"
    assert [c["display"] for c in page["cells"][2][:5]] == labels
    assert page["cells"][2][1]["formula"] is False
    replaced = command("read",target,revision=page["revision"],
                       paste=dict(sheet=0,row=3,column=1,tsv="1\t2\t3\t4\t5"))
    undo = [dict(sheet=0,row=e["row"],column=e["column"],input=e["before"])
            for e in replaced["pasted"]["changes"]]
    assert [e["input"] for e in undo] == ["'"+x for x in labels]
    with ZipFile(target) as archive:
        cells = ET.fromstring(archive.read(member))
        for i, label in enumerate(labels):
            cell = cells.find(f".//{ns}c[@r='{chr(65+i)}3']")
            assert cell.get("t") == "inlineStr" and cell.find(ns+"f") is None
            assert cell.find(".//"+ns+"t").text == label
    request = dict(revision=original["revision"],fill=dict(sheet=0,row=1,column=1,bottom=2,right=6,direction="down"))
    preview = command("read",source,**request)
    saved = command("save",source,filled,capture_rich=True,**request)
    assert saved["saved"]
    after = command("read",filled)["cells"][1]
    assert [c["display"] for c in after[:6]] == labels+[""]
    with ZipFile(filled) as archive, ZipFile(source) as baseline:
        assert archive.read("xl/styles.xml") == baseline.read("xl/styles.xml")
        root = ET.fromstring(archive.read(member))
        for i, text in enumerate(labels):
            cell = root.find(f".//{ns}c[@r='{chr(65+i)}2']")
            assert cell.get("t") == "inlineStr" and cell.find(ns+"f") is None
            assert cell.find(".//"+ns+"t").text == text
    previous = next(item for item in preview["filled"]["changes"] if item["column"] == 3)
    restore = dict(saved["previous_rich"][0],input=previous["before"])
    assert command("update",filled,revision=saved["revision"],edits=[restore])["saved"]
    with ZipFile(filled) as archive, ZipFile(source) as baseline:
        assert archive.read("xl/styles.xml") == baseline.read("xl/styles.xml")
        root = ET.fromstring(archive.read(member))
        restored = root.find(f".//{ns}c[@r='C2']")
        assert restored.find(".//"+ns+"b") is not None
        assert "".join(t.text for t in restored.iter(ns+"t")) == "粗體文字"


def calculated_values(folder):
    inputs = ["=1/8", '="00123"', '="=A1"', "=1=1", "","=6*7", '=1/0']
    edits = [dict(sheet=0,row=1,column=i,input=text) for i,text in enumerate(inputs,1)]
    area = dict(sheet=0,row=1,column=1,bottom=1,right=len(inputs),include_values=True)
    copied = command("read","-",edits=edits,copy_range=area)
    values = copied["values"]
    assert values["tsv"] == "0.125\t00123\t=A1\tTRUE\t\t42\t#DIV/0!",values
    assert values["origin"]["text"] == [1,2]
    command("read","-",edits=edits,copy_range=dict(area,display=True),fail=True)
    path = folder / "只貼上值.xlsx"
    edits.append(dict(sheet=0,row=2,column=5,input="9"))
    assert command("save","-",path,edits=edits,paste=dict(values,sheet=0,row=2,column=1))["saved"]
    row = command("read",path)["cells"][1]
    assert [c["display"] for c in row[:7]] == values["tsv"].split("\t")
    ns="{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
    with ZipFile(path) as z:
        root=ET.fromstring(z.read("xl/worksheets/sheet1.xml"))
        cells={c.get("r"):c for c in root.iter(ns+"c")}
        assert all(c.find(ns+"f") is None for k,c in cells.items() if k.endswith("2"))
        assert cells["D2"].get("t")=="b" and cells["G2"].get("t")=="e"
        assert cells["A2"].get("t","n")=="n"


def transpose_cases(folder):
    source = folder / "略過空白.xlsx"
    initial = dict(sheet=0,row=1,column=1,tsv="=2+3\t原文\n7\t8")
    revision = command("save","-",source,paste=initial)["revision"]
    def preview(**options):
        return command("read",source,revision=revision,paste=dict(initial,**options))["pasted"]
    empty = preview(tsv='\t\n\t""',skip_blanks=True)
    command("read",source,revision=revision,paste=dict(initial,sheet=999,tsv="",skip_blanks=True),fail=True)
    assert not empty["changes"] and (empty["bottom"],empty["right"]) == (2,2)
    assert len(preview(tsv='\t\n\t""')["changes"]) == 4
    assert len(preview(tsv="0\t \nFALSE\t",skip_blanks=True)["changes"]) == 3
    patch = dict(initial,tsv="\t00123\n=A3\t",transpose=True,skip_blanks=True,
                 origin=dict(sheet=0,row=1,column=1,text=[1]))
    assert command("update",source,revision=revision,paste=patch)["saved"]
    cells = command("read",source)["cells"]
    assert cells[0][0]["input"] == "=2+3" and cells[1][1]["display"] == "8"
    assert cells[1][0]["display"] == "00123"
    assert cells[0][1]["input"] == "=B2"
    path = folder / "轉置.xlsx"
    origin = dict(sheet=0,row=1,column=1,text=[2,3])
    block = dict(sheet=0,row=4,column=4,transpose=True,origin=origin,
                 tsv='2\t=A1+$A$1\t00123\r\n=A1\t"上\n下"\t')
    page = command("read","-",paste=block)
    assert (page["pasted"]["bottom"],page["pasted"]["right"]) == (6,5)
    assert command("save","-",path,paste=block)["saved"]
    cells = command("read",path)["cells"]
    assert cells[4][3]["input"] == "=C5+$A$1",cells[4][3]
    assert [[c["display"] for c in row[3:5]] for row in cells[3:6]] == [
        ["2","=A1"],["0","上\n下"],["00123",""]]
    external = dict(sheet=0,row=28,column=12,transpose=True,values_only=True,tsv="00123\t=1+1\n3\t4")
    preview = command("read","-",row=28,column=12,paste=external)
    assert [[c["display"] for c in row[:2]] for row in preview["cells"][:2]] == [["00123","3"],["=1+1","4"]]
    edge = dict(sheet=0,row=1,column=16384,transpose=True,tsv="1\t2")
    result = command("read","-",paste=edge)["pasted"]
    assert (result["bottom"],result["right"]) == (2,16384)
    for bad in [dict(edge,tsv="1\n2"),dict(edge,row=1048576),dict(edge,column=1,origin=dict(sheet=0,row=1,column=16384))]:
        command("read","-",paste=bad,fail=True)


def external_values(folder):
    fields = ["=1+2","+2+3","-A1","00123","2026-12-12","'原文","1234567890123456","-12.5","TRUE","", "3.25"]
    paste = dict(sheet=0,row=1,column=1,tsv="\t".join(fields),values_only=True)
    path = folder / "外部資料.xlsx"
    assert command("save","-",path,paste=paste)["saved"]
    page=command("read",path)
    assert [c["display"] for c in page["cells"][0][:len(fields)]] == fields
    command("read",path,revision=page["revision"],paste=dict(paste,origin=dict(sheet=0,row=1,column=1)),fail=True)
    ns="{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
    with ZipFile(path) as z:
        root=ET.fromstring(z.read("xl/worksheets/sheet1.xml"))
        assert not list(root.iter(ns+"f"))
        types={c.get("r"):c.get("t","n") for c in root.iter(ns+"c")}
        assert all(types[c+"1"] in ("s","inlineStr") for c in "ABCDEFG")
        assert types["H1"]==types["K1"]=="n" and types["I1"]=="b"


def manager_cases(folder):
    source = folder/"名稱來源.xlsx"
    saved = folder/"名稱另存.xlsx"
    new = dict(op="create_name",name="Revenue",reference="'O''Brien'!A1:A2")
    local = dict(new,scope=1,reference="明細!B2")
    change = dict(op="update_name",name="REVENUE",reference="明細!B2:B3")
    delete = dict(op="delete_name",name="Revenue",scope=1)
    ops = [dict(op="rename",sheet=0,name="O'Brien"),dict(op="add",name="明細"),new,local]
    edits = [dict(sheet=0,row=1,column=1,input="12"),dict(sheet=0,row=2,column=1,input="30"),
             dict(sheet=1,row=2,column=2,input="7"),dict(sheet=1,row=3,column=2,input="2"),
             dict(sheet=0,row=1,column=2,input="=SUM(Revenue)")]
    assert command("save","-",source,sheet_ops=ops,edits=edits)["saved"]
    first = command("read",source,include_names=True)
    revision = first["revision"]
    assert first["cells"][0][1]["display"]=="42"
    assert command("read",source,sheet=1,go_to="Revenue")["selection"]["bottom"]==2
    preview = command("read",source,revision=revision,sheet_ops=[change,delete])
    assert preview["cells"][0][1]["display"]=="9"
    original=source.read_bytes()
    assert command("save",source,saved,revision=revision,sheet_ops=[change,delete])["saved"]
    assert command("read",saved,sheet=1,go_to="Revenue")["selection"]["bottom"]==3
    with ZipFile(saved) as z:
        root=ET.fromstring(z.read("xl/worksheets/sheet1.xml"))
        assert float(root.find(".//{*}c[@r='B1']/{*}v").text)==9
    broken = folder/"刪除參照.xlsx"
    assert command("save",source,broken,revision=revision,
                   sheet_ops=[dict(op="delete_name",name="Revenue")])["saved"]
    assert command("read",broken)["cells"][0][1]["display"] == "#NAME?"
    with ZipFile(broken) as z:
        root=ET.fromstring(z.read("xl/worksheets/sheet1.xml"))
        cell=root.find(".//{*}c[@r='B1']")
        assert cell.find("{*}v") is None or cell.find("{*}v").text=="#NAME?"
    assert source.read_bytes()==original
    for bad in [[new],[delete,delete],[change,dict(new,name="A1")],[dict(new,name="R1C1")],
                [dict(new,name="A B")],[dict(new,name="a",scope=5)],
                [dict(change,reference="明細!A1:A3,B1")],[dict(change,reference="[Other.xlsx]明細!A1")],
                [dict(change,reference="明細!XFE1")],[dict(delete,name="_xlnm.Print_Area")]]:
        command("update",source,revision=revision,sheet_ops=bad,fail=True)
        assert source.read_bytes()==original
    command("update",source,revision=revision,sheet_ops=[delete])
    command("update",source,revision=revision,sheet_ops=[change],fail=True)
    assert command("read",source,sheet=1,go_to="Revenue")["selection"]["sheet"]==0
    print("命名範圍建立、修改、刪除、快取、作用域與版本保護通過",flush=True)


def named_cases(folder):
    seed = folder/"種子.xlsx"
    source = folder/"命名.xlsx"
    saved = folder/"改名.xlsx"
    assert command("save","-",seed,sheet_ops=[dict(op="add",name="O'Brien 報表")],edits=[])["saved"]
    spreadsheet_names.seed(seed,source,extra=True)
    first = command("read",source,go_to="aossales",include_names=True)
    assert first["selection"] == dict(sheet=0,row=29,column=13,bottom=31,right=14)
    assert {n["name"] for n in first["named_ranges"]} == {"AosSales","遮蔽"}
    assert not first["more_names"]
    second = command("read",source,sheet=1,include_names=True)
    local = dict(sheet=1,row=2,column=2,bottom=2,right=2)
    assert second["named_ranges"] == [dict(name="AosSales",scope=1,selection=local)]
    assert command("read",source,go_to="'O''Brien 報表'!AosSales")["selection"] == local
    for name in ["私有名稱","相對位置","多重位置","外部位置","動態位置","遮蔽","_xlnm.Print_Area"]:
        command("read",source,go_to=name,sheet=1,fail=True)
        command("read",source,go_to=name,sheet=1,suggest_name=True,fail=True)
    command("read",source,suggest_name=True,fail=True)
    command("read",source,go_to="季度合計",fail=True)
    command("read",source,go_to="'O''Brien 報表'!季度合計",suggest_name=True,fail=True)
    assert command("read",source,go_to=" 季度合計 ",suggest_name=True)["suggested_name"] == "季度合計"
    assert command("read",source,go_to="aossales",sheet=1,suggest_name=True)["selection"] == local
    for name in ["私有名稱","相對位置","多重位置","外部位置","動態位置","_xlnm.Print_Area"]:
        command("update",source,revision=first["revision"],sheet_ops=[dict(op="delete_name",name=name)],fail=True)
    draft = dict(revision=first["revision"],sheet_ops=[dict(op="rename",sheet=1,name="區域報表")])
    assert command("read",source,go_to="區域報表!AosSales",**draft)["selection"] == local
    assert command("save",source,saved,**draft)["saved"]
    assert command("read",saved,sheet=1,go_to="AosSales")["selection"] == local
    large = folder/"清單上限.xlsx"
    spreadsheet_names.seed(seed, large, count=513)
    limited = command("read",large,include_names=True)
    assert len(limited["named_ranges"]) == 256 and limited["more_names"]
    assert not any(n["name"] == "TestArea_256" for n in limited["named_ranges"])
    assert command("read",large,go_to="TestArea_256",suggest_name=True)["selection"]["column"] == 4
    assert limited["next_name"] == "TestArea_254"
    after = None
    all_names = []
    for size in [256, 256, 1]:
        batch = command("read",large,revision=limited["revision"],name_search=dict(query=" tEsTaReA ",after=after))
        assert "cells" not in batch and len(batch["named_ranges"]) == size
        all_names.extend(n["name"] for n in batch["named_ranges"])
        after = batch["next_name"]
        assert bool(after) == batch["more_names"] == (size == 256)
    assert all_names == [f"TestArea_{i:03}" for i in range(513)]
    assert command("read",source,sheet=1,name_search=dict(query="遮蔽"))["named_ranges"] == []
    assert command("read",source,sheet=1,name_search=dict(query="aos"))["named_ranges"] == second["named_ranges"]
    command("read",large,revision="old",name_search={},fail=True)
    command("read",large,name_search=dict(query="長"*256),fail=True)
    command("read",large,name_search={},row=1,fail=True)
    command("update",large,revision=limited["revision"],name_search={},fail=True)
    print("命名範圍三頁搜尋、遮蔽、跨表跳轉、版本保護與改名另存通過",flush=True)


def replacement_cases(folder):
    source, target = folder/"取代來源.xlsx", folder/"取代結果.xlsx"
    inputs = ["'Ab ab", "'0042", "=6*7", "42", "'甲😀乙"]
    edits = [dict(sheet=0,row=i,column=1,input=text) for i,text in enumerate(inputs,1)]
    edits.append(dict(sheet=1,row=1,column=1,input="'ab"))
    assert command("save","-",source,sheet_ops=[dict(op="add",name="下一頁")],edits=edits)["saved"]
    selected = command("read",source,go_to="下一頁!$b$2:a1")
    assert selected["selection"] == dict(sheet=1,row=1,column=1,bottom=2,right=2)
    assert selected["cells"][0][0]["display"] == "ab"
    last = command("read",source,go_to="XFD1048576")
    assert last["row"] + len(last["cells"]) - 1 == 1048576
    assert last["column"] + len(last["cells"][0]) - 1 == 16384
    command("read",source,go_to="A1",row=1,fail=True)
    command("read",source,go_to="A1",search=dict(query="ab"),fail=True)
    command("update",source,go_to="A1",revision=last["revision"],fail=True)
    original = source.read_bytes()
    protected = folder/"保護工作表.xlsx"
    with ZipFile(source) as src, ZipFile(protected, "w") as out:
        for part in src.infolist():
            data = src.read(part)
            if part.filename == "xl/worksheets/sheet1.xml":
                root = ET.fromstring(data)
                ns = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
                root.insert(list(root).index(root.find(ns+"sheetData"))+1,
                            ET.Element(ns+"sheetProtection", sheet="1"))
                data = ET.tostring(root, encoding="utf-8")
            out.writestr(part, data)
    assert command("read", protected, search=dict(query="ab"))["matches"]
    command("read", protected, fail=True, search=dict(query="ab", replace_all="替換"))
    assert command("read", protected, search=dict(query="ab", replace_all="替換", only_sheet=1))["count"] == 1

    def plan(**options):
        return command("read",source,search=options)
    assert plan(query="42",replace_all="18")["count"] == 2
    assert plan(query="42",whole_cell=True,replace_all="18")["count"] == 1
    assert plan(query="6",replace_all="1")["count"] == 0
    assert plan(query="6",include_formulas=True,replace_all="1")["edits"][0]["input"] == "=1*7"
    assert plan(query="ab",replace_all="",only_sheet=0)["count"] == 2
    assert plan(query="ab",case_sensitive=True,replace_all="A")["count"] == 2
    one = plan(query="ab",replace_one=dict(sheet=0,row=1,column=1,text="😀"))
    assert one["edits"][0]["input"] == "'😀 ab"
    plan_all = plan(query="ab",replace_all="=1+2")
    assert plan_all["count"] == 3 and len(plan_all["edits"]) == 2
    assert command("save",source,target,revision=plan_all["revision"],edits=plan_all["edits"])["saved"]
    first = command("read",target)["cells"]
    assert first[0][0]["display"] == "=1+2 =1+2" and not first[0][0]["formula"]
    assert first[2][0]["input"] == "=6*7" and first[2][0]["display"] == "42"
    second = command("read",target,sheet=1)["cells"][0][0]
    assert second["display"] == "=1+2" and not second["formula"]
    command("read",source,fail=True,search=dict(query="ab",replace_all="X"*4096))
    command("update",source,fail=True,revision=one["revision"],search=dict(query="ab",replace_all="X"))
    assert source.read_bytes() == original
    print("跨工作表取代、原檔保護、文字型別與公式驗證通過", flush=True)


def summary_formulas(folder):
    area = dict(sheet=0,row=1,column=1,bottom=8,right=1)
    edits = [dict(sheet=0,row=i,column=1,input=x)
             for i,x in enumerate(['=""','0','FALSE','=1/0','=" "'],1)]
    stats = command("read","-",summary_range=area,edits=edits)
    assert stats["blanks"] == 4 and stats["summary"]["count"] == 5, stats
    edits.append(dict(sheet=0,row=1,column=2,input=stats["formulas"]["blanks"]))
    assert command("read","-",edits=edits)["cells"][0][1]["display"] == "4"

    source = dict(sheet_ops=[dict(op="add",name="Q1 O'Brien")],
                  edits=[dict(sheet=1,row=i,column=27,input=x)
                         for i,x in enumerate(["1","=1+2","5","'文字"],1)])
    area = dict(sheet=1,row=1,column=27,bottom=4,right=27)
    formulas = command("read","-",summary_range=area,**source)["formulas"]
    assert formulas["sum"] == "=SUM('Q1 O''Brien'!$AA$1:$AA$4)"
    expected = dict(count=4,numbers=3,sum=9,average=3,min=1,max=5,
                    population=(8/3)**0.5,sample=2,var_p=8/3,var_s=4,p90=4.6,p95=4.8,p99=4.96,q1=2,median=3,q3=4,blanks=0,
                    range=4,iqr=2,lower_fence=-1,upper_fence=7,below=0,above=0,
                    positive_count=3,positive_sum=9,negative_count=0,negative_sum=0)
    assert formulas.keys() == expected.keys()
    assert set(command("read","-",summary_range=dict(area,row=4),**source)["formulas"]) == {"count","numbers","blanks"}
    single = command("read","-",summary_range=dict(area,bottom=1),**source)
    assert single["percentiles"] == dict(p90=1,p95=1,p99=1)
    assert formulas["p95"] == "=PERCENTILE.INC('Q1 O''Brien'!$AA$1:$AA$4,0.95)"
    assert single["variance"] == dict(population=0, sample=None)
    assert "sample" not in single["formulas"] and "var_s" not in single["formulas"]
    assert single["formulas"]["var_p"] == "=VAR.P('Q1 O''Brien'!$AA$1)"
    path = folder / "跨表統計.xlsx"
    source["edits"].extend(dict(sheet=0,row=i,column=1,input=formulas[key])
                           for i,key in enumerate(expected,1))
    command("save","-",path,**source)
    page = command("read",path,sheet=0)
    for i,(key,value) in enumerate(expected.items()):
        row = page["cells"][i]
        assert row[0]["formula"] and abs(float(row[0]["display"])-value)<1e-8, (key,row[0])
    updated = command("read",path,sheet=0,revision=page["revision"],edits=[dict(sheet=1,row=1,column=27,input="11")])
    assert updated["cells"][2][0]["display"] == "19"
    assert abs(float(updated["cells"][list(expected).index("p95")][0]["display"])-10.4)<1e-8


def formula_cases():
    origin = dict(sheet=1, row=5, column=4)
    cases = [
        ("=SUM(A1:$B$4)+$A5+C$3", 6, 5, "=SUM(B2:$B$4)+$A6+D$3"),
        ("='Old Costs'!A1+1", 6, 5, "='Old Costs'!B2+1"),
        ('=IF(A1=1,"A1","B2")', 6, 5, '=IF(B2=1,"A1","B2")'),
        ("=A1", 1, 1, "=#REF!"),
        ("=XFD1048576", 6, 5, "=#REF!"),
    ]
    for formula, row, column, expected in cases:
        table = dict(sheet=0, row=row, column=column, origin=origin, tsv=formula)
        page = command("read", "-", sheet_ops=[dict(op="add",name="Old Costs")],
                       row=row, column=column, paste=table)
        assert page["cells"][0][0]["input"] == expected


def verify(source, output):
    initial = command("read", source)
    name = initial["sheets"][initial["sheet"]]["name"].replace("'", "''")
    located = command("read",source,go_to=f"'{name}'!A1:L28")
    assert located["sheet"] == initial["sheet"] and located["cells"] == initial["cells"]
    if source != "-":
        named = output.with_name(output.stem+"-命名.xlsx")
        spreadsheet_names.seed(source,named)
        hit = command("read",named,go_to="AosSales",include_names=True)
        assert hit["selection"] == dict(sheet=initial["sheet"],row=29,column=13,bottom=31,right=14)
        changed = output.with_name(output.stem+"-命名另存.xlsx")
        assert command("save",named,changed,revision=hit["revision"],sheet_ops=[dict(op="add",name="新工作表測試")])["saved"]
        assert command("read",changed,go_to="AosSales")["selection"] == hit["selection"]
        first = command("read",changed)
        candidate = command("read",changed,go_to="AosDraft",suggest_name=True)
        assert candidate["suggested_name"] == "AosDraft"
        actions = [dict(op="create_name",name=candidate["suggested_name"],reference=f"'{name}'!A1"),
                   dict(op="update_name",name="AosSales",reference=f"'{name}'!B2:D3")]
        command("update",changed,revision=first["revision"],sheet_ops=actions)
        assert command("read",changed,go_to="aosdraft",suggest_name=True)["selection"] == dict(
            sheet=initial["sheet"],row=1,column=1,bottom=1,right=1)
        by_name=command("read",changed,name_search=dict(query="osdra"))
        assert [i["name"] for i in by_name["named_ranges"]] == ["AosDraft"]
        second=command("read",changed,go_to="AosSales")
        assert second["selection"] == dict(sheet=initial["sheet"],row=2,column=2,bottom=3,right=4)
        command("update",changed,revision=second["revision"],sheet_ops=[dict(op="delete_name",name="AosDraft")])
        command("read",changed,go_to="AosDraft",fail=True)
        assert command("read",changed,go_to="AosDraft",suggest_name=True) == candidate
        assert command("read",changed,go_to="AosSales")["selection"] == second["selection"]
    sheet = len(initial["sheets"])
    table = dict(sheet=sheet, row=28, column=12, tsv='12\t30\r\n"北\t區"\t=L28+M28\r\n')
    request = dict(revision=initial["revision"], sheet=sheet, row=28, column=12,
                   sheet_ops=[dict(op="add", name="矩形貼上測試")],
                   edits=[dict(sheet=sheet, row=28, column=12, input="草稿")], paste=table)
    page = command("read", source, **request)
    assert page["cells"][1][1]["display"] == "42"
    assert page["pasted"]["changes"][0]["before"] == "'草稿"
    area = dict(sheet=sheet, row=28, column=12, bottom=29, right=13)
    preview = {key: value for key,value in request.items() if key != "paste"}
    draft = command("read", source, copy_range=area, **preview)
    assert draft["tsv"] == "草稿\t\n\t"
    assert command("save", source, output, **request)["saved"]
    disk = command("read", output, sheet=sheet, row=28, column=12)
    assert disk["cells"][1][1]["display"] == "42"
    assert disk["cells"][1][0]["input"] == "北\t區"
    version = disk["revision"]
    before = output.read_bytes()
    def jump(row,column,direction,expected,edits=None):
        result = command("read",output,sheet=sheet,row=row,column=column,navigate=direction,
                         revision=version,edits=edits or [])
        r,c = expected
        assert result["selection"] == dict(sheet=sheet,row=r,column=c,bottom=r,right=c)
        assert result["revision"] == version
        assert result["row"] <= r < result["row"]+len(result["cells"])
        assert result["column"] <= c < result["column"]+len(result["cells"][0])
    jump(1,1,"end",(29,13))
    jump(1,12,"down",(28,12))
    jump(28,12,"right",(28,13))
    jump(29,13,"up",(28,13))
    jump(29,13,"down",(1048576,13))
    jump(28,12,"left",(28,1))
    draft_edge = [dict(sheet=sheet,row=30,column=13,input='=""'),
                  dict(sheet=sheet,row=100,column=1,input="0"),
                  dict(sheet=sheet,row=28,column=20,input="FALSE")]
    jump(28,13,"down",(30,13),draft_edge)
    jump(28,13,"right",(28,20),draft_edge)
    jump(29,13,"end",(100,20),draft_edge)
    jump(100,20,"home",(1,1),draft_edge)
    if source == "-":
        start = dict(sheet=sheet,row=28,column=12,navigate="down")
        command("read",output,**start,go_to="A1",fail=True)
        command("read",output,**start,copy_range=area,fail=True)
        command("read",output,**start,revision="old",fail=True)
        command("read",output,navigate="left",fail=True)
        command("read",output,**dict(start,row=0),fail=True)
        command("read",output,**dict(start,navigate="diagonal"),fail=True)
        command("update",output,**start,revision=version,fail=True)
    summary = command("read",output,summary_range=area,revision=version)
    assert summary["revision"] == version and summary["selection"] == area
    assert "cells" not in summary and "tsv" not in summary
    assert summary["summary"] == dict(count=4,numbers=3,sum=84,average=28,min=12,max=42)
    assert summary["quartiles"] == dict(q1=21,median=30,q3=36)
    assert summary["percentiles"] == dict(p90=39.6,p95=40.8,p99=41.76)
    assert abs(summary["variance"]["population"]-152) < 1e-10
    assert summary["percentiles"] == dict(p90=39.6,p95=40.8,p99=41.76)
    assert abs(summary["variance"]["sample"]-228) < 1e-10
    assert abs(summary["deviation"]["population"] - 152**0.5) < 1e-12
    assert abs(summary["deviation"]["sample"] - 228**0.5) < 1e-12
    changed = command("read",output,summary_range=area,revision=version,
                      edits=[dict(sheet=sheet,row=28,column=12,input="-12")])
    assert changed["quartiles"] == dict(q1=3,median=18,q3=24)
    assert abs(changed["variance"]["sample"]-468) < 1e-10
    assert changed["summary"] == dict(count=4,numbers=3,sum=36,average=12,min=-12,max=30)
    for ref,bounds in [("$M:l",(1,12,1048576,13)),("29:$28",(28,1,29,16384))]:
        location = command("read",output,go_to="'矩形貼上測試'!"+ref)
        rect = location["selection"]
        assert rect == dict(sheet=sheet,row=bounds[0],column=bounds[1],bottom=bounds[2],right=bounds[3])
        assert command("read",output,summary_range=rect)["summary"] == summary["summary"]
        command("read",output,copy_range=rect,fail=True)
    full = dict(sheet=sheet,row=1,column=1,bottom=1048576,right=16384)
    whole = command("read",output,summary_range=full)
    assert whole["summary"] == summary["summary"]
    assert whole["blanks"] == 1048576*16384-4
    text = command("read",output,summary_range=dict(area,row=29,right=12))
    assert text["summary"] == dict(count=1,numbers=0,sum=0,average=None,min=None,max=None)
    assert text["quartiles"] == dict(q1=None,median=None,q3=None)
    assert text["percentiles"] == dict(p90=None,p95=None,p99=None)
    assert text["deviation"] == text["variance"] == dict(population=None,sample=None)
    if source == "-":
        command("update",output,summary_range=area,revision=version,fail=True)
        command("read",output,summary_range=area,revision="old",fail=True)
        command("read",output,summary_range=area,copy_range=area,fail=True)
        command("read",output,summary_range=dict(area,right=16385),fail=True)
        command("read",output,summary_range=area,sheet=0,fail=True)
    assert output.read_bytes() == before
    copied = command("read", output, copy_range=area, revision=version)
    assert copied["revision"] == version and (copied["rows"], copied["columns"]) == (2, 2)
    assert copied["tsv"] == '12\t30\n"北\t區"\t=L28+M28'
    assert copied["origin"] == dict(sheet=sheet,row=28,column=12,text=[2])
    shown = command("read", output, copy_range=dict(area, display=True))
    assert "origin" not in shown
    assert shown["tsv"] == '12\t30\n"北\t區"\t42'
    repeated = command("read", output, revision=version, sheet=sheet, row=30, column=12,
                       paste=dict(table,row=30,tsv=copied["tsv"]))
    assert repeated["cells"][1][0]["input"] == "北\t區"
    assert repeated["cells"][1][1]["display"] == "42"
    assert repeated["cells"][1][1]["input"] == "=L28+M28"
    external = output.with_name(output.stem+"-外部.xlsx")
    assert command("save",output,external,revision=version,
                   paste=dict(sheet=sheet,row=28,column=12,values_only=True,tsv="=1+2\t00123\n-2.5\t42"))["saved"]
    readback = command("read",external,sheet=sheet,row=28,column=12)["cells"]
    assert readback[0][0]["formula"] is False and readback[0][1]["display"]=="00123"
    assert readback[1][0]["display"]=="-2.5" and readback[1][1]["input"]=="42"
    snapshot = command("read", output, revision=version, copy_range=dict(area,include_values=True))
    target = output.with_name(output.stem+"-值.xlsx")
    assert command("save",output,target,revision=version,
                   paste=dict(snapshot["values"],sheet=sheet,row=30,column=14))["saved"]
    cell = command("read",target,sheet=sheet,row=31,column=15)["cells"][0][0]
    assert cell["input"] == cell["display"] == "42"
    shifted = dict(table, row=30, column=14, tsv=copied["tsv"], origin=copied["origin"])
    shifted_page = command("read", output, revision=version, sheet=sheet, row=30, column=14, paste=shifted)
    assert shifted_page["cells"][1][1]["input"] == "=N30+O30"
    assert shifted_page["cells"][1][1]["formula"] is True
    assert shifted_page["cells"][1][1]["display"] == "42"
    assert shifted_page["pasted"]["changes"][-1]["after"] == "=N30+O30"
    saved_copy = output.with_name(output.stem + "-偏移.xlsx")
    assert command("save", output, saved_copy, revision=version, paste=shifted)["saved"]
    assert command("read", saved_copy, sheet=sheet,row=31,column=15)["cells"][0][0]["input"] == "=N30+O30"
    # 用未儲存的值與公式作來源，向下跨頁後再從另存檔向右填滿。
    fill = dict(sheet=sheet, row=28, column=12, bottom=31, right=13, direction="down")
    seeds = [dict(sheet=sheet,row=28,column=13,input="=L28+$L$28")]
    down = command("read", output, revision=version, sheet=sheet,row=28,column=12,edits=seeds,fill=fill)
    assert len(down["filled"]["changes"]) == 6
    assert down["cells"][3][1]["input"] == "=L31+$L$28"
    assert down["cells"][3][1]["display"] == "24"
    filled = output.with_name(output.stem + "-填滿.xlsx")
    assert command("save", output, filled, revision=version, edits=seeds, fill=fill)["saved"]
    revision = command("read",filled)["revision"]
    right = dict(fill, column=13,right=15,direction="right")
    assert command("update",filled, revision=revision,fill=right)["saved"]
    last = command("read",filled, sheet=sheet,row=31,column=15)["cells"][0][0]
    assert last["input"] == "=N31+$L$28" and last["display"] == "48"
    command("update",filled,revision=revision,fill=right,fail=True)
    # 從末列向上跨頁，並驗證單列／單欄以選區外側的儲存格為來源。
    up = dict(fill, row=26, direction="up")
    request = dict(sheet=sheet,row=26,column=12,revision=command("read",filled)["revision"])
    page = command("read",filled,**request,fill=up)
    assert page["cells"][0][1]["input"] == "=L26+$L$28"
    assert page["cells"][0][1]["display"] == "24"
    assert all(c["row"] < 31 for c in page["filled"]["changes"])
    assert command("update",filled,**request,fill=up)["saved"]
    request["revision"] = command("read",filled)["revision"]
    left = dict(up,column=10,right=13,direction="left")
    page = command("read",filled,**request,fill=left)
    assert page["cells"][0][0]["input"] == "=K26+$L$28"
    assert all(c["column"] < 13 for c in page["filled"]["changes"])
    for area1,expected in [(dict(up,row=25,bottom=25),"=L25+$L$28"),
                           (dict(left,column=12,right=12),"=K26+$L$28")]:
        result = command("read",filled,**request,fill=area1)
        assert expected in [c["after"] for c in result["filled"]["changes"]]
    for bad in [dict(fill,row=1,bottom=1),dict(right,column=1,right=1),
                dict(fill,bottom=1048576),dict(fill,direction="diagonal"),dict(fill,right=11),
                dict(fill,direction="up",row=1048576,bottom=1048576),
                dict(fill,direction="left",column=16384,right=16384)]:
        command("update",output,revision=version,fill=bad,fail=True)
    command("update",output,revision=version,fill=fill,paste=table,fail=True)
    command("read",output,revision=version,fill=fill,copy_range=area,fail=True)
    command("update",output,fill=fill,fail=True)
    assert output.read_bytes()==before
    for invalid in [dict(sheet=sheet,row=0,column=1), dict(sheet=999,row=1,column=1),
                    dict(sheet=sheet,row=1048576,column=1)]:
        command("update", output, revision=version, paste=dict(shifted,origin=invalid), fail=True)
    for bad in [dict(area,bottom=27),dict(area,right=16385),dict(area,sheet=999),
                dict(area,bottom=1048576,right=16384)]:
        command("read", output, copy_range=bad, fail=True)
    command("update", output, copy_range=area, revision=version, fail=True)
    command("read", output, copy_range=area, paste=table, revision=version, fail=True)
    assert output.read_bytes() == before
    for invalid in (dict(table, tsv='1\t2\n3'), dict(table, row=1048576), dict(table, column=16384),
                    dict(table, tsv='"bad'), dict(table, tsv="\t"*2048)):
        command("update", output, revision=version, paste=invalid, fail=True)
        assert output.read_bytes() == before
    command("update", output, paste=table, fail=True)
    assert output.read_bytes() == before
    assert command("update", output, revision=version, paste=dict(table, tsv="9\t\n\t=L28+M28"))["saved"]
    updated = command("read", output, sheet=sheet, row=28, column=12)
    assert updated["cells"][0][1]["input"] == updated["cells"][1][0]["input"] == ""
    assert updated["cells"][1][1]["display"] == "9"
    command("update", output, revision=version, paste=table, fail=True)
    command("read", output, revision=version, copy_range=area, fail=True)
    assert updated["revision"] == command("read", output)["revision"]
    with ZipFile(output) as archive:
        assert archive.testzip() is None


def gaps_cases(folder):
    file = folder / "空白填滿.xlsx"
    command("save", "-", file)
    before = file.read_bytes()
    version = command("read", file)["revision"]
    for direction, (dr, dc) in dict(down=(1,0), up=(-1,0), right=(0,1), left=(0,-1)).items():
        r, c = 1+5*(dr<0), 1+5*(dc<0)
        area = dict(sheet=0, row=1, column=1, bottom=6 if dr else 2,
                    right=6 if dc else 2, direction=direction, blanks_only=True)
        edits = [dict(sheet=0,row=r+dr*i+abs(dc)*j,column=c+dc*i+abs(dr)*j,input=value)
                 for j, lane in enumerate([[(0,"12"),(2,"0"),(4,'=""')],[(2,"北"),(4,"南")]])
                 for i,value in lane]
        request = dict(revision=version, edits=edits, fill=area)
        preview = command("read",file,**request)
        assert len(preview["filled"]["changes"]) == 5, preview["filled"]
        for lane, expected in enumerate([["12","12","0","0",'=""','=""'],["","","北","北","南","南"]]):
            values = [preview["cells"][r-1+dr*i+abs(dc)*lane][c-1+dc*i+abs(dr)*lane]["input"] for i in range(6)]
            assert values == expected, (direction,values)
    command("update",file,revision=version,fill=dict(area,series=True),edits=edits,fail=True)
    assert file.read_bytes() == before
    command("update",file,**request)
    assert command("read",file)["cells"][0][2]["input"] == "0"
    command("update",file,fail=True,**request)
    print("四向只填空白、空字串公式、跳過起始空白與寫回通過")


def series_cases(folder):
    file = folder / "數列.xlsx"
    command("save", "-", file)
    before = file.read_bytes()
    version = command("read", file)["revision"]
    for direction, (dr, dc) in dict(down=(1,0), up=(-1,0), right=(0,1), left=(0,-1)).items():
        r, c = 1 + 4 * (dr < 0), 1 + 4 * (dc < 0)
        area = dict(sheet=0, row=1, column=1, bottom=5 if dr else 2,
                    right=5 if dc else 2, direction=direction, series=True)
        edits = [dict(sheet=0, row=r+dr*i+abs(dc)*j, column=c+dc*i+abs(dr)*j, input=value)
                 for j, pair in enumerate([["0.1","0.2"],["3","1"]]) for i, value in enumerate(pair)]
        request = dict(revision=version, edits=edits, fill=area)
        preview = command("read",file,**request)
        assert len(preview["filled"]["changes"]) == 6
        for lane, expected in enumerate([["0.1","0.2","0.3","0.4","0.5"],["3","1","-1","-3","-5"]]):
            values = [preview["cells"][r-1+dr*i+abs(dc)*lane][c-1+dc*i+abs(dr)*lane]["input"] for i in range(5)]
            assert values == expected, (direction,values)
        for bad in ["'01", "=1+2", "", "TRUE"]:
            command("update",file,revision=version,fill=area,edits=edits[:-1]+[dict(edits[-1],input=bad)],fail=True)
            assert file.read_bytes() == before
    command("read", file, revision=version, edits=edits, fill=dict(area,column=4),fail=True)
    saved = command("update",file,**request)
    assert command("read",file)["cells"][1][0]["input"] == "-5"
    assert saved["revision"] != version
    command("update",file,fail=True,**request)
    print("等差數列四向、多欄、小數、來源驗證與原檔保護通過")


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        folder = Path(directory)
        gaps_cases(folder)
        series_cases(folder)
        manager_cases(folder)
        named_cases(folder)
        replacement_cases(folder)
        imported_text(folder)
        transpose_cases(folder)
        external_values(folder)
        calculated_values(folder)
        summary_formulas(folder)
        formula_cases()
        verify("-", folder / "合成.xlsx")
        for index, path in enumerate(sys.argv[2:]):
            verify(Path(path).resolve(), folder / f"副本{index}.xlsx")
        print("試算表範圍複製、相對公式偏移、四向填滿、貼上、跨頁公式、空欄、另存、寫回及錯誤保護通過，另測既有樣本", len(sys.argv)-2, "份")
