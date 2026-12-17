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
    path = Path(folder) / "titles.pptx"
    office(sys.argv[1], "save", "pptx", path, request=dict(append=["章 10", "章 ２", "章 2", "尾頁"],
           edits=[dict(part=1, id="slide/1/1/1", before="", text="封面")]))
    original, others = path.read_bytes(), untouched(path)
    revision = mcp("office_read", path)["revision"]
    span = dict(start=2, count=3)
    for invalid in [dict(slide_sort=dict(start=4,count=3)), dict(slide_sort=dict(start=1,count=1)),
                    dict(slide_sort=span, slide_reverse=span), dict(slide_sort=span, slide_move=dict(**span,to=1))]:
        try:
            office(sys.argv[1], "update", path, request=dict(revision=revision, **invalid))
        except RuntimeError:
            continue
        raise AssertionError(invalid)
    selected = dict(pages=[4, 2], direction="title_asc")
    preview = mcp("office_read", path, revision=revision, slide_step=selected, part=2, preview=True, page=2)
    assert preview["slide_order"] == [1,4,3,2,5] and preview["blocks"][0]["text"] == "章 2"
    assert preview["preview"]["page"] == 2 and path.read_bytes() == original
    back = office(sys.argv[1], "read", path, request=dict(revision=revision, slide_order=preview["slide_order"],
                  slide_step=dict(pages=[2,4], direction="title_desc")))
    assert back["slide_order"] == [1,2,3,4,5]
    copy = path.with_name("selected.pptx")
    assert office(sys.argv[1], "save", path, copy, request=dict(revision=revision, slide_step=selected))["saved"]
    assert untouched(copy) == others and path.read_bytes() == original
    assert office(sys.argv[1], "read", copy, request=dict(part=3))["blocks"][0]["text"] == "章 ２"
    assert office(sys.argv[1], "read", copy, request=dict(part=4))["blocks"][0]["text"] == "章 10"
    print("非連續標題排序、還原草稿、另存與保留未選頁通過")
    draft = mcp("office_read", path, revision=revision, slide_sort=span, part=2, preview=True, page=2)
    assert draft["slide_order"] == [1,3,4,2,5] and draft["blocks"][0]["text"] == "章 ２", draft.get("slide_order")
    assert draft["preview"]["page"] == 2 and path.read_bytes() == original
    merged = office(sys.argv[1], "read", path, request=dict(revision=revision, slide_order=[1,4,3,2,5],
                    slide_sort=dict(**span, descending=True)))
    assert merged["slide_order"] == [1,2,4,3,5]
    assert mcp("office_update", path, revision=revision, slide_sort=span)["saved"]
    assert untouched(path) == others
    assert office(sys.argv[1], "read", path, request=dict(part=4))["blocks"][0]["text"] == "章 10"
    print("標題自然排序、同值穩定性、局部升降冪、預覽與 MCP 儲存通過")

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
    for move in [dict(start=1,count=2,to=3), dict(start=3,count=2,to=1), dict(start=1,count=0,to=2)]:
        try:
            office(sys.argv[1], "update", path, request=dict(revision=revision, slide_move=move))
        except RuntimeError:
            continue
        raise AssertionError(move)
    for extra in [dict(slide_reverse=dict(start=0,count=2)),
                  dict(slide_reverse=dict(start=1,count=1)),
                  dict(slide_reverse=dict(start=3,count=2)),
                  dict(slide_reverse=dict(start=1,count=3),slide_order=[1,2,3]),
                  dict(slide_reverse=dict(start=1,count=3),slide_move=dict(start=1,count=2,to=2))]:
        try:
            office(sys.argv[1], "update", path, request=dict(revision=revision, **extra))
        except RuntimeError:
            continue
        raise AssertionError(extra)
    flipped = path.with_name("flipped.pptx")
    span = dict(revision=revision, slide_reverse=dict(start=2,count=2))
    assert mcp("office_read", path, **span, part=2)["blocks"][0]["text"] == "C"
    office(sys.argv[1], "save", path, flipped, request=span)
    assert path.read_bytes() == original and untouched(flipped) == others
    assert [office(sys.argv[1], "read", flipped, request=dict(part=i))["blocks"][0]["text"]
            for i in (1, 2, 3)] == ["A", "C", "B"]
    rev = mcp("office_read", flipped)["revision"]
    assert mcp("office_update", flipped, revision=rev, slide_reverse=dict(start=1,count=3))["saved"]
    assert mcp("office_read", flipped)["blocks"][0]["text"] == "B"
    assert untouched(flipped) == others
    group = dict(revision=revision, slide_move=dict(start=1,count=2,to=2))
    assert mcp("office_read", path, **group, part=2)["blocks"][0]["text"] == "A"
    assert path.read_bytes() == original
    copy = path.with_name("group.pptx")
    office(sys.argv[1], "save", path, copy, request=group)
    assert untouched(copy) == others
    assert [office(sys.argv[1], "read", copy, request=dict(part=i))["blocks"][0]["text"]
            for i in (1, 2, 3)] == ["C", "A", "B"]
    reverse = dict(revision=mcp("office_read", copy)["revision"], slide_move=dict(start=2,count=2,to=1))
    assert mcp("office_update", copy, **reverse)["saved"]
    assert mcp("office_read", copy)["blocks"][0]["text"] == "A"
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
    print("CLI 與 MCP 反轉、重排、預覽、原檔更新、元件保留、追加、無效排列拒絕通過")

