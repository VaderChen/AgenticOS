"""以原簡報的版面配置及主題，在 OOXML 封裝中追加可編輯的投影片。"""
from itertools import count
import posixpath
from xml.sax.saxutils import escape, quoteattr

P = "http://schemas.openxmlformats.org/presentationml/2006/main"
A = "http://schemas.openxmlformats.org/drawingml/2006/main"
R = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
PKG = "http://schemas.openxmlformats.org/package/2006/relationships"
CT = "http://schemas.openxmlformats.org/package/2006/content-types"
P14 = "http://schemas.microsoft.com/office/powerpoint/2010/main"
PRESENTATION = "ppt/presentation.xml"
TYPES = "[Content_Types].xml"
SLIDE_TYPE = "application/vnd.openxmlformats-officedocument.presentationml.slide+xml"
RELS_TYPE = "application/vnd.openxmlformats-package.relationships+xml"


def rels_name(owner):
    directory, filename = posixpath.split(owner)
    return posixpath.join(directory, "_rels", filename + ".rels")


def related_part(archive, preserve, owner, rel_type, rid=None):
    root = preserve.xml_part(archive, rels_name(owner)).root
    candidates = [node for node in root.findall(f"{{{PKG}}}Relationship")
                  if node.get("Type") == R + "/" + rel_type and (rid is None or node.get("Id") == rid)]
    if len(candidates) != 1 or candidates[0].get("TargetMode", "Internal") != "Internal":
        preserve.boundary()
    name = preserve.resolve_target(owner, candidates[0].get("Target", ""))
    archive.getinfo(name)
    return name


def current_layout(archive, preserve, presentation, slide_list):
    slide_ids = [] if slide_list is None else slide_list.findall(f"{{{P}}}sldId")
    if slide_ids:
        owner = related_part(archive, preserve, PRESENTATION, "slide", slide_ids[-1].attrib[f"{{{R}}}id"])
        return related_part(archive, preserve, owner, "slideLayout")
    # 已清空投影片的簡報仍可沿用母片中第一個列出的版面。
    master_id = presentation.find(f"{{{P}}}sldMasterIdLst/{{{P}}}sldMasterId")
    if master_id is None:
        preserve.boundary()
    master = related_part(archive, preserve, PRESENTATION, "slideMaster", master_id.attrib[f"{{{R}}}id"])
    master_part = preserve.xml_part(archive, master)
    layout_id = master_part.root.find(f"{{{P}}}sldLayoutIdLst/{{{P}}}sldLayoutId")
    if layout_id is None:
        preserve.boundary()
    return related_part(archive, preserve, master, "slideLayout", layout_id.attrib[f"{{{R}}}id"])


def append_children(part, node, payload):
    # 以原命名空間前綴展開空元素，直接保留其他使用者標記與註解。
    start, opening = part.opening(node)
    if opening.endswith(b"/>"):
        name = opening[1:-2].split(None, 1)[0]
        part.patches.append((start, start + len(opening), opening[:-2] + b">" + payload + b"</" + name + b">"))
    else:
        end = part.spans[node][1]
        part.patches.append((end, end, payload))


def slide_xml(value, width, height):
    """文字方塊的位置取自簡報實際寬高，字型及文字顏色取自其主題。"""
    text = escape(value)
    return f'''<p:sld xmlns:p="{P}" xmlns:a="{A}">
<p:cSld><p:spTree>
<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>
<p:sp><p:nvSpPr><p:cNvPr id="2" name="TextBox 1"/><p:cNvSpPr txBox="1"/><p:nvPr/></p:nvSpPr>
<p:spPr><a:xfrm><a:off x="{width // 12}" y="{height // 10}"/><a:ext cx="{width * 5 // 6}" cy="{height * 4 // 5}"/></a:xfrm>
<a:prstGeom prst="rect"><a:avLst/></a:prstGeom><a:noFill/></p:spPr>
<p:txBody><a:bodyPr/><a:lstStyle><a:lvl1pPr><a:defRPr sz="2400"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill>
<a:latin typeface="+mn-lt"/><a:ea typeface="+mn-ea"/><a:cs typeface="+mn-cs"/></a:defRPr></a:lvl1pPr></a:lstStyle>
<a:p><a:r><a:t>{text}</a:t></a:r></a:p></p:txBody></p:sp>
</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>'''.encode("utf-8")


