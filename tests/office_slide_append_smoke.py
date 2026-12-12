#!/usr/bin/env python3
"""使用 python-pptx 獨立重開加入新頁的簡報，並比對原封裝及編號碰撞。"""
from copy import copy
from hashlib import sha256
import posixpath
from pathlib import Path
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from pptx import Presentation
from pptx.util import Inches

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "linux/office"))
import preserve
import slide_append as append

P = append.P
R = append.R
PKG = append.PKG
CT = append.CT
P14 = append.P14
PRES = append.PRESENTATION
RELS = append.rels_name(PRES)


def rewrite(source, dest, changes):
    with ZipFile(source) as original, ZipFile(dest, "x") as output:
        for info in original.infolist():
            if info.filename not in changes:
                output.writestr(copy(info), original.read(info))
        for name, data in changes.items():
            if data is not None:
                output.writestr(name, data)


def apply_append(source, dest, values):
    with ZipFile(source) as original:
        preserve.check_package(original)
        changes = append.append_slides(original, values, preserve)
        preserve.write_package(original, dest, changes)
    return changes


def unusual_package(source, dest):
    """把最後一張和關係部件移到不同目錄，保留其版面連結，讓新增名稱出現碰撞。"""
    with ZipFile(source) as original:
        pres = ET.fromstring(original.read(PRES))
        pres_rels = ET.fromstring(original.read(RELS))
        types = ET.fromstring(original.read(append.TYPES))
        old_slide = "ppt/slides/slide1.xml"
        moved = "decks/custom%20one.xml"
        old_rels = append.rels_name(old_slide)
        slide_rels = ET.fromstring(original.read(old_rels))
        for relationship in slide_rels:
            target = preserve.resolve_target(old_slide, relationship.attrib["Target"])
            relationship.set("Target", posixpath.relpath(target, posixpath.dirname(moved)))
        old_id = pres.find(f"{{{P}}}sldIdLst/{{{P}}}sldId")
        rid = old_id.attrib[f"{{{R}}}id"]
        next(rel for rel in pres_rels if rel.get("Id") == rid).set("Target", "../" + moved)
        entry = next(elem for elem in types if elem.get("PartName") == "/" + old_slide)
        entry.set("PartName", "/" + moved)
        # 不假設每份簡報都有 rels 副檔名的預設型別，有些套件逐一列出關聯部件。
        types.remove(next(elem for elem in types if elem.get("Extension") == "rels"))
        for name in original.namelist():
            if name.endswith(".rels"):
                part_name = append.rels_name(moved) if name == old_rels else name
                ET.SubElement(types, f"{{{CT}}}Override", PartName="/" + part_name, ContentType=append.RELS_TYPE)
        ext_list = pres.find(f"{{{P}}}extLst")
        if ext_list is None:
            ext_list = ET.SubElement(pres, f"{{{P}}}extLst")
        ext = ET.SubElement(ext_list, f"{{{P}}}ext", uri="{521415D9-36F7-43E2-AB2F-B90AF26B5E84}")
        sections = ET.SubElement(ext, f"{{{P14}}}sectionLst")
        last_section = ET.SubElement(sections, f"{{{P14}}}section", name="章節", id="{11000000-0000-0000-0000-000000000001}")
        ids = ET.SubElement(last_section, f"{{{P14}}}sldIdLst")
        ET.SubElement(ids, f"{{{P14}}}sldId", id=old_id.attrib["id"])
        # 模擬存在但未列入簡報的孤立部件。OPC 部件名稱以不分大小寫比對。
        orphan = "ppt/slides/Slide1.xml"
        changes = {
            old_slide: None, old_rels: None, moved: original.read(old_slide),
            orphan: original.read(old_slide),
            append.rels_name(moved): ET.tostring(slide_rels, encoding="UTF-8"),
            PRES: ET.tostring(pres, encoding="UTF-8"),
            RELS: ET.tostring(pres_rels, encoding="UTF-8"),
            append.TYPES: ET.tostring(types, encoding="UTF-8")
        }
    rewrite(source, dest, changes)


