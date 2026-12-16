"""檢查 DOCX 分頁草稿的實際 PDF 頁面，以及無效請求不改原檔。"""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from office_slide_shapes_smoke import office

binary = sys.argv[1]
with TemporaryDirectory() as root:
    source = Path(root) / "report.docx"
    saved = office(binary, "save", "docx", source, request=dict(
        edits=[dict(part=1, id="body/1", before="", text="Introduction")], append=["Chapter"]))
    original = source.read_bytes()
    edit = dict(part=1, id="body/2", before="Chapter", text="Chapter")
    for mode in ("off", "on"):
        pdf = Path(root) / (mode + ".pdf")
        office(binary, "pdf", source, pdf, request=dict(
            revision=saved["revision"], edits=[dict(edit, pageBreakBefore=mode)]))
        text = subprocess.check_output(["pdftotext", str(pdf), "-"], text=True)
        pages = [page.split() for page in text.split("\f") if page.strip()]
        assert pages == ([["Introduction"], ["Chapter"]] if mode == "on" else [["Introduction", "Chapter"]]), pages
    for invalid in [dict(edit, keepLines="auto"), dict(edit, id="body/2/1", keepNext="on")]:
        try:
            office(binary, "update", source, request=dict(revision=saved["revision"], edits=[invalid]))
        except RuntimeError as error:
            assert "分頁設定" in str(error), error
        else:
            raise AssertionError(invalid)
    assert source.read_bytes() == original
    print("DOCX 段前分頁關閉時一頁、開啟時兩頁，無效請求被拒絕，原檔未變更")
