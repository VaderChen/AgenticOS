"""用實際桌面引擎輸出三種文件，另以 Poppler 檢查結果。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


def invoke(*args, body=None, reject=False):
    cmd = [sys.argv[1], *args]
    if body is not None:
        cmd.append("--stdin")
    p = subprocess.run(cmd, input=json.dumps(body), capture_output=True, text=True, timeout=90)
    if reject:
        assert p.returncode != 0, p.stdout
        return
    assert p.returncode == 0, p.stderr
    return json.loads(p.stdout)


def check(folder, ext):
    sheet = ext == "xlsx"
    cli = "--spreadsheet" if sheet else "--office"
    source = folder / ("原始." + ext)
    output = folder / (ext + ".pdf")
    def edit(value):
        if sheet:
            return {"sheet": 0, "row": 1, "column": 1, "input": value}
        return {"part": 1, "id": "body/1" if ext == "docx" else "slide/1/1/1", "before": "", "text": value}
    result = invoke(cli, "save", "-" if sheet else ext, source, body={"edits": [edit("Original")]})
    original = source.read_bytes()
    change = edit("=6*7" if sheet else "Draft")
    if not sheet:
        change["before"] = "Original"
    body = {"revision": result["revision"], "edits": [change]}
    if ext == "pptx":
        body["append"] = ["Another"]
    invoke(cli, "pdf", source, output, body=dict(body, revision="stale"), reject=True)
    assert not output.exists()
    result = invoke(cli, "pdf", source, output, body=body)
    assert result["exported"] and result["format"] == "pdf" and not result.get("saved")
    pdf = output.read_bytes()
    info = subprocess.check_output(["pdfinfo", output], text=True)
    text = subprocess.check_output(["pdftotext", output, "-"], text=True)
    assert ("42" if sheet else "Draft") in text and "Original" not in text, text
    if ext == "pptx":
        assert int(info.split("Pages:")[1].split()[0]) == 2 and "Another" in text
    selected = folder / (ext + "-selected.pdf")
    page = "2" if ext == "pptx" else "1"
    invoke(cli, "pdf", source, selected, body=dict(body, pdf_pages=page))
    content = subprocess.check_output(["pdftotext", selected, "-"], text=True)
    assert ("42" if sheet else "Another" if ext == "pptx" else "Draft") in content, content
    if ext == "pptx":
        assert "Draft" not in content
    multi = folder / (ext + "-multiple.pdf")
    labels = ["Draft", "Omitted", "Third", "Fourth", "Skipped", "Sixth"]
    multi_source = source
    request = {"pdf_pages": "1， 3 - 4、6"}
    if sheet:
        request.update(revision=body["revision"],
                       sheet_ops=[dict(op="add", name=f"Page{i}") for i in range(2, 7)],
                       edits=[dict(edit(label), sheet=i) for i, label in enumerate(labels)])
    elif ext == "docx":
        multi_source = folder / "six.docx"
        with zipfile.ZipFile(source) as src, zipfile.ZipFile(multi_source, "w") as dst:
            for member in src.infolist():
                data = src.read(member)
                if member.filename == "word/document.xml":
                    assert data.count(b"Original") == 1
                    pages = '</w:t><w:br w:type="page"/><w:t>'.join(labels)
                    data = data.replace(b"Original", pages.encode())
                dst.writestr(member, data)
    else:
        request.update(body, append=labels[1:])
    invoke(cli, "pdf", multi_source, multi, body=request)
    content = subprocess.check_output(["pdftotext", multi, "-"], text=True)
    pages = [p.strip() for p in content.split("\f") if p.strip()]
    assert len(pages) == 4 and all(labels[index] in page for index, page in zip((0, 2, 3, 5), pages)), content
    assert "Omitted" not in content and "Skipped" not in content
    for spec in ("0", "5-3", "1,1", "1-2,2", "2,1", ",1", "1,", "1,,2", "1,999", "1-9", "999"):
        invalid = folder / (ext + "-invalid.pdf")
        invoke(cli, "pdf", source, invalid, body=dict(body, pdf_pages=spec), reject=True)
        assert not invalid.exists()
    invoke(cli, "read", source, body={"pdf_pages": "1"}, reject=True)
    invoke(cli, "pdf", source, output, reject=True)
    assert output.read_bytes() == pdf and source.read_bytes() == original
    print(ext, "匯出與原檔保護通過", flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        for kind in ("docx", "pptx", "xlsx"):
            check(Path(tmp), kind)