def append_slides(archive, values, preserve):
    if not values:
        return {}
    # 空清單可省略。新增時須在尺寸、字型或擴充等後續節點之前插入。
    anchors = ("sldSz", "notesSz", "smartTags", "embeddedFontLst", "custShowLst", "photoAlbum",
               "custDataLst", "kinsoku", "defaultTextStyle", "modifyVerifier", "extLst")
    tracked = {f"{{{P}}}{name}" for name in ("presentation", "sldIdLst", *anchors)}
    section_ids_tag = f"{{{P14}}}sldIdLst"
    pres = preserve.xml_part(archive, PRESENTATION, tracked | {section_ids_tag})
    types = preserve.xml_part(archive, TYPES, {f"{{{CT}}}Types"})
    rel_name = rels_name(PRESENTATION)
    rels = preserve.xml_part(archive, rel_name, {f"{{{PKG}}}Relationships"})
    if (pres.root.tag != f"{{{P}}}presentation" or types.root.tag != f"{{{CT}}}Types"
            or rels.root.tag != f"{{{PKG}}}Relationships"):
        preserve.boundary()

    slide_list = pres.root.find(f"{{{P}}}sldIdLst")
    size = pres.root.find(f"{{{P}}}sldSz")
    width, height = (int(size.attrib["cx"]), int(size.attrib["cy"])) if size is not None else (9144000, 6858000)
    if width <= 0 or height <= 0:
        preserve.boundary()
    layout = current_layout(archive, preserve, pres.root, slide_list)
    layout_target = quoteattr(posixpath.relpath(layout, "ppt/slides"))
    occupied = {n.lower() for n in archive.namelist()}
    occupied.update(n.get("PartName", "").lstrip("/").lower() for n in types.root)
    rels_default = any(n.get("Extension", "").lower() == "rels" and n.get("ContentType") == RELS_TYPE
                       for n in types.root.findall(f"{{{CT}}}Default"))
    rel_ids = {n.get("Id") for n in rels.root}
    slide_ids = {int(n.attrib["id"]) for n in pres.root.findall(f"{{{P}}}sldIdLst/{{{P}}}sldId")}
    number, rel_number, slide_id = count(1), count(1), count(256)
    list_rows, overrides, rel_rows, section_rows = [], [], [], []
    files = {}
    for value in values:
        while True:
            name = f"ppt/slides/slide{next(number)}.xml"
            child_rels = rels_name(name)
            if name not in occupied and child_rels not in occupied:
                break
        rid = f"rId{next(rel_number)}"
        while rid in rel_ids:
            rid = f"rId{next(rel_number)}"
        sid = next(i for i in slide_id if i not in slide_ids)
        if sid >= 2147483648:
            preserve.boundary()
        list_rows.append(f'<p:sldId xmlns:p="{P}" xmlns:r="{R}" id="{sid}" r:id="{rid}"/>')
        rel_rows.append(f'<Relationship xmlns="{PKG}" Id="{rid}" Type="{R}/slide" Target="{name[4:]}"/>')
        overrides.append(f'<Override xmlns="{CT}" PartName="/{name}" ContentType="{SLIDE_TYPE}"/>')
        if not rels_default:
            overrides.append(f'<Override xmlns="{CT}" PartName="/{child_rels}" ContentType="{RELS_TYPE}"/>')
        section_rows.append(f'<sldId xmlns="{P14}" id="{sid}"/>')
        files[name] = slide_xml(value, width, height)
        files[child_rels] = (f'<Relationships xmlns="{PKG}"><Relationship Id="rId1" '
                             f'Type="{R}/slideLayout" Target={layout_target}/></Relationships>').encode("utf-8")

    # 採用自含的 XML 命名空間，可與原文件的任意前綴並存。
    slide_markup = "".join(list_rows).encode("ascii")
    if slide_list is not None:
        append_children(pres, slide_list, slide_markup)
    else:
        slide_markup = f'<p:sldIdLst xmlns:p="{P}">'.encode("ascii") + slide_markup + b"</p:sldIdLst>"
        after = next((n for n in pres.root if n.tag in tracked and n.tag != f"{{{P}}}sldIdLst"), None)
        if after is None:
            append_children(pres, pres.root, slide_markup)
        else:
            pos = pres.spans[after][0]
            pres.patches.append((pos, pos, slide_markup))
    sections = pres.root.findall(f"{{{P}}}extLst/{{{P}}}ext/{{{P14}}}sectionLst/{{{P14}}}section")
    if sections:
        last_section = sections[-1].find(section_ids_tag)
        if last_section is None:
            preserve.boundary()
        append_children(pres, last_section, "".join(section_rows).encode("ascii"))
    append_children(types, types.root, "".join(overrides).encode("ascii"))
    append_children(rels, rels.root, "".join(rel_rows).encode("ascii"))
    files.update({PRESENTATION: pres.bytes(), rel_name: rels.bytes(), TYPES: types.bytes()})
    return files


