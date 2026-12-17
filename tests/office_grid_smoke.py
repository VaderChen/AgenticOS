"""檢查格線排列的空間不足、錯誤識別碼、版本保護及邊緣定位。"""
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
from office_object_smoke import call
from office_slide_shapes_smoke import office

binary = sys.argv[1]
with TemporaryDirectory() as directory:
    path = Path(directory) / "格線.pptx"
    shapes = [dict(part=1, id=i, x=0, y=0, w=6000000, h=600000,
                   insert_shape="rect", fill="#008080") for i in range(100, 103)]
    office(binary, "save", "pptx", path, request=dict(slide_objects=shapes))
    source = path.read_bytes()
    current = office(binary, "read", path, request=dict(part=1))
    grid = dict(part=1, ids=[102, 100, 101], columns=1)
    request = dict(part=1, revision=current["revision"], slide_grid=grid)
    spread = dict(part=1, ids=[102, 100, 101], axis="y")
    full = dict(part=1, revision=current["revision"], slide_spread=spread)
    for invalid in [dict(slide_spread=dict(spread,axis="x")), dict(slide_spread=dict(spread,axis="both")),
                    dict(slide_spread=dict(spread,ids=[100,100])), dict(slide_spread=dict(spread,ids=[100,999])),
                    dict(slide_grid=grid), dict(slide_mirror=spread), dict(slide_objects=shapes)]:
        try:
            office(binary, "update", path, request=dict(full, **invalid))
        except RuntimeError:
            assert path.read_bytes() == source
        else:
            raise AssertionError(invalid)
    preview = office(binary, "read", path, request=full)["slide_geometry"]
    by_id = {o["id"]:o["y"] for o in preview["objects"]}
    assert sorted(spread["ids"], key=by_id.get) == spread["ids"]
    assert path.read_bytes() == source
    for invalid in [dict(gap_emu=-1), dict(gap_emu=0.5), dict(gap_emu=10000000), dict(columns=0), dict(columns=4), dict(columns=3),
                    dict(ids=[100, 100]), dict(ids=[100, 999]), dict(part=2)]:
        try:
            office(binary, "update", path, request=dict(request, slide_grid=dict(grid, **invalid)))
        except RuntimeError:
            assert path.read_bytes() == source
        else:
            raise AssertionError(invalid)
    preview = office(binary, "read", path, request=request)
    assert path.read_bytes() == source
    placed = {o["id"]: o for o in preview["slide_geometry"]["objects"]}
    assert [placed[i]["y"] for i in grid["ids"]] == [0, 672000, 1344000]
    assert all(placed[i]["x"] == 0 and placed[i]["w"] == 6000000 for i in grid["ids"])
    assert office(binary, "update", path, request=request)["saved"]
    saved = path.read_bytes()
    try:
        office(binary, "update", path, request=dict(request, slide_grid=dict(grid, ids=[100,101,102])))
    except RuntimeError:
        assert path.read_bytes() == saved
    else:
        raise AssertionError("過期版本仍可寫入")
    print("格線排列的邊界定位、間距、無效物件、空間不足及版本保護通過")

    path = Path(directory) / "分別設定.pptx"
    office(binary, "save", "pptx", path, request=dict(slide_objects=[dict(o,w=1000000) for o in shapes]))
    source = path.read_bytes()
    revision = office(binary, "read", path, request=dict(part=1))["revision"]
    grid = dict(grid, columns=2)
    for options, dx, dy in [
        (dict(column_gap_emu=0), 0, 72000),
        (dict(gap_emu=36000, row_gap_emu=0), 36000, 0),
        (dict(column_gap_emu=45000, row_gap_emu=126000), 45000, 126000),
    ]:
        request = dict(part=1, revision=revision, slide_grid=dict(grid, **options))
        preview = office(binary, "read", path, request=request)["slide_geometry"]
        placed = {o["id"]: o for o in preview["objects"]}
        assert placed[100]["x"] - placed[102]["x"] == 1000000 + dx
        assert placed[101]["y"] - placed[102]["y"] == 600000 + dy
        assert path.read_bytes() == source
    assert call(binary, "office_update", path, **request)["saved"]
    assert office(binary, "read", path, request=dict(part=1))["slide_geometry"]["objects"] == preview["objects"]
    print("獨立欄距與列距、單軸覆寫、自動間距及 MCP 存檔重開通過")

    current = office(binary, "read", path, request=dict(part=1))
    mirror = dict(part=1, ids=[100, 101], axis="both")
    request = dict(part=1, revision=current["revision"], slide_mirror=mirror)
    source = path.read_bytes()
    for override in [dict(slide_mirror=dict(mirror, ids=[100, 100])),
                     dict(slide_mirror=dict(mirror, ids=[100, 999])),
                     dict(slide_mirror=dict(mirror, axis="z")),
                     dict(slide_grid=grid), dict(slide_objects=shapes)]:
        try:
            office(binary, "update", path, request=dict(request, **override))
        except RuntimeError:
            assert path.read_bytes() == source
        else:
            raise AssertionError("不正確的鏡射設定仍可寫入")
    old = current["slide_geometry"]["objects"]
    preview = call(binary, "office_read", path, **request)["slide_geometry"]["objects"]
    assert path.read_bytes() == source
    assert [o["id"] for o in old] == [o["id"] for o in preview]
    for a, b in zip(old, preview):
        if a["id"] not in mirror["ids"]:
            assert a == b
        else:
            assert (a["x"], a["y"]) != (b["x"], b["y"])
            assert dict(a, x=b["x"], y=b["y"]) == b
    assert call(binary, "office_update", path, **request)["saved"]
    current = office(binary, "read", path, request=dict(part=1))
    assert current["slide_geometry"]["objects"] == preview
    request["revision"] = current["revision"]
    assert office(binary, "read", path, request=request)["slide_geometry"]["objects"] == old
    print("鏡射選區、雙次還原、無效參數、MCP 預覽與寫回通過")

    # 同座標時沿用選取順序，未選取物件完全不動。
    spread = dict(part=1, ids=[101, 100], axis="x")
    full = dict(part=1, revision=current["revision"], slide_spread=spread)
    source = path.read_bytes()
    preview = call(binary, "office_read", path, **full)["slide_geometry"]
    assert path.read_bytes() == source
    before = current["slide_geometry"]["objects"]
    for a, b in zip(before, preview["objects"]):
        assert (dict(a,x=b["x"]) if a["id"] in spread["ids"] else a) == b
    a, b = sorted((o for o in preview["objects"] if o["id"] in spread["ids"]), key=lambda o:o["x"])
    gaps = [a["x"], b["x"]-a["x"]-a["w"], preview["width"]-b["x"]-b["w"]]
    assert min(gaps)>=0 and max(gaps)-min(gaps)<=1
    assert call(binary, "office_update", path, **full)["saved"]
    assert office(binary, "read", path, request=dict(part=1))["slide_geometry"] == preview
    print("整頁等距、同座標順序、雙端留白、衝突拒絕與 MCP 存檔重開通過")

    current = office(binary, "read", path, request=dict(part=1))
    center = dict(part=1, ids=[100, 101], axis="both")
    full = dict(part=1, revision=current["revision"], slide_center=center)
    source = path.read_bytes()
    for override in [dict(slide_center=dict(center, ids=[100, 100])),
                     dict(slide_center=dict(center, ids=[100, 999])),
                     dict(slide_center=dict(center, axis="z")),
                     dict(slide_grid=grid), dict(slide_mirror=mirror),
                     dict(slide_spread=spread), dict(slide_objects=shapes)]:
        try:
            office(binary, "update", path, request=dict(full, **override))
        except RuntimeError:
            assert path.read_bytes() == source
        else:
            raise AssertionError("不正確的置中設定仍可寫入")
    preview = call(binary, "office_read", path, **full)["slide_geometry"]
    assert path.read_bytes() == source
    selected = [r for r in preview["objects"] if r["id"] in center["ids"]]
    for coord, size, extent in [("x","w","width"), ("y","h","height")]:
        low = min(r[coord] for r in selected)
        high = max(r[coord]+r[size] for r in selected)
        assert 0 <= high+low-preview[extent] <= 1
    shifts = set()
    for a, b in zip(current["slide_geometry"]["objects"], preview["objects"]):
        if a["id"] in center["ids"]:
            shifts.add((b["x"]-a["x"], b["y"]-a["y"]))
            assert dict(a, x=b["x"], y=b["y"]) == b
        else:
            assert a == b
    assert len(shifts) == 1
    assert call(binary, "office_update", path, **full)["saved"]
    assert office(binary, "read", path, request=dict(part=1))["slide_geometry"] == preview
    print("整組置中、保留間距、衝突拒絕與 MCP 存檔重開通過")

    current = office(binary, "read", path, request=dict(part=1))
    align = dict(part=1, ids=[101, 100], anchor="bottom-right")
    full = dict(part=1, revision=current["revision"], slide_align=align)
    source = path.read_bytes()
    for override in [dict(slide_align=dict(align, anchor="invalid")),
                     dict(slide_align=dict(align, ids=[100, 100])),
                     dict(slide_align=dict(align, ids=[100, 999])),
                     dict(slide_center=center), dict(slide_grid=grid), dict(slide_mirror=mirror),
                     dict(slide_spread=spread), dict(slide_objects=shapes)]:
        try:
            office(binary, "update", path, request=dict(full, **override))
        except RuntimeError:
            assert path.read_bytes() == source
        else:
            raise AssertionError("錯誤的整組對齊仍可寫入")
    for anchor in ("left", "right", "top", "bottom", "center", "bottom-right"):
        align["anchor"] = anchor
        preview = call(binary, "office_read", path, **full)["slide_geometry"]
        assert path.read_bytes() == source
        group = [r for r in current["slide_geometry"]["objects"] if r["id"] in align["ids"]]
        for coord, size, extent, start, end in [("x","w","width","left","right"), ("y","h","height","top","bottom")]:
            low = min(r[coord] for r in group)
            high = max(r[coord]+r[size] for r in group)
            delta = (-low if start in anchor else preview[extent]-high if end in anchor else
                     (preview[extent]-high-low+1)//2 if anchor=="center" else 0)
            for a, b in zip(current["slide_geometry"]["objects"], preview["objects"], strict=True):
                assert a["id"] == b["id"]
                assert b[coord] == a[coord] + (delta if a["id"] in align["ids"] else 0)
                assert b[size] == a[size]
    assert call(binary, "office_update", path, **full)["saved"]
    assert office(binary, "read", path, request=dict(part=1))["slide_geometry"] == preview
    print("整組靠邊、靠角、置中、保留未選物件、MCP 預覽與存檔重開通過")
