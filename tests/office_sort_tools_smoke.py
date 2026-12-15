"""確認查詢工具路由，以及排序草稿可直接匯出 PDF。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from office_slide_shapes_smoke import office

binary = sys.argv[1]
for phrase, expected in [("Word段落排序","office_read"), ("段落排序另存新檔","office_save"),
                         ("更新Word段落排序","office_update")]:
    data = subprocess.check_output([binary,"--find-tools",phrase,"--limit","1","--json"])
    found = json.loads(data)["matches"][0]["tool"]["name"]
    assert found == expected, (phrase, found)
    print(phrase, found, flush=True)

with TemporaryDirectory() as tmp:
    source = Path(tmp)/"original.docx"
    pdf = Path(tmp)/"sorted.pdf"
    saved = office(binary,"save","docx",source,request=dict(
        edits=[dict(part=1,id="body/1",before="",text="Item10")],append=["Item2","Item1"]))
    original = source.read_bytes()
    office(binary,"pdf",source,pdf,request=dict(revision=saved["revision"],paragraph_sort=dict(start=1,count=3)))
    text = subprocess.check_output(["pdftotext",str(pdf),"-"],text=True)
    assert text.split() == ["Item1","Item2","Item10"], text
    assert source.read_bytes() == original
    print("PDF 使用排序草稿，DOCX 原件未變更")