def move_order(total, start, count, to):
    """頁碼從 1 開始，目的頁指移動後第一張所在位置。"""
    if not (1 <= count <= total and 1 <= start <= total - count + 1 and 1 <= to <= total - count + 1):
        raise ValueError("invalid_part")
    order = list(range(1, total + 1))
    group = order[start - 1:start - 1 + count]
    del order[start - 1:start - 1 + count]
    order[to - 1:to - 1] = group
    return order


def reverse_order(total, start, count):
    """反轉指定範圍內的播放順序，頁碼從 1 開始。"""
    if not (2 <= count <= total and 1 <= start <= total - count + 1):
        raise ValueError("invalid_part")
    order = list(range(1, total + 1))
    span = slice(start - 1, start - 1 + count)
    order[span] = reversed(order[span])
    return order


def title_order(archive, preserve, order, start, count, descending=False):
    """按標題自然排序，沒有標題時取首段，無文字的頁面固定排在範圍末尾。"""
    names = preserve.slide_names(archive)
    pages = list(range(1, len(names) + 1))
    if not 2 <= count <= min(len(names), 10000) or not 1 <= start <= len(names) - count + 1:
        raise ValueError("invalid_part")
    if order and sorted(order) != pages:
        raise ValueError("invalid_part")
    result = list(order or pages)

    def title(name):
        root = preserve.xml_part(archive, name).root
        fallback = ""
        for shape in root.iter(f"{{{P}}}sp"):
            ph = shape.find(f"{{{P}}}nvSpPr/{{{P}}}nvPr/{{{P}}}ph")
            kind = ph.get("type") if ph is not None else None
            if kind in ("dt", "ftr", "hdr", "sldNum"):
                continue
            for paragraph in shape.findall(f"{{{P}}}txBody/{{{A}}}p"):
                text = "".join(node.text or "" for node in paragraph.iter(f"{{{A}}}t")).strip()
                if text:
                    if kind in ("title", "ctrTitle"):
                        return text
                    fallback = fallback or text
                    break
        return fallback

    first = start - 1
    rows, empty = [], []
    for page in result[first:first + count]:
        text = title(names[page - 1])
        if text:
            rows.append((preserve.paragraph_key(text), page))
        else:
            empty.append(page)
    rows.sort(key=lambda row: row[0], reverse=descending)
    result[first:first + count] = [page for _, page in rows] + empty
    return result


def reorder_slides(archive, order, preserve):
    """只重排播放清單，保留頁面、備忘稿、媒體以及自訂播放的關聯。"""
    names = preserve.slide_names(archive)
    if not order or sorted(order) != list(range(1, len(names) + 1)):
        raise ValueError("invalid_part")
    tag = f"{{{P}}}sldId"
    section_tag = f"{{{P14}}}sldId"
    part = preserve.xml_part(archive, PRESENTATION, {tag, section_tag})
    slides = part.root.findall(f"{{{P}}}sldIdLst/{tag}")
    ids = [node.attrib["id"] for node in slides]
    if len(set(ids)) != len(ids):
        preserve.boundary()
    for name in names:
        archive.getinfo(name)

    def permute(nodes):
        spans = [part.extent(node) for node in nodes]
        for (start, end), number in zip(spans, order):
            left, right = spans[number - 1]
            if left != start:
                part.patches.append((start, end, part.data[left:right]))

    permute(slides)
    # 分節維持原有頁數；跨節移動的頁面歸入目的節。
    sections = part.root.findall(f"{{{P}}}extLst/{{{P}}}ext/{{{P14}}}sectionLst/{{{P14}}}section")
    if sections:
        members = [node for section in sections for node in section.findall(f"{{{P14}}}sldIdLst/{section_tag}")]
        if [node.get("id") for node in members] != ids:
            preserve.boundary()
        permute(members)
    return {PRESENTATION: part.bytes()}