with TemporaryDirectory() as folder:
    path = Path(folder) / "step.pptx"
    office(sys.argv[1], "save", "pptx", path, request=dict(append=list("BCDEF"),
           edits=[dict(part=1, id="slide/1/1/1", before="", text="A")]))
    original, others = path.read_bytes(), untouched(path)
    revision = mcp("office_read", path)["revision"]
    step = dict(pages=[5, 2, 1, 4], direction="up")
    for bad in [dict(pages=[1], direction="title_asc"), dict(pages=[2,7], direction="title_desc"),
                dict(pages=[], direction="up"), dict(pages=[1, 1], direction="down"),
                dict(pages=[4], direction="reverse"), dict(pages=[7], direction="up"), dict(pages=[2], direction="left")]:
        try:
            office(sys.argv[1], "read", path, request=dict(revision=revision, slide_step=bad))
        except RuntimeError:
            continue
        raise AssertionError(bad)
    draft = mcp("office_read", path, revision=revision, slide_step=step, part=3, preview=True, page=3)
    assert draft["slide_order"] == [1,2,4,5,3,6] and draft["blocks"][0]["text"] == "D"
    assert draft["preview"]["page"] == 3 and path.read_bytes() == original
    # 重排草稿中不同位置的文字、物件座標、首批段落與圖像須逐頁一致。
    common = dict(revision=revision, slide_order=draft["slide_order"], preview=True)
    batch = mcp("office_read", path, part=3, page=3, preview_pages=[6, 1, 4], **common)
    assert [row["part"] for row in batch["preview_pages"]] == [6, 1, 4]
    for row in batch["preview_pages"]:
        number = row["part"]
        single = office(sys.argv[1], "read", path, request=dict(part=number, page=number, **common))
        assert row == single, number
    for invalid in ([3], [0], [1, 1], [1, 2, 4, 5]):
        try:
            office(sys.argv[1], "read", path, request=dict(part=3, page=3, preview_pages=invalid, **common))
        except RuntimeError:
            continue
        raise AssertionError(invalid)
    partial = mcp("office_read", path, part=2, page=2, preview_pages=[7, 3], **common)
    assert partial["preview"]["page"] == 2 and [item["part"] for item in partial["preview_pages"]] == [3]
    assert path.read_bytes() == original
    print("批次預覽、草稿順序、逐頁核對與缺頁處理通過")
    next_step = dict(pages=[1, 3, 4, 6], direction="down")
    second = office(sys.argv[1], "read", path, request=dict(revision=revision,
                    slide_order=draft["slide_order"], slide_step=next_step))
    assert second["slide_order"] == [2,1,3,4,5,6]
    swap = dict(pages=[5, 2], direction="reverse")
    swapped = mcp("office_read", path, revision=revision, slide_order=second["slide_order"], slide_step=swap)
    assert swapped["slide_order"] == [2,5,3,4,1,6] and path.read_bytes() == original
    assert mcp("office_update", path, revision=revision, slide_step=step)["saved"]
    assert untouched(path) == others
    assert mcp("office_read", path, part=3)["blocks"][0]["text"] == "D"
    print("不連續投影片逐段移動、首尾邊界、套用草稿、預覽與重新開啟通過")

    revision = mcp("office_read", path)["revision"]
    assert mcp("office_update", path, revision=revision, slide_step=swap)["saved"]
    assert untouched(path) == others
    for part, expected in enumerate("ACDEBF", 1):
        assert mcp("office_read", path, part=part)["blocks"][0]["text"] == expected
    print("反轉所選投影片、保留未選頁、草稿與存檔重開通過")

    word = Path(folder) / "跨頁.docx"
    office(sys.argv[1], "save", "docx", word, request=dict(append=[str(i) for i in range(100)]))
    pages = mcp("office_read", word, part=1, preview=True, page=2, preview_pages=[1, 999])
    assert [item["preview"]["page"] for item in pages["preview_pages"]] == [1]
    assert pages["preview_pages"][0]["revision"] == pages["revision"]
    print("Word MCP 反向預覽與略過缺頁通過")
