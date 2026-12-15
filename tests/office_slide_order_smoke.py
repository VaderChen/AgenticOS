"""用實際 CLI、MCP、LibreOffice 驗證簡報重排與原件保留。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from office_slide_shapes_smoke import office


def mcp(tool, path, **request):
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),
                dict(id=2, method="tools/call", params=dict(name=tool, arguments=dict(
                    path=str(path), request=json.dumps(request))))]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in messages)
    output = subprocess.check_output([sys.argv[1], "--mcp", "--allow", tool], input=data, text=True, timeout=55)
    reply = json.loads(output.splitlines()[-1])["result"]
    assert not reply["isError"], reply
    return reply["structuredContent"]


def untouched(path):
    with ZipFile(path) as archive:
        return {name: archive.read(name) for name in archive.namelist() if name != "ppt/presentation.xml"}


with TemporaryDirectory() as folder:
    path = Path(folder) / "order.pptx"
    office(sys.argv[1], "save", "pptx", path, request=dict(append=["B", "C"],
           edits=[dict(part=1, id="slide/1/1/1", before="", text="A")]))
    original, others = path.read_bytes(), untouched(path)
    revision = mcp("office_read", path)["revision"]
    for invalid in [[3, 3, 1], [1, 2], [0, 1, 2]]:
        try:
            office(sys.argv[1], "update", path, request=dict(revision=revision, slide_order=invalid))
        except RuntimeError:
            continue
        raise AssertionError(invalid)
    draft = dict(revision=revision, slide_order=[3, 1, 2])
    first = mcp("office_read", path, **draft, preview=True, page=1)
    assert first["blocks"][0]["text"] == "C" and first["preview"]["page"] == 1
    assert path.read_bytes() == original
    assert mcp("office_update", path, **draft)["saved"]
    assert untouched(path) == others
    pages = [office(sys.argv[1], "read", path, request=dict(part=i)) for i in (1, 2, 3)]
    assert [p["blocks"][0]["text"] for p in pages] == ["C", "A", "B"]
    later = mcp("office_read", path, revision=pages[0]["revision"], slide_order=[2, 3, 1],
                append=["D"], part=4)
    assert later["blocks"][0]["text"] == "D" and later["parts"] == 4
    print("CLI 與 MCP 重排、預覽、原檔更新、元件保留、追加、無效排列拒絕通過")
