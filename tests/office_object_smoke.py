"""測試實際 PPTX 物件移動、縮放、版本檢查以及其他封裝內容保留。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile
from office_slide_shapes_smoke import office


def call(binary, tool, path, **request):
    rows = [{"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
            {"method": "notifications/initialized"},
            {"id": 2, "method": "tools/call", "params": {"name": tool, "arguments": {
                "path": str(path), "request": json.dumps(request)}}}]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **row)) + "\n" for row in rows)
    reply = subprocess.check_output([binary, "--mcp", "--allow", tool], input=data, text=True, timeout=55)
    result = json.loads(reply.splitlines()[-1])["result"]
    assert not result["isError"], result
    return result["structuredContent"]


def content(path):
    with ZipFile(path) as source:
        return {name: source.read(name) for name in source.namelist()}


def main(binary, root):
    path = root / "canvas.pptx"
    office(binary, "save", "pptx", path, request={"append": ["第二張"]})
    original = content(path)
    page = call(binary, "office_read", path, part=2)
    initial = page["slide_geometry"]["objects"][0]
    revision = page["revision"]
    move = dict(part=2, id=initial["id"], x=360000, y=480000, w=3500000, h=1400000)
    for bad in ([move, move], [dict(move, w=0)], [dict(move, x=90000000)], [dict(move, id=9999)]):
        try:
            office(binary, "update", path, request=dict(revision=revision, slide_objects=bad))
        except RuntimeError:
            continue
        raise AssertionError(bad)
    draft = office(binary, "read", path, request=dict(part=2, page=2, preview=True,
                   revision=revision, slide_objects=[move]))
    assert draft["preview"]["png"]
    assert content(path) == original
    call(binary, "office_update", path, revision=revision, slide_objects=[move])
    reopened = office(binary, "read", path, request=dict(part=2))
    assert reopened["revision"] != revision
    obj = reopened["slide_geometry"]["objects"][0]
    assert all(obj[k] == v for k, v in move.items() if k != "part")
    after = content(path)
    assert set(original) == set(after)
    changed = [name for name in original if original[name] != after[name]]
    assert len(changed) == 1 and changed[0].startswith("ppt/slides/slide"), changed
    expected = original[changed[0]]
    for k, attr in zip(("x", "y", "w", "h"), ("x", "y", "cx", "cy")):
        expected = expected.replace(f'{attr}="{initial[k]}"'.encode(), f'{attr}="{move[k]}"'.encode(), 1)
    assert after[changed[0]] == expected
    try:
        office(binary, "update", path, request=dict(revision=revision, slide_objects=[move]))
    except RuntimeError:
        pass
    else:
        raise AssertionError("過期版本未被拒絕")
    print("PPTX 物件移動與縮放、預覽、MCP 更新、原件保留、越界及版本檢查通過")


    new_path = root / "insert.pptx"
    new_path.write_bytes(path.read_bytes())
    text = "出貨進度 <A&B> 📦"
    box = dict(move, id=reopened["slide_geometry"]["next_id"], insert_text=text)
    request = dict(revision=office(binary, "read", new_path)["revision"], part=2, slide_objects=[box])
    staged = call(binary, "office_read", new_path, **request)
    assert staged["blocks"][-1]["text"] == text
    assert content(new_path) == after
    for invalid in [dict(box, id=initial["id"]), dict(box, insert_text=" "), dict(box, insert_text="a\nb")]:
        try:
            office(binary, "update", new_path, request=dict(request, slide_objects=[invalid]))
        except RuntimeError:
            continue
        raise AssertionError("應拒絕重複識別碼或無效文字")
    call(binary, "office_update", new_path, **request)
    loaded = office(binary, "read", new_path, request=dict(part=2))
    assert loaded["blocks"][-1]["editable"] and loaded["blocks"][-1]["text"] == text
    assert loaded["slide_geometry"]["objects"][-1]["id"] == box["id"]
    assert loaded["slide_geometry"]["next_id"] != box["id"]
    new_content = content(new_path)
    assert [k for k in after if new_content[k] != after[k]] == changed
    edit = dict(part=2, id=loaded["blocks"][-1]["id"], before=text, text="下季展望")
    office(binary, "update", new_path, request=dict(revision=loaded["revision"], edits=[edit]))
    assert office(binary, "read", new_path, request=dict(part=2))["blocks"][-1]["text"] == "下季展望"
    print("MCP 新增文字方塊、XML 跳脫、重複 ID 拒絕、存檔重開與文字再編輯通過")

    from xml.etree import ElementTree as ET
    target = root / "shapes.pptx"
    target.write_bytes(new_path.read_bytes())
    source = office(binary, "read", target, request=dict(part=2))
    presets = ["rect", "roundRect", "ellipse", "triangle", "diamond", "rightArrow", "star5"]
    shapes = [dict(move, id=100+i, insert_shape=name, fill="#208c8a", x=300000+900000*i,
                   y=2100000, w=850000, h=850000) for i, name in enumerate(presets)]
    shapes[0]["insert_text"] = "A&B"
    for bad in [dict(shapes[0], insert_shape='bad"'), dict(shapes[0], fill="#0012345"), dict(move, fill="#ffffff")]:
        try:
            office(binary, "update", target, request=dict(revision=source["revision"], slide_objects=[bad]))
        except RuntimeError:
            continue
        raise AssertionError(bad)
    call(binary, "office_update", target, revision=source["revision"], slide_objects=shapes)
    xml = ET.fromstring(content(target)[changed[0]])
    nodes = xml.findall(".//{*}sp")[-7:]
    assert [n.find("./{*}spPr/{*}prstGeom").get("prst") for n in nodes] == presets
    assert all(n.find("./{*}spPr/{*}solidFill/{*}srgbClr").get("val") == "208C8A" for n in nodes)
    result = call(binary, "office_read", target, part=2)
    assert result["blocks"][-7]["text"] == "A&B"
    assert result["blocks"][-1]["editable"]
    change = dict(part=2, id=result["blocks"][-1]["id"], before="", text="OK")
    call(binary, "office_update", target, revision=result["revision"], edits=[change],
         slide_objects=[dict(move, id=106)])
    result = call(binary, "office_read", target, part=2)
    assert result["blocks"][-1]["text"] == "OK"
    assert result["slide_geometry"]["objects"][-1]["w"] == move["w"]
    print("七種圖案、填色、重開後修改尺寸與文字通過")

    prior = content(target)
    layer = dict(part=2, ids=[106, 100])
    for bad in [[dict(part=2, ids=[100,100])], [dict(part=2, ids=[100,9999])], [layer,layer]]:
        try:
            office(binary, "update", target, request=dict(revision=result["revision"], slide_layers=bad))
        except RuntimeError:
            continue
        raise AssertionError(bad)
    patch = dict(part=2, id=result["blocks"][-1]["id"], before="OK", text="星形")
    body = dict(revision=result["revision"], part=2, edits=[patch], slide_layers=[layer])
    staged = call(binary, "office_read", target, page=2, preview=True, **body)
    assert staged["preview"]["png"] and content(target) == prior
    assert staged["blocks"][-1]["text"] == "星形"
    assert [o["id"] for o in staged["slide_geometry"]["objects"][-7:]] == [106,101,102,103,104,105,100]
    call(binary, "office_update", target, **body)
    loaded = call(binary, "office_read", target, part=2)
    assert loaded["blocks"][-7]["text"] == "星形" and loaded["blocks"][-1]["text"] == "A&B"
    assert [k for k,v in content(target).items() if prior[k]!=v] == changed
    print("MCP 草稿圖層、同步編輯文字、保留其他物件與拒絕無效重排通過")

    # 插入鎖定比例的圖片，再確認縮放後 png 與關聯資料完全相同。
    import base64
    from office_slide_shapes_smoke import R
    image_file = root / "picture.pptx"
    picture = f"""<p:pic xmlns:r="{R}"><p:nvPicPr><p:cNvPr id="7" name="樣本"/>
    <p:cNvPicPr><a:picLocks noChangeAspect="1"/></p:cNvPicPr><p:nvPr/></p:nvPicPr>
    <p:blipFill><a:blip r:embed="qaImg"/><a:stretch><a:fillRect/></a:stretch></p:blipFill>
    <p:spPr><a:xfrm><a:off x="0" y="0"/><a:ext cx="1800000" cy="900000"/></a:xfrm>
    <a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr></p:pic>""".encode()
    slide = changed[0]
    rels = "ppt/slides/_rels/" + slide.split("/")[-1] + ".rels"
    after[slide] = after[slide].replace(b"</p:spTree>", picture + b"</p:spTree>")
    after[rels] = after[rels].replace(b"</Relationships>",
        f'<Relationship Id="qaImg" Type="{R}/image" Target="../media/sample.png"/></Relationships>'.encode())
    after["ppt/media/sample.png"] = base64.b64decode(draft["preview"]["png"])
    types = "[Content_Types].xml"
    after[types] = after[types].replace(b"</Types>",
        b'<Override PartName="/ppt/media/sample.png" ContentType="image/png"/></Types>')
    with ZipFile(image_file, "w") as out:
        for name, data in after.items():
            out.writestr(name, data)
    response = office(binary, "read", image_file, request={"part": 2})
    assert response["slide_geometry"]["objects"][-1]["lockAspect"]
    photo = dict(part=2, id=7, x=10000, y=30000, w=3600000, h=1800000)
    try:
        office(binary, "update", image_file, request=dict(revision=response["revision"],
               slide_objects=[dict(photo, w=3000000)]))
    except RuntimeError:
        pass
    else:
        raise AssertionError("圖片失去比例限制")
    office(binary, "update", image_file, request=dict(revision=response["revision"], slide_objects=[photo]))
    saved = content(image_file)
    assert [key for key in saved if saved[key] != after[key]] == [slide]
    assert b'cx="3600000" cy="1800000"' in saved[slide]
    check = office(binary,"read",image_file,request={"part":2})
    order = [7,check["slide_geometry"]["objects"][0]["id"]]
    office(binary,"update",image_file,request=dict(revision=check["revision"], slide_layers=[dict(part=2,ids=order)]))
    final = content(image_file)
    assert final[slide].index(b"<p:pic ") < final[slide].index(b"<p:sp>")
    assert [k for k in saved if saved[k] != final[k]] == [slide]
    print("圖片等比縮放、調整疊放順序及保留原始 PNG 通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        main(sys.argv[1], Path(folder))