def inspect(source, output, values):
    before = Presentation(source)
    after = Presentation(output)
    assert (before.slide_width, before.slide_height) == (after.slide_width, after.slide_height)
    start = len(before.slides)
    assert len(after.slides) == start + len(values)
    if start:
        previous_layout = before.slides[-1].slide_layout.part.partname
    else:
        previous_layout = before.slide_masters[0].slide_layouts[0].part.partname
    for index, value in enumerate(values, start):
        new = after.slides[index]
        assert new.slide_layout.part.partname == previous_layout
        box, = new.shapes
        assert box.has_text_frame and box.text == value
        assert 0 <= box.left < box.left + box.width <= after.slide_width
        assert 0 <= box.top < box.top + box.height <= after.slide_height
    with ZipFile(source) as original, ZipFile(output) as result:
        unchanged = set(original.namelist()) - {PRES, RELS, append.TYPES}
        assert all(original.read(member) == result.read(member) for member in unchanged)
        assert len(result.namelist()) == len(original.namelist()) + 2 * len(values)
        assert len({name.lower() for name in result.namelist()}) == len(result.namelist())
        types = ET.fromstring(result.read(append.TYPES))
        overrides = {n.get("PartName"): n.get("ContentType") for n in types.findall(f"{{{CT}}}Override")}
        defaults = {n.get("Extension"): n.get("ContentType") for n in types.findall(f"{{{CT}}}Default")}
        for name in set(result.namelist()) - set(original.namelist()):
            kind = overrides.get("/" + name, defaults.get(name.rsplit(".", 1)[1]))
            assert kind == (append.RELS_TYPE if name.endswith(".rels") else append.SLIDE_TYPE)
        root = ET.fromstring(result.read(PRES))
        ids = [node.get("id") for node in root.findall(f"{{{P}}}sldIdLst/{{{P}}}sldId")]
        assert len(ids) == len(set(ids))
        sections = root.findall(f".//{{{P14}}}section")
        if sections:
            section_ids = [node.get("id") for node in sections[-1].findall(f"{{{P14}}}sldIdLst/{{{P14}}}sldId")]
            assert section_ids[-len(values):] == ids[-len(values):]
    return len(unchanged)


def main(folder):
    values = ["  新增 <第二頁> & 尾端🙂  ", ""]
    base = Presentation()
    base.slide_width, base.slide_height = Inches(6), Inches(10)
    base.save(folder / "empty.pptx")
    slide = base.slides.add_slide(base.slide_layouts[6])
    slide.shapes.add_textbox(Inches(1), Inches(1), Inches(3), Inches(2)).text = "原有投影片"
    base.save(folder / "base.pptx")
    unusual_package(folder / "base.pptx", folder / "unusual.pptx")
    for fixture in ("base", "unusual", "empty"):
        source, output = folder / (fixture + ".pptx"), folder / (fixture + "-out.pptx")
        original_digest = sha256(source.read_bytes()).digest()
        apply_append(source, output, values)
        count = inspect(source, output, values)
        # 空白新頁重新開啟後必須可以再輸入並儲存，包含非標準關聯路徑的簡報。
        with ZipFile(output) as archive:
            page = len(preserve.slide_names(archive))
        ident = f"slide/{page}/1/1"
        edited = folder / (fixture + "-edited.pptx")
        preserve.save(output, edited, "pptx", {page: {ident: {"before": "", "text": "可繼續編輯"}}})
        assert Presentation(edited).slides[-1].shapes[0].text == "可繼續編輯"
        assert sha256(source.read_bytes()).digest() == original_digest
        print(f"{fixture} 新頁文字、空白頁、版面及尺寸符合，原有 {count} 個其他部件逐位元相同。")

    source = folder / "base.pptx"
    rel_name = append.rels_name("ppt/slides/slide1.xml")
    for label, target, mode in (("external", "https://example.invalid/layout", "External"),
                                ("outside", "../../../layout.xml", "Internal")):
        invalid = folder / (label + ".pptx")
        with ZipFile(source) as archive:
            relationships = ET.fromstring(archive.read(rel_name))
        layout = next(rel for rel in relationships if rel.get("Type") == R + "/slideLayout")
        layout.set("Target", target)
        layout.set("TargetMode", mode)
        rewrite(source, invalid, {rel_name: ET.tostring(relationships)})
        output = folder / (label + "-out.pptx")
        try:
            apply_append(invalid, output, values)
        except ValueError as error:
            assert str(error) == "text_style_boundary"
        else:
            raise AssertionError("應拒絕無效的投影片版面關聯")
        assert not output.exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        main(Path(directory))
