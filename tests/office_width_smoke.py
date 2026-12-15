"""以正式文件引擎檢查全半形搜尋、分頁、取代與 MCP。"""
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from office_slide_shapes_smoke import office


def mcp_read(path, request):
    params = dict(name="office_read", arguments=dict(path=str(path), request=json.dumps(request)))
    rows = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=params)]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in rows)
    result = subprocess.check_output([sys.argv[1], "--mcp", "--allow", "office_read"],
                                     input=data, text=True, timeout=55)
    reply = json.loads(result.splitlines()[-1])["result"]
    assert not reply["isError"], reply
    return reply["structuredContent"]


binary = sys.argv[1]
with TemporaryDirectory() as root:
    for kind, ident in [("docx", "body/1"), ("pptx", "slide/1/1/1")]:
        path = Path(root) / ("width." + kind)
        text = "😀 ＡＢＣ－１２３ aBc-1２3 ABC-1234　［Ａ］　Ｘ"
        edit = dict(part=1, id=ident, before="", text=text, marks=[dict(start=2, end=9, bold=True)])
        assert office(binary, "save", kind, path, request=dict(edits=[edit]))["saved"]
        def read(**options):
            return office(binary, "read", path, request=dict(search=options))
        options = dict(query="ABC-123", whole_word=True)
        assert not read(**options)["matches"]
        first = read(**options, ignore_width=True, limit=1)
        match, = first["matches"]
        assert (match["matched"], match["start"], match["end"]) == ("ＡＢＣ－１２３", 3, 10)
        cursor = first["next_cursor"]
        assert cursor
        second = mcp_read(path, dict(revision=first["revision"], search=dict(**options, ignore_width=True, cursor=cursor)))
        assert [hit["matched"] for hit in second["matches"]] == ["aBc-1２3"]
        try:
            office(binary, "read", path, request=dict(revision=first["revision"], search=dict(**options, cursor=cursor)))
        except RuntimeError as error:
            assert "重新搜尋" in str(error), error
        else:
            raise AssertionError("變更全半形選項後，舊游標應失效")
        assert len(read(**options, case_sensitive=True, ignore_width=True)["matches"]) == 1
        assert read(query="[A] X", ignore_width=True)["matches"][0]["matched"] == "［Ａ］　Ｘ"
        plan = read(query="ＡＢＣ－１２３", whole_word=True, ignore_width=True, replace_all="新值")
        assert plan["count"] == 2
        assert office(binary, "update", path, request=dict(revision=plan["revision"], edits=plan["edits"]))["saved"]
        block = office(binary, "read", path)["blocks"][0]
        assert block["text"] == "😀 新值 新值 ABC-1234　［Ａ］　Ｘ", block
        assert any(mark.get("bold") and mark["start"] <= 2 < mark["end"] for mark in block["marks"]), block
        print(kind, "搜尋、游標、MCP 與取代格式通過", flush=True)
