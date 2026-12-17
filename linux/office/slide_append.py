"""以原簡報的版面配置及主題，在 OOXML 封裝中追加可編輯的投影片。"""
from itertools import count
import posixpath
import re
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


def step_order(total, order, pages, direction):
    """選取頁碼以目前排列為準，可逐段移動或在選取位置反轉。"""
    result = list(order or range(1, total + 1))
    selected = set(pages)
    if (len(result) != total or not selected or len(selected) != len(pages)
            or min(selected) < 1 or max(selected) > total or direction not in ("up", "down", "reverse")):
        raise ValueError("invalid_part")
    if direction == "reverse":
        if len(selected) < 2:
            raise ValueError("invalid_part")
        positions = sorted(selected)
        for index in range(len(positions) // 2):
            left, right = positions[index] - 1, positions[-1-index] - 1
            result[left], result[right] = result[right], result[left]
        return result
    delta = -1 if direction == "up" else 1
    for page in sorted(pages, reverse=delta > 0):
        target = page + delta
        if 1 <= target <= total and target not in selected:
            result[page - 1], result[target - 1] = result[target - 1], result[page - 1]
            selected.remove(page)
            selected.add(target)
    return result


def reverse_order(total, start, count):
    """反轉指定範圍內的播放順序，頁碼從 1 開始。"""
    if not (2 <= count <= total and 1 <= start <= total - count + 1):
        raise ValueError("invalid_part")
    order = list(range(1, total + 1))
    span = slice(start - 1, start - 1 + count)
    order[span] = reversed(order[span])
    return order


def title_order(archive, preserve, order, start=None, count=None, descending=False, *, selected=None):
    """按標題自然排序，沒有標題時取首段，無文字的頁面固定排在範圍末尾。"""
    names = preserve.slide_names(archive)
    pages = list(range(1, len(names) + 1))
    if selected is None:
        if not 2 <= count <= min(len(names), 10000) or not 1 <= start <= len(names) - count + 1:
            raise ValueError("invalid_part")
        positions = range(start - 1, start - 1 + count)
    else:
        # 使用草稿中的位置，讓同名標題及空白頁維持原有順序，不受點選順序影響。
        if (not 2 <= len(selected) <= min(len(names), 10000) or len(set(selected)) != len(selected)
                or min(selected) < 1 or max(selected) > len(names)):
            raise ValueError("invalid_part")
        positions = sorted(page - 1 for page in selected)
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

    rows, empty = [], []
    for position in positions:
        page = result[position]
        text = title(names[page - 1])
        if text:
            rows.append((preserve.paragraph_key(text), page))
        else:
            empty.append(page)
    rows.sort(key=lambda row: row[0], reverse=descending)
    for position, page in zip(positions, [page for _, page in rows] + empty):
        result[position] = page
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


def shape_xml(item):
    """新增可編輯的圖案或文字方塊，沿用簡報主題字型。"""
    ident = item["id"]
    text = escape(item.get("insert_text") or "")
    preset = item.get("insert_shape")
    name, flags, paint, anchor, align = "TextBox", ' txBox="1"', "<a:noFill/>", "", ""
    ink = '<a:schemeClr val="tx1"/>'
    if preset is not None:
        color = item.get("fill") or "#4472C4"
        if preset not in ("rect", "roundRect", "ellipse", "triangle", "diamond", "rightArrow", "star5") or not re.fullmatch(r"#[a-fA-F0-9]{6}", color):
            raise ValueError("invalid_edit")
        name, flags, anchor, align = preset, "", ' anchor="ctr"', '<a:pPr algn="ctr"/>'
        paint = f'<a:solidFill><a:srgbClr val="{color[1:].upper()}"/></a:solidFill>'
        r, g, b = bytes.fromhex(color[1:])
        ink = '<a:srgbClr val="000000"/>' if 299*r + 587*g + 114*b >= 145000 else '<a:srgbClr val="FFFFFF"/>'
    return f'''<p:sp xmlns:p="{P}" xmlns:a="{A}">
<p:nvSpPr><p:cNvPr id="{ident}" name="{name} {ident}"/><p:cNvSpPr{flags}/><p:nvPr/></p:nvSpPr>
<p:spPr><a:xfrm><a:off x="{item["x"]}" y="{item["y"]}"/><a:ext cx="{item["w"]}" cy="{item["h"]}"/></a:xfrm>
<a:prstGeom prst="{preset or 'rect'}"><a:avLst/></a:prstGeom>{paint}<a:ln><a:noFill/></a:ln></p:spPr>
<p:txBody><a:bodyPr wrap="square"{anchor}><a:noAutofit/></a:bodyPr><a:lstStyle><a:lvl1pPr><a:defRPr sz="1800">
<a:solidFill>{ink}</a:solidFill><a:latin typeface="+mn-lt"/><a:ea typeface="+mn-ea"/>
<a:cs typeface="+mn-cs"/></a:defRPr></a:lvl1pPr></a:lstStyle>
<a:p>{align}<a:r><a:t>{text}</a:t></a:r></a:p></p:txBody></p:sp>'''.encode("utf-8")


def slide_geometry(archive, name, preserve):
    """只編輯有明確座標、未鎖定且未旋轉的頂層物件。座標單位為 EMU。"""
    size = preserve.xml_part(archive, PRESENTATION).root.find(f"{{{P}}}sldSz")
    if size is None:
        preserve.boundary()
    width, height = int(size.get("cx", "0")), int(size.get("cy", "0"))
    if not (0 < width <= 51206400 and 0 < height <= 51206400):
        preserve.boundary()
    part = preserve.xml_part(archive, name, {f"{{{A}}}off", f"{{{A}}}ext", f"{{{P}}}spTree", f"{{{P}}}extLst", f"{{{P}}}sp", f"{{{P}}}pic"})
    tree = part.root.find(f"{{{P}}}cSld/{{{P}}}spTree")
    if tree is None:
        preserve.boundary()
    objects = {}
    ids = set()
    for node in tree.iter(f"{{{P}}}cNvPr"):
        ident = int(node.attrib["id"])
        if ident in ids:
            preserve.boundary()
        ids.add(ident)
    # 文字區塊一次只載入 24 段，計算每個頂層物件首段的位置以供畫布直接跳轉。
    offsets = {}
    for offset, (path, _) in enumerate(preserve.slide_paragraphs(tree, "slide")):
        offsets.setdefault(int(path.split("/", 2)[1]), offset)
    for index, shape in preserve.indexed_shapes(tree):
        if shape.tag not in (f"{{{P}}}sp", f"{{{P}}}pic"):
            continue
        meta = shape.find(f"*/{{{P}}}cNvPr")
        xf = shape.find(f"{{{P}}}spPr/{{{A}}}xfrm")
        if meta is None or xf is None or int(xf.get("rot", "0")):
            continue
        if meta.get("hidden","0") not in ("0","false") or any(
                lock.get(key, "0") not in ("0", "false")
                for lock in shape.iter() for key in ("noMove", "noResize", "noSelect")):
            continue
        off, ext = xf.find(f"{{{A}}}off"), xf.find(f"{{{A}}}ext")
        if off is None or ext is None:
            continue
        x, y = int(off.attrib["x"]), int(off.attrib["y"])
        w, h = int(ext.attrib["cx"]), int(ext.attrib["cy"])
        if x < 0 or y < 0 or w <= 0 or h <= 0 or x+w > width or y+h > height:
            continue
        ident = int(meta.attrib["id"])
        info = dict(id=ident, name=meta.get("name","")[:100], x=x, y=y, w=w, h=h)
        if shape.find(f"{{{P}}}txBody/{{{A}}}p") is not None:
            info["text_index"] = index
            info["text_offset"] = offsets[index]
        if any(lock.get("noChangeAspect", "0") not in ("0", "false") for lock in shape.iter()):
            info["lockAspect"] = True
        objects[ident] = (info, off, ext)
    bounds = dict(width=width, height=height, objects=[v[0] for v in objects.values()][:256])
    if len(objects) < 256:
        bounds["next_id"] = next(i for i in count(2) if i not in ids)
    return part, bounds, objects


def grid_positions(grid, bounds, objects):
    """依識別碼順序逐列排列，每欄及每列以最大物件為準。"""
    ids, columns = grid["ids"], grid["columns"]
    for key in ("gap_emu", "column_gap_emu", "row_gap_emu"):
        value = grid.get(key)
        if value is not None and (type(value) is not int or not 0 <= value <= 4294967295):
            raise ValueError("invalid_edit")
    if (not 2 <= len(ids) <= 256 or not 1 <= columns <= len(ids)
            or len(set(ids)) != len(ids) or any(i not in objects for i in ids)):
        raise ValueError("invalid_edit")
    items = [objects[i][0] for i in ids]

    def layout(axis, size, limit, slots):
        spacing = grid.get("column_gap_emu" if axis == "x" else "row_gap_emu")
        if spacing is None:
            spacing = grid.get("gap_emu")
        widths = [0] * (max(slots) + 1)
        for item, slot in zip(items, slots):
            widths[slot] = max(widths[slot], item[size])
        required = sum(widths)
        if required > limit:
            raise ValueError("invalid_edit")
        low = min(item[axis] for item in items)
        high = max(item[axis] + item[size] for item in items)
        count = len(widths) - 1
        if spacing is None:
            span = min(limit, max(high-low, required + count*72000)) if count else required
        else:
            span = required + count * spacing
            if span > limit:
                raise ValueError("invalid_edit")
        origin = max(0, min(limit-span, (low+high-span+1)//2))
        offsets = []
        for index, width in enumerate(widths):
            gap = (2*index*(span-required)+count)//(2*count) if count else 0
            offsets.append(origin+gap)
            origin += width
        return [offsets[slot] + (widths[slot]-item[size]+1)//2 for item, slot in zip(items, slots)]

    xs = layout("x", "w", bounds["width"], [i % columns for i in range(len(ids))])
    ys = layout("y", "h", bounds["height"], [i // columns for i in range(len(ids))])
    return {item["id"]: dict(item, x=x, y=y) for item, x, y in zip(items, xs, ys)}


def transform_positions(layout, objects, bounds, center):
    """依整組外框換算位置，原本的形狀、圖文與圖層都保留。"""
    ids = layout["ids"]
    if center and "anchor" in layout:
        anchors = {"left": (0, None), "right": (2, None), "top": (None, 0), "bottom": (None, 2),
                   "top-left": (0, 0), "top-right": (2, 0), "bottom-left": (0, 2),
                   "bottom-right": (2, 2), "center": (1, 1)}
        target = anchors.get(layout["anchor"])
    else:
        target = {"x": (1, None), "y": (None, 1), "both": (1, 1)}.get(layout.get("axis"))
    if (target is None or not 2 <= len(ids) <= 256
            or len(set(ids)) != len(ids) or any(i not in objects for i in ids)):
        raise ValueError("invalid_edit")
    moves = {i: dict(objects[i][0]) for i in ids}
    for (coord, size), edge in zip((("x", "w"), ("y", "h")), target):
        if edge is None:
            continue
        low = min(r[coord] for r in moves.values())
        high = max(r[coord] + r[size] for r in moves.values())
        extent = bounds["width" if coord == "x" else "height"]
        if high - low > extent:
            raise ValueError("invalid_edit")
        delta = ((extent - (high - low)) * edge + 1) // 2 - low
        for r in moves.values():
            r[coord] = r[coord] + delta if center else low + high - r[coord] - r[size]
    return moves


def spread_positions(spread, bounds, objects):
    """保留原座標順序，同座標時依選取順序。累計間距再取整以免誤差累積。"""
    ids, axis = spread["ids"], spread["axis"]
    if (axis not in ("x", "y") or not 2 <= len(ids) <= 256
            or len(set(ids)) != len(ids) or any(i not in objects for i in ids)):
        raise ValueError("invalid_edit")
    size, limit = ("w", "width") if axis == "x" else ("h", "height")
    moves = {i: dict(objects[i][0]) for i in ids}
    available = bounds[limit] - sum(r[size] for r in moves.values())
    if available < 0:
        raise ValueError("invalid_edit")
    occupied, gaps = 0, len(ids) + 1
    for index, rect in enumerate(sorted(moves.values(), key=lambda r: r[axis]), 1):
        rect[axis] = occupied + (available * index + gaps // 2) // gaps
        occupied += rect[size]
    return moves


def position_objects(archive, moves, preserve, grid=None, mirror=None, spread=None, center=None):
    names = preserve.slide_names(archive)
    grouped = {}
    layout = grid or mirror or spread or center
    if layout:
        if moves or sum(map(bool, (grid, mirror, spread, center))) > 1 or not 1 <= layout["part"] <= len(names):
            raise ValueError("invalid_edit")
        grouped[layout["part"]] = {}
    for item in moves:
        page, ident = item["part"], item["id"]
        bucket = grouped.setdefault(page, {})
        if not 1 <= page <= len(names) or ident in bucket:
            raise ValueError("invalid_edit")
        bucket[ident] = item
    changes = {}
    for page, bucket in grouped.items():
        name = names[page-1]
        part, bounds, objects = slide_geometry(archive, name, preserve)
        if grid:
            bucket = grid_positions(grid, bounds, objects)
        elif mirror or center:
            bucket = transform_positions(layout, objects, bounds, bool(center))
        elif spread:
            bucket = spread_positions(spread, bounds, objects)
        tree = part.root.find(f"{{{P}}}cSld/{{{P}}}spTree")
        ids = {int(node.attrib["id"]) for node in tree.iter(f"{{{P}}}cNvPr")}
        additions = []
        for ident, item in bucket.items():
            if item["x"]+item["w"] > bounds["width"] or item["y"]+item["h"] > bounds["height"]:
                raise ValueError("invalid_edit")
            if item.get("insert_text") is not None or item.get("insert_shape") is not None:
                if ident in ids or len(objects) + len(additions) >= 256:
                    raise ValueError("invalid_edit")
                additions.append(shape_xml(item).decode("utf-8").encode(part.encoding, "xmlcharrefreplace"))
                continue
            if ident not in objects:
                raise ValueError("invalid_edit")
            previous, off, ext = objects[ident]
            if previous.get("lockAspect"):
                # 允許等比縮放後四捨五入至整數 EMU。
                error = abs(item["w"] * previous["h"] - item["h"] * previous["w"])
                if 2 * error > previous["w"] + previous["h"]:
                    raise ValueError("invalid_edit")
            for key, node, attr in (("x",off,"x"), ("y",off,"y"), ("w",ext,"cx"), ("h",ext,"cy")):
                if item[key] != previous[key]:
                    preserve.patch_drawing_attribute(part, None, node, attr, str(item[key]))
        if additions:
            extension = tree.find(f"{{{P}}}extLst")
            if extension is None:
                append_children(part, tree, b"".join(additions))
            else:
                pos = part.spans[extension][0]
                part.patches.append((pos, pos, b"".join(additions)))
        changes[name] = part.bytes()
    return changes

def layer_objects(archive, layers, preserve):
    """只交換選定的頂層物件原始位元組，保留未選物件、圖片關聯和 XML 前綴。"""
    names = preserve.slide_names(archive)
    changes = {}
    for layer in layers:
        page, ids = layer["part"], layer["ids"]
        chosen = set(ids)
        if not 1 <= page <= len(names) or len(chosen) != len(ids):
            raise ValueError("invalid_edit")
        name = names[page-1]
        if name in changes:
            raise ValueError("invalid_edit")
        part, bounds, _ = slide_geometry(archive, name, preserve)
        if not chosen.issubset(obj["id"] for obj in bounds["objects"]):
            raise ValueError("invalid_edit")
        tree = part.root.find(f"{{{P}}}cSld/{{{P}}}spTree")
        slots = {}
        for _, shape in preserve.indexed_shapes(tree):
            meta = shape.find(f"*/{{{P}}}cNvPr")
            if meta is not None and int(meta.get("id", "-1")) in chosen:
                slots[int(meta.get("id"))] = part.extent(shape)
        if len(slots) != len(ids):
            raise ValueError("invalid_edit")
        for (start, end), ident in zip(slots.values(), ids):
            left, right = slots[ident]
            part.patches.append((start, end, part.data[left:right]))
        changes[name] = part.bytes()
    return changes
