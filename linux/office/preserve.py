"""保留 OOXML 套件，只在已辨識的文件段落中修改文字。"""
from array import array
from copy import copy
from itertools import groupby
from shutil import copyfileobj
import posixpath
import re
import unicodedata
from urllib.parse import urlsplit
import xml.etree.ElementTree as ET
from xml.parsers import expat
from xml.dom import Node, minidom
from xml.sax.saxutils import escape, quoteattr
from zipfile import ZIP_DEFLATED, ZipFile

W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
P = "http://schemas.openxmlformats.org/presentationml/2006/main"
A = "http://schemas.openxmlformats.org/drawingml/2006/main"
R = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
PKG = "http://schemas.openxmlformats.org/package/2006/relationships"
XML_SPACE = "{http://www.w3.org/XML/1998/namespace}space"


def boundary(*_):
    raise ValueError("text_style_boundary")


def tag(ns, local):
    return f"{{{ns}}}{local}"


def qualified(name):
    if " " in name:
        ns, local = name.split(" ", 1)
        return tag(ns, local)
    return name


class XmlPart:
    """Expat 的位元組位置用來定點修改，保留命名空間、標記、註解及未編輯的 XML。"""

    def __init__(self, data, tracked_extra=()):
        if len(data) > 32 * 1024 * 1024 or b"\0" in data[:128]:
            boundary()
        self.data = data
        self.projected_size = len(data)
        self.spans = {}
        self.patches = []
        self.encoding = "utf-8"
        self.run_namespaces = {}
        builder = ET.TreeBuilder()
        parser = expat.ParserCreate(namespace_separator=" ")
        depth = count = 0
        starts = []
        tracked = {tag(ns, name) for ns in (W, A) for name in ("p", "t", "endParaRPr")}
        tracked.update(tracked_extra)
        record_runs = any(tag(ns, "r") in tracked for ns in (W, A))
        scopes = [{}]
        declarations = {}

        def namespace(prefix, uri):
            declarations[prefix or ""] = uri or ""

        def start(name, attrs):
            nonlocal depth, count
            depth += 1
            count += 1
            if depth > 192 or count > 400_000:
                boundary()
            node = builder.start(qualified(name), {qualified(k): v for k, v in attrs.items()})
            if record_runs:
                scopes.append({**scopes[-1], **declarations} if declarations else scopes[-1])
                declarations.clear()
                if node.tag in (tag(W, "r"), tag(A, "r")):
                    self.run_namespaces[node] = scopes[-1]
            if node.tag in tracked:
                starts.append((node, parser.CurrentByteIndex))

        def end(name):
            nonlocal depth
            node = builder.end(qualified(name))
            if record_runs:
                scopes.pop()
            if node.tag in tracked:
                _, offset = starts.pop()
                self.spans[node] = (offset, parser.CurrentByteIndex)
            depth -= 1

        def declaration(_, encoding, __):
            if encoding and encoding.lower().replace("-", "") not in ("utf8", "ascii", "usascii"):
                boundary()
            if encoding and "ascii" in encoding.lower() and not data.isascii():
                boundary()
            if encoding and "ascii" in encoding.lower():
                self.encoding = "ascii"

        parser.XmlDeclHandler = declaration
        if record_runs:
            parser.StartNamespaceDeclHandler = namespace
        parser.StartDoctypeDeclHandler = boundary
        parser.StartElementHandler, parser.EndElementHandler = start, end
        parser.CharacterDataHandler = builder.data
        parser.Parse(data, True)
        self.root = builder.close()

    def opening(self, node):
        start, _ = self.spans[node]
        match = re.match(rb"""<[^\s/>]+(?:[^<>"']|"[^"]*"|'[^']*')*>""", self.data[start:start + 8192])
        if not match:
            boundary()
        return start, match.group()

    def extent(self, node):
        start, opening = self.opening(node)
        if opening.endswith(b"/>"):
            return start, start + len(opening)
        close = self.spans[node][1]
        end = self.data.find(b">", close, close + 8192)
        if end == -1:
            boundary()
        return start, end + 1

    def replace(self, node, value, ns):
        start, opening = self.opening(node)
        end = self.spans[node][1]
        if b"<" in self.data[start + len(opening):end]:
            boundary()
        if value.strip(" \t") != value and ns == W and node.get(XML_SPACE) != "preserve":
            if node.get(XML_SPACE) is not None:
                boundary()
            closing = b"/>" if opening.endswith(b"/>") else b">"
            opening = opening[:-len(closing)] + b' xml:space="preserve"' + closing
        encoded = escape(value).encode("ascii", "xmlcharrefreplace")
        if opening.endswith(b"/>"):
            name = re.match(rb"<([^\s/>]+)", opening)[1]
            encoded += b"</" + name + b">"
            opening = opening[:-2] + b">"
        self.patches.append((start, end, opening + encoded))

    def insert_empty(self, paragraph, ns, value):
        start, opening = self.opening(paragraph)
        name = re.match(rb"<([^\s/>]+)", opening)[1]
        prefix = name[:-1]  # 如 w:p、a:p 或以預設命名空間表示的 p。
        attr = b' xml:space="preserve"' if ns == W else b""
        run = b"<" + prefix + b"r><" + prefix + b"t" + attr + b">" + escape(value).encode("ascii", "xmlcharrefreplace")
        run += b"</" + prefix + b"t></" + prefix + b"r>"
        if opening.endswith(b"/>"):
            self.patches.append((start, start + len(opening), opening[:-2] + b">" + run + b"</" + name + b">"))
        else:
            trailing = paragraph.find(tag(A, "endParaRPr"))
            position = self.spans[trailing][0] if trailing is not None else self.spans[paragraph][1]
            self.patches.append((position, position, run))

    def bytes(self):
        offset = 0
        fragments = []
        for start, end, replacement in sorted(self.patches):
            if start < offset:
                boundary()
            fragments.extend((self.data[offset:start], replacement))
            offset = end
        fragments.append(self.data[offset:])
        return b"".join(fragments)


def column_letters(col):
    letters = ""
    while col:
        col, digit = divmod(col - 1, 26)
        letters = chr(65 + digit) + letters
    return letters


def word_paragraphs(parent, path):
    index = 0
    for child in parent:
        if child.tag not in (tag(W, "p"), tag(W, "tbl")):
            continue
        index += 1
        label = f"{path}/{index}"
        if child.tag == tag(W, "p"):
            yield label, child
            continue
        for row, tr in enumerate(child.findall(tag(W, "tr")), 1):
            for col, cell in enumerate(tr.findall(tag(W, "tc")), 1):
                yield from word_paragraphs(cell, f"{label}/{column_letters(col)}{row}")


def indexed_shapes(parent):
    shapes = {tag(P, name) for name in ("sp", "pic", "graphicFrame", "cxnSp", "grpSp", "contentPart")}
    return enumerate((child for child in parent if child.tag in shapes), 1)


def slide_paragraphs(parent, path):
    for index, item in indexed_shapes(parent):
        label = f"{path}/{index}"
        if item.tag == tag(P, "grpSp"):
            yield from slide_paragraphs(item, label)
        text = item.find(tag(P, "txBody"))
        if text is not None:
            for para, paragraph in enumerate(text.findall(tag(A, "p")), 1):
                yield f"{label}/{para}", paragraph
        table = item.find(f"{tag(A, 'graphic')}/{tag(A, 'graphicData')}/{tag(A, 'tbl')}")
        if table is not None:
            for row, tr in enumerate(table.findall(tag(A, "tr")), 1):
                for col, cell in enumerate(tr.findall(tag(A, "tc")), 1):
                    for para, paragraph in enumerate(cell.findall(f"{tag(A, 'txBody')}/{tag(A, 'p')}"), 1):
                        yield f"{label}/{row}:{col}/{para}", paragraph


def xml_part(archive, name, tracked_extra=()):
    if archive.getinfo(name).file_size > 32 * 1024 * 1024:
        boundary()
    return XmlPart(archive.read(name), tracked_extra)


def resolve_target(owner, target):
    """解析封裝內部的關聯 URI，並保留部件名稱使用的百分比編碼。"""
    uri = urlsplit(target)
    if not target or uri.scheme or uri.netloc or uri.query or uri.fragment or "\\" in target:
        boundary()
    path = uri.path
    path = path[1:] if path.startswith("/") else posixpath.join(posixpath.dirname(owner), path)
    name = posixpath.normpath(path)
    if name in ("", ".", "..") or name.startswith(("../", "/")):
        boundary()
    return name


def slide_names(archive):
    slides = xml_part(archive, "ppt/presentation.xml").root
    relationships = xml_part(archive, "ppt/_rels/presentation.xml.rels").root
    targets = {}
    for rel in relationships.findall(tag(PKG, "Relationship")):
        if rel.get("Type") != R + "/slide" or rel.get("TargetMode", "Internal") != "Internal":
            continue
        if rel.get("Id") in targets:
            boundary()
        targets[rel.get("Id")] = resolve_target("ppt/presentation.xml", rel.get("Target", ""))
    result = [targets[node.get(tag(R, "id"))] for node in slides.findall(f"{tag(P, 'sldIdLst')}/{tag(P, 'sldId')}")]
    if len(result) != len(set(result)):
        boundary()
    return result


def text_runs(paragraph, ns):
    """帶欄位、修訂紀錄、圖形或換行的段落，交由呼叫端明確回報不支援。"""
    for child in paragraph:
        if child.tag in (tag(ns, "pPr"), tag(A, "endParaRPr")):
            continue
        link = child if ns == W and child.tag == tag(W, "hyperlink") else None
        for run in (link if link is not None else (child,)):
            if run.tag != tag(ns, "r"):
                boundary()
            for element in run:
                if element.tag != tag(ns, "rPr") and (element.tag != tag(ns, "t") or len(element)):
                    boundary()
            yield run, link


def text_nodes(paragraph, ns):
    return [node for run, _ in text_runs(paragraph, ns) for node in run.findall(tag(ns, "t"))]


def style_key(node):
    return (node.tag, tuple(sorted(node.attrib.items())), (node.text or "").strip(), tuple(map(style_key, node)))


CHARACTER_FLAGS = {"bold": "b", "italic": "i", "underline": "u", "strike": "strike", "baseline": "vertAlign", "fontSize": "sz", "fontColor": "color", "highlight": "highlight"}
BASELINES = ("normal", "superscript", "subscript")


# 共用 Word 的標準螢光筆色票，簡報以對應的 sRGB 儲存。
HIGHLIGHTS = {
    "yellow": "FFFF00", "green": "00FF00", "cyan": "00FFFF", "magenta": "FF00FF",
    "blue": "0000FF", "red": "FF0000", "darkBlue": "000080", "darkCyan": "008080",
    "darkGreen": "008000", "darkMagenta": "800080", "darkRed": "800000", "darkYellow": "808000",
    "darkGray": "808080", "lightGray": "C0C0C0", "black": "000000", "white": "FFFFFF",
}
HIGHLIGHT_NAMES = {rgb: name for name, rgb in HIGHLIGHTS.items()}


def direct_marks(props, ns):
    result = {}
    if props is None:
        return result
    for key, name in CHARACTER_FLAGS.items():
        if key == "highlight":
            node = props.find(tag(ns, "highlight"))
            if node is None:
                continue
            if ns == W:
                value = HIGHLIGHTS.get(node.get(tag(W, "val")))
            else:
                rgb = node.find(tag(A, "srgbClr"))
                value = rgb.get("val", "").upper() if rgb is not None and not len(rgb) else None
            if value in HIGHLIGHT_NAMES:
                result[key] = "#" + value
            continue
        if key == "fontColor":
            # 主題色可能帶有 RGB 備用值，不能當成固定色寫回。
            if ns == W:
                node = props.find(tag(W, "color"))
                if node is None or any(tag(W, k) in node.attrib for k in ("themeColor", "themeTint", "themeShade")):
                    continue
                value = node.get(tag(W, "val"), "")
            else:
                node = props.find(tag(A, "solidFill") + "/" + tag(A, "srgbClr"))
                if node is None or len(node):
                    continue
                value = node.get("val", "")
            if re.fullmatch(r"[0-9a-fA-F]{6}", value):
                result[key] = "#" + value.upper()
            continue
        if key == "fontSize":
            raw = props.find(tag(W, name)) if ns == W else None
            value = raw.get(tag(W, "val")) if raw is not None else props.get("sz") if ns == A else None
            if value and len(value) <= 8 and value.isdecimal():
                points = int(value) / (2 if ns == W else 100)
                if 1 <= points <= 400:
                    result[key] = points
            continue
        if key == "baseline":
            if ns == W:
                align = props.find(tag(W, name))
                if align is not None:
                    value = align.get(tag(W, "val"))
                    if value in ("superscript", "subscript", "baseline"):
                        result[key] = "normal" if value == "baseline" else value
            elif "baseline" in props.attrib:
                value = float(props.get("baseline").rstrip("%"))
                result[key] = "superscript" if value > 0 else "subscript" if value < 0 else "normal"
            continue
        if ns == W:
            flag = props.find(tag(W, name))
            if name == "strike" and flag is None:
                flag = props.find(tag(W, "dstrike"))
            value = flag.get(tag(W, "val"), "1") if flag is not None else None
        else:
            value = props.get(name)
        if name == "strike" and ns != W and value in ("sngStrike", "dblStrike", "noStrike"):
            result[key] = value != "noStrike"
        elif name == "u" and value is not None:
            result[key] = value != "none"
        elif value in ("1", "true", "on"):
            result[key] = True
        elif value in ("0", "false", "off"):
            result[key] = False
    return result


# 只讀寫段落的直接對齊，沒有設定時保留樣式或投影片母片的繼承關係。
ALIGNMENTS = {
    W: {"start": "start", "end": "end", "left": "left", "center": "center", "right": "right", "justify": "both"},
    A: {"left": "l", "center": "ctr", "right": "r", "justify": "just"},
}
AFTER_JC = ("textDirection", "textAlignment", "textboxTightWrap", "outlineLvl", "divId",
            "cnfStyle", "rPr", "sectPr", "pPrChange")


def paragraph_alignment(paragraph, ns):
    props = paragraph.find(tag(ns, "pPr"))
    if props is None:
        return "inherit"
    if ns == W:
        jc = props.find(tag(W, "jc"))
        value = jc.get(tag(W, "val")) if jc is not None else None
    else:
        value = props.get("algn")
    if value is None:
        return "inherit"
    return next((key for key, code in ALIGNMENTS[ns].items() if code == value), "unsupported")


def insert_child(part, node, child, at_start):
    start, opening = part.opening(node)
    end = start + len(opening)
    if opening.endswith(b"/>"):
        name = re.match(rb"<([^\s/>]+)", opening)[1]
        part.patches.append((start, end, opening[:-2] + b">" + child + b"</" + name + b">"))
    else:
        pos = end if at_start else part.spans[node][1]
        part.patches.append((pos, pos, child))


def patch_drawing_attribute(part, paragraph, props, key, code):
    attr = b' ' + key.encode() + b'="' + code.encode() + b'"' if code else b""
    if props is None:
        insert_child(part, paragraph, b'<a:pPr xmlns:a="' + A.encode() + b'"' + attr + b'/>', True)
        return
    start, opening = part.opening(props)
    # 只替換指定的無前綴屬性，保留原始命名空間和其他屬性。
    if key in props.attrib:
        attrs = re.finditer(rb"""\s+([^\s=]+)\s*=\s*(?:"[^"]*"|'[^']*')""", opening)
        found = next((m for m in attrs if m[1] == key.encode()), None)
        if not found:
            boundary()
        part.patches.append((start + found.start(), start + found.end(), attr))
    else:
        pos = start + len(opening) - (2 if opening.endswith(b"/>") else 1)
        part.patches.append((pos, pos, attr))
    return


PAGE_FLAGS = ("keepNext", "keepLines", "pageBreakBefore", "widowControl")
# pPr 的前幾個元素須依照 WordprocessingML 順序排列。
PAGE_PREFIX = tuple(tag(W, name) for name in ("pStyle", "keepNext", "keepLines", "pageBreakBefore", "framePr", "widowControl"))


def paragraph_flag(paragraph, key):
    props = paragraph.findall(tag(W, "pPr"))
    if len(props) > 1:
        return "unsupported"
    nodes = props[0].findall(tag(W, key)) if props else []
    if not nodes:
        return "inherit"
    node = nodes[0]
    attr = tag(W, "val")
    if len(nodes) != 1 or len(node) or node.text or set(node.attrib) - {attr}:
        return "unsupported"
    value = node.get(attr, "1")
    if value in ("1", "true", "on"):
        return "on"
    return "off" if value in ("0", "false", "off") else "unsupported"


def patch_page_flag(part, ns, paragraph, edit, fields):
    key, = fields
    value = edit[key]
    old = paragraph_flag(paragraph, key)
    layout = paragraph_data(paragraph, ns)
    if (ns != W or not re.fullmatch(r"body/[1-9][0-9]*", edit["id"])
            or not layout or layout[0] != edit["text"] or old == "unsupported"
            or value not in ("inherit", "on", "off")):
        boundary()
    if value == old:
        return
    markup = b"" if value == "inherit" else f'<w:{key} xmlns:w="{W}" w:val="{int(value == "on")}"/>'.encode()
    props = paragraph.find(tag(W, "pPr"))
    if props is None:
        insert_child(part, paragraph, f'<w:pPr xmlns:w="{W}">'.encode()+markup+b'</w:pPr>', True)
    elif old != "inherit":
        part.patches.append((*part.extent(props.find(tag(W, key))), markup))
    else:
        earlier = PAGE_PREFIX[:PAGE_PREFIX.index(tag(W, key))]
        for child in reversed(props):
            if child.tag in earlier:
                pos = part.extent(child)[1]
                part.patches.append((pos, pos, markup))
                return
        insert_child(part, props, markup, True)


def outline_level(paragraph):
    props = paragraph.findall(tag(W, "pPr"))
    if len(props) > 1:
        return "unsupported"
    nodes = props[0].findall(tag(W, "outlineLvl")) if props else []
    if not nodes:
        return "inherit"
    value = nodes[0].get(tag(W, "val"), "")
    if len(nodes) != 1 or len(nodes[0]) or len(nodes[0].attrib) != 1 or not re.fullmatch("[0-9]", value):
        return "unsupported"
    return "body" if value == "9" else str(int(value) + 1)


def patch_outline(part, ns, paragraph, edit, fields):
    """只改正文直接大綱層級，不改原段落樣式、字型或編號。"""
    value = edit["outlineLevel"]
    layout = paragraph_data(paragraph, ns)
    if ns != W or not layout or layout[0] != edit["text"] or outline_level(paragraph) == "unsupported":
        boundary()
    if value == outline_level(paragraph):
        return
    if value not in ("body", "inherit") and not re.fullmatch("[1-9]", value):
        boundary()
    code = 9 if value == "body" else None if value == "inherit" else int(value)-1
    markup = b"" if code is None else f'<w:outlineLvl xmlns:w="{W}" w:val="{code}"/>'.encode()
    props = paragraph.find(tag(W, "pPr"))
    if props is None:
        insert_child(part, paragraph, f'<w:pPr xmlns:w="{W}">'.encode()+markup+b'</w:pPr>', True)
        return
    old = props.find(tag(W, "outlineLvl"))
    if old is not None:
        part.patches.append((*part.extent(old), markup))
        return
    for child in props:
        if child.tag in AFTER_OUTLINE:
            pos = part.spans[child][0]
            part.patches.append((pos, pos, markup))
            return
    insert_child(part, props, markup, False)


AFTER_OUTLINE = {tag(W, key) for key in ("divId", "cnfStyle", "rPr", "sectPr", "pPrChange")}


def patch_alignment(part, ns, paragraph, edit):
    layout = paragraph_data(paragraph, ns)
    value = edit["alignment"]
    if not layout or layout[0] != edit["text"] or layout[3] == "unsupported":
        boundary()
    if value == layout[3]:
        return
    if len(paragraph.findall(tag(ns, "pPr"))) > 1:
        boundary()
    props = paragraph.find(tag(ns, "pPr"))
    code = ALIGNMENTS[ns].get(value)
    if code is None and value != "inherit":
        boundary()
    if ns == A:
        patch_drawing_attribute(part, paragraph, props, "algn", code)
        return
    jc = b'<w:jc xmlns:w="' + W.encode() + b'" w:val="' + code.encode() + b'"/>' if code else b""
    if props is None:
        insert_child(part, paragraph, b'<w:pPr xmlns:w="' + W.encode() + b'">' + jc + b'</w:pPr>', True)
        return
    old = props.findall(tag(W, "jc"))
    if old:
        if len(old) != 1 or len(old[0]) or set(old[0].attrib) != {tag(W, "val")}:
            boundary()
        part.patches.append((*part.extent(old[0]), jc))
        return
    for child in props:
        if child.tag in AFTER_JC_TAGS:
            pos = part.spans[child][0]
            part.patches.append((pos, pos, jc))
            return
    insert_child(part, props, jc, False)


AFTER_JC_TAGS = {tag(W, name) for name in AFTER_JC}


# Word 的自動行距以 1/240 行表示，簡報以千分之一百分比表示。
LINE_SPACING = {
    W: {"1": "240", "1.15": "276", "1.5": "360", "2": "480"},
    A: {"1": "100000", "1.15": "115000", "1.5": "150000", "2": "200000"},
}
AFTER_SPACING = AFTER_JC_TAGS | {tag(W, name) for name in (
    "ind", "contextualSpacing", "mirrorIndents", "suppressOverlap", "jc")}


SPACING_FIELDS = {
    "lineSpacing": ("line", "lnSpc"),
    "spaceBefore": ("before", "spcBef"),
    "spaceAfter": ("after", "spcAft"),
}


INDENT_FIELDS = {"indentLeft": ("left", "marL"), "indentRight": ("right", "marR"),
                 "indentFirst": ("firstLine", "indent")}
AFTER_INDENT = AFTER_SPACING - {tag(W, "ind")}


def paragraph_indent(paragraph, ns, field):
    props = paragraph.findall(tag(ns, "pPr"))
    if not props:
        return "inherit"
    if len(props) != 1:
        return "unsupported"
    side, margin = INDENT_FIELDS[field]
    if ns == A:
        value = props[0].get(margin)
        if field == "indentFirst" and value and value.startswith("-"):
            amount = gap_points(value[1:], 12700)
            return amount if amount in ("unsupported", "0") else "-" + amount
    else:
        nodes = props[0].findall(tag(W, "ind"))
        if not nodes:
            return "inherit"
        if field == "indentFirst":
            if len(nodes) != 1 or len(nodes[0]) or any(not k.startswith("{"+W+"}") for k in nodes[0].attrib):
                return "unsupported"
            attrs = nodes[0].attrib
            if any(tag(W, k) in attrs for k in ("firstLineChars", "hangingChars")):
                return "unsupported"
            if tag(W, "hanging") in attrs:
                if tag(W, "firstLine") in attrs:
                    return "unsupported"
                amount = gap_points(attrs[tag(W, "hanging")], 20)
                return amount if amount in ("unsupported", "0") else "-" + amount
            value = nodes[0].get(tag(W, "firstLine"))
            return "inherit" if value is None else gap_points(value, 20)
        logical = "start" if side == "left" else "end"
        if (len(nodes) != 1 or len(nodes[0]) or
                any(not key.startswith("{"+W+"}") for key in nodes[0].attrib) or
                any(tag(W, key) in nodes[0].attrib for key in (logical, logical+"Chars", side+"Chars"))):
            return "unsupported"
        value = nodes[0].get(tag(W, side))
    return "inherit" if value is None else gap_points(value, 20 if ns == W else 12700)


def patch_indent(part, ns, paragraph, edit, fields):
    layout = paragraph_data(paragraph, ns)
    if not layout or layout[0] != edit["text"]:
        boundary()
    props = paragraph.find(tag(ns, "pPr"))
    old = props.find(tag(W, "ind")) if ns == W and props is not None else None
    attrs = {} if old is None else {k.split("}", 1)[1]: v for k, v in old.attrib.items() if k.startswith("{"+W+"}")}
    changed = False
    for field in fields:
        if field not in edit:
            continue
        value = edit[field]
        if layout[4][field] == "unsupported":
            boundary()
        if value == layout[4][field]:
            continue
        changed = True
        side, margin = INDENT_FIELDS[field]
        if field == "indentFirst" and ns == W:
            # 首行與懸掛共用同一個位移，切換方向時移除相反的屬性。
            attrs.pop("firstLine", None)
            attrs.pop("hanging", None)
            if value.startswith("-"):
                side, value = "hanging", value[1:]
        if value == "inherit":
            code = None
        elif field == "indentFirst" and ns == A and re.fullmatch(r"-[1-9][0-9]?", value) and int(value) >= -72:
            code = str(int(value) * 12700)
        elif re.fullmatch(r"0|[1-9][0-9]?", value) and int(value) <= 72:
            code = str(int(value) * (20 if ns == W else 12700))
        else:
            boundary()
        if ns == A:
            # 簡報的縮排屬性分次套用，避免重複建立 pPr。
            patch_drawing_attribute(part, paragraph, props, margin, code)
            return
        if code is None:
            attrs.pop(side, None)
        else:
            attrs[side] = code
    if not changed:
        return
    raw = "".join(f" w:{key}={quoteattr(val)}" for key, val in attrs.items())
    child = f'<w:ind xmlns:w="{W}"{raw}/>'.encode() if attrs else b""
    if old is not None:
        part.patches.append((*part.extent(old), child))
    elif props is None:
        insert_child(part, paragraph, f'<w:pPr xmlns:w="{W}">'.encode()+child+b"</w:pPr>", True)
    else:
        for later in props:
            if later.tag in AFTER_INDENT:
                pos = part.spans[later][0]
                part.patches.append((pos, pos, child))
                return
        insert_child(part, props, child, False)


def paragraph_spacing(paragraph, ns, field="lineSpacing"):
    props = paragraph.findall(tag(ns, "pPr"))
    attr, element = SPACING_FIELDS[field]
    if not props:
        return "inherit"
    if len(props) != 1:
        return "unsupported"
    nodes = props[0].findall(tag(ns, "spacing" if ns == W else element))
    if not nodes:
        return "inherit"
    if len(nodes) != 1:
        return "unsupported"
    node = nodes[0]
    if ns == W:
        if len(node) or any(not k.startswith("{"+W+"}") for k in node.attrib):
            return "unsupported"
        if field != "lineSpacing":
            if (tag(W, attr+"Lines") in node.attrib or
                    node.get(tag(W, attr+"Autospacing"), "0") not in ("0", "false", "off")):
                return "unsupported"
            value = node.get(tag(W, attr))
            return gap_points(value, 20) if value is not None else "inherit"
        if node.get(tag(W, "lineRule"), "auto") != "auto":
            return "unsupported"
        value = node.get(tag(W, "line"))
        if value is None:
            return "inherit"
    else:
        if (node.attrib or len(node) != 1 or node[0].tag != tag(A, "spcPct" if field == "lineSpacing" else "spcPts")
                or len(node[0]) or set(node[0].attrib) != {"val"}):
            return "unsupported"
        value = node[0].get("val")
        if field != "lineSpacing":
            return gap_points(value, 100)
    return next((key for key, code in LINE_SPACING[ns].items() if code == value), "unsupported")


def gap_points(value, scale):
    if not re.fullmatch(r"[0-9]{1,8}", value or ""):
        return "unsupported"
    points, fraction = divmod(int(value), scale)
    return str(points) if not fraction and points <= 72 else "unsupported"


def patch_spacing(part, ns, paragraph, edit, fields=("lineSpacing",)):
    layout = paragraph_data(paragraph, ns)
    if not layout or layout[0] != edit["text"]:
        boundary()
    props = paragraph.find(tag(ns, "pPr"))
    kind = "spacing" if ns == W else SPACING_FIELDS[fields[0]][1]
    old = props.find(tag(ns, kind)) if props is not None else None
    attrs = {} if ns != W or old is None else {k.split("}", 1)[-1]: v for k, v in old.attrib.items()}
    changed = False
    for field in fields:
        if field not in edit:
            continue
        value = edit[field]
        if layout[4][field] == "unsupported":
            boundary()
        if value == layout[4][field]:
            continue
        changed = True
        attr = SPACING_FIELDS[field][0]
        code = None
        if value != "inherit":
            if field == "lineSpacing":
                code = LINE_SPACING[ns].get(value)
                if not code:
                    boundary()
            elif re.fullmatch(r"0|[1-9][0-9]?", value) and int(value) <= 72:
                code = str(int(value) * (20 if ns == W else 100))
            else:
                boundary()
        if ns == W:
            attrs.pop(attr, None)
            if field == "lineSpacing":
                attrs.pop("lineRule", None)
                if code:
                    attrs["lineRule"] = "auto"
            if code is not None:
                attrs[attr] = code
        else:
            unit = "spcPct" if field == "lineSpacing" else "spcPts"
            child = (f'<a:{kind} xmlns:a="{A}"><a:{unit} val="{code}"/></a:{kind}>'.encode()
                     if code is not None else b"")
    if not changed:
        return
    if ns == W:
        raw = "".join(f" w:{k}={quoteattr(v)}" for k, v in attrs.items())
        child = f'<w:spacing xmlns:w="{W}"{raw}/>'.encode() if attrs else b""
    if old is not None:
        part.patches.append((*part.extent(old), child))
    elif props is None:
        prefix = "w" if ns == W else "a"
        opening = f'<{prefix}:pPr xmlns:{prefix}="{ns}">'.encode()
        insert_child(part, paragraph, opening + child + f'</{prefix}:pPr>'.encode(), True)
    elif ns == A:
        # DrawingML 段落屬性必須依行距、段前、段後、項目符號的順序排列。
        for _, earlier in reversed(list(SPACING_FIELDS.values())[:list(SPACING_FIELDS).index(fields[0])]):
            previous = props.find(tag(A, earlier))
            if previous is not None:
                pos = part.extent(previous)[1]
                part.patches.append((pos, pos, child))
                return
        insert_child(part, props, child, True)
    else:
        for later in props:
            if later.tag in AFTER_SPACING:
                pos = part.spans[later][0]
                part.patches.append((pos, pos, child))
                return
        insert_child(part, props, child, False)


def paragraph_data(paragraph, ns):
    """回傳文字、混合樣式節點的原始長度，以及直接設定的字元格式。"""
    try:
        runs = list(text_runs(paragraph, ns))
    except ValueError:
        return None
    texts, marks = [], []
    styles = set()
    offset = 0
    previous = None
    for run, link in runs:
        words = [node.text or "" for node in run.findall(tag(ns, "t"))]
        if not words:
            continue
        props = run.find(tag(ns, "rPr"))
        if len(styles) < 2:
            style = style_key(props) if props is not None and (props.attrib or len(props)) else None
            styles.add((style, tuple(sorted(link.attrib.items())) if link is not None else None))
        texts.extend(words)
        end = offset + sum(map(len, words))
        if end > offset:
            flags = direct_marks(props, ns)
            if flags:
                if previous == flags:
                    marks[-1]["end"] = end
                else:
                    marks.append({"start": offset, "end": end, **flags})
            previous = flags
        offset = end
    if len(styles) > 1 and len(texts) > 8192:
        return None
    spacing = {key: paragraph_spacing(paragraph, ns, key) for key in SPACING_FIELDS}
    spacing.update({key: paragraph_indent(paragraph, ns, key) for key in INDENT_FIELDS})
    if ns == W:
        spacing["outlineLevel"] = outline_level(paragraph)
        spacing.update((key, paragraph_flag(paragraph, key)) for key in PAGE_FLAGS)
    return "".join(texts), list(map(len, texts)) if len(styles) > 1 else None, marks, paragraph_alignment(paragraph, ns), spacing


def word_texts(archive, wanted):
    """串流讀到目前視窗的最後一個段落即停止，只有畫面需要的段落建立 XML 節點。"""
    if not wanted:
        return {}
    name = "word/document.xml"
    if archive.getinfo(name).file_size > 32 * 1024 * 1024:
        boundary()
    parser = expat.ParserCreate(namespace_separator=" ")
    def declaration(_, encoding, __):
        if encoding and encoding.lower().replace("-", "") not in ("utf8", "ascii", "usascii"):
            boundary()
    parser.XmlDeclHandler = declaration
    parser.StartDoctypeDeclHandler = boundary
    frames = []
    values = {}
    builder = None
    count = 0
    document, body, paragraph, table, row, cell = (tag(W, name) for name in ("document", "body", "p", "tbl", "tr", "tc"))

    def start(raw, attrs):
        nonlocal builder, count
        count += 1
        if count > 400_000 or len(frames) >= 192:
            boundary()
        name = qualified(raw)
        ident = None
        if len(frames) == 1 and frames[0][0] == document and name == body:
            ident = "body"
        elif frames and frames[-1][1] is not None:
            parent = frames[-1]
            kind, path, index = parent
            if kind in (body, cell) and name in (paragraph, table):
                parent[2] += 1
                ident = f"{path}/{index + 1}"
            elif kind == table and name == row:
                parent[2] += 1
                ident = (path, index + 1)
            elif kind == row and name == cell:
                parent[2] += 1
                ident = f"{path[0]}/{column_letters(index + 1)}{path[1]}"
        frames.append([name, ident, 0])
        if name == paragraph and ident in wanted:
            builder = ET.TreeBuilder()
        if builder is not None:
            builder.start(name, {qualified(k): v for k, v in attrs.items()})

    def end(_):
        nonlocal builder
        name, ident, _ = frames.pop()
        if builder is not None:
            node = builder.end(name)
            if name == paragraph and ident in wanted:
                values[ident] = paragraph_data(node, W)
                builder = None

    def data(text):
        if builder is not None:
            builder.data(text)

    parser.StartElementHandler, parser.EndElementHandler, parser.CharacterDataHandler = start, end, data
    with archive.open(name) as source:
        while len(values) < len(wanted):
            chunk = source.read(64 * 1024)
            if parser.CurrentByteIndex < 0 and b"\0" in chunk[:128]:
                boundary()
            parser.Parse(chunk, not chunk)
            if not chunk:
                break
    return values


def word_tail_ids(body, native_count, wanted):
    """從正文尾端對齊連續的純文字段落。Writer 可能合併前方的相鄰表格或分節段。"""
    content_count = sum(node.tag in (tag(W, "p"), tag(W, "tbl")) for node in body)
    if content_count == native_count:
        return {}
    offset = 0
    aliases = {}
    for paragraph in reversed(body):
        if paragraph.tag == tag(W, "sectPr") and offset == 0:
            continue
        if (paragraph.tag != tag(W, "p")
                or any(run.tag != tag(W, "r") or any(node.tag not in (tag(W, "t"), tag(W, "rPr")) for node in run)
                       for run in paragraph)):
            break
        native = f"body/{native_count - offset}"
        if native in wanted:
            aliases[native] = f"body/{content_count - offset}"
        offset += 1
    # 同一原始段落只能對應一個可編輯的 Writer 段落。
    for ident in wanted:
        if ident not in aliases and ident.count("/") == 1 and ident.startswith("body/"):
            number = ident[5:]
            if number.isascii() and number.isdigit() and content_count - offset < int(number) <= content_count:
                aliases[ident] = None
    return aliases


def patch_paragraph(part, ns, paragraph, before, after, lengths=None, replacement_span=None):
    nodes = text_nodes(paragraph, ns)
    if "".join(node.text or "" for node in nodes) != before:
        boundary()
    if lengths is not None:
        if (not isinstance(lengths, list) or not 2 <= len(lengths) == len(nodes) <= 8192
                or any(type(n) is not int or n < 0 for n in lengths) or sum(lengths) != len(after)):
            boundary()
        offset = 0
        for node, length in zip(nodes, lengths):
            replacement = after[offset:offset + length]
            if replacement != (node.text or ""):
                part.replace(node, replacement, ns)
            offset += length
        return
    if not nodes:
        part.insert_empty(paragraph, ns, after)
        return
    # 只替換有差異的連續範圍，保留前後個別 run 的樣式。
    if replacement_span is not None:
        # 相鄰的相同文字可能分屬不同樣式，依搜尋結果的實際範圍取代。
        prefix, last = replacement_span
        suffix = len(before) - last
        if not 0 <= prefix < last <= len(before) or len(after) < prefix + suffix:
            boundary()
    else:
        prefix = suffix = 0
        common = min(len(before), len(after))
        while prefix < common and before[prefix] == after[prefix]:
            prefix += 1
        while suffix < common - prefix and before[-1-suffix] == after[-1-suffix]:
            suffix += 1
        last = len(before) - suffix
    added = after[prefix:len(after)-suffix]
    offset = 0
    for index, node in enumerate(nodes):
        old = node.text or ""
        end = offset + len(old)
        left = max(0, min(len(old), prefix - offset))
        right = max(left, min(len(old), last - offset))
        insert = added if offset <= prefix < end or (prefix == end and index == len(nodes) - 1) else ""
        new = old[:left] + insert + old[right:]
        if new != old:
            part.replace(node, new, ns)
        offset = end


def child_element(parent, name):
    qname = f"{parent.prefix}:{name}" if parent.prefix else name
    return parent.ownerDocument.createElementNS(parent.namespaceURI, qname)


def word_flag(props, name, value):
    # 依照 w:rPr 子元素順序插入，避免移動原有樣式。
    order = ("rStyle", "rFonts", "b", "bCs", "i", "iCs", "caps", "smallCaps", "strike", "dstrike",
             "outline", "shadow", "emboss", "imprint", "noProof", "snapToGrid", "vanish", "webHidden",
             "color", "spacing", "w", "kern", "position", "sz", "szCs", "highlight", "u", "effect", "bdr", "shd", "fitText", "vertAlign")
    earlier = order[:order.index(name)]
    children = [node for node in props.childNodes if node.nodeType == Node.ELEMENT_NODE]
    matches = [node for node in children if node.namespaceURI == W and node.localName == name]
    if len(matches) > 1:
        boundary()
    if matches:
        node = matches[0]
    else:
        node = child_element(props, name)
        following = next((c for c in children if c.namespaceURI != W or c.localName not in earlier), None)
        props.insertBefore(node, following)
    attr = node.getAttributeNodeNS(W, "val")
    if attr:
        attr.value = value
    elif node.prefix:
        node.setAttributeNS(W, node.prefix + ":val", value)
    else:
        # 預設命名空間只套用於元素；val 屬性要有實際綁定的前綴。
        prefix = "aosw"
        prefixes = {a.prefix for a in node.attributes.values()}
        while prefix in prefixes or node.hasAttribute("xmlns:" + prefix):
            prefix += "_"
        node.setAttributeNS("http://www.w3.org/2000/xmlns/", "xmlns:" + prefix, W)
        node.setAttributeNS(W, prefix + ":val", value)


def set_font_color(props, state):
    # 0 不修改、1 移除直接設定，黑色由 2 表示。
    rgb = f"{state - 2:06X}" if state > 1 else None
    if props.namespaceURI == W:
        for child in list(props.childNodes):
            if child.namespaceURI == W and child.localName == "color":
                if rgb is None:
                    props.removeChild(child)
                else:
                    for key in ("themeColor", "themeTint", "themeShade"):
                        if child.hasAttributeNS(W, key):
                            child.removeAttributeNS(W, key)
        if rgb:
            word_flag(props, "color", rgb)
        return
    following = None
    for child in list(props.childNodes):
        if child.nodeType != Node.ELEMENT_NODE:
            continue
        if child.namespaceURI == A and child.localName in ("noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"):
            props.removeChild(child)
        elif following is None and not (child.namespaceURI == A and child.localName == "ln"):
            following = child
    if rgb:
        fill = child_element(props, "solidFill")
        color = child_element(fill, "srgbClr")
        color.setAttribute("val", rgb)
        fill.appendChild(color)
        props.insertBefore(fill, following)


def set_highlight(props, state):
    ns = props.namespaceURI
    rgb = f"{state - 2:06X}" if state > 1 else None
    if ns == W and rgb:
        word_flag(props, "highlight", HIGHLIGHT_NAMES[rgb])
        return
    following = None
    for child in list(props.childNodes):
        if child.nodeType != Node.ELEMENT_NODE or child.namespaceURI != ns:
            continue
        if child.localName == "highlight":
            props.removeChild(child)
        elif following is None and child.localName in (
                "uLnTx", "uLn", "uFillTx", "uFill", "latin", "ea", "cs", "sym", "hlinkClick",
                "hlinkMouseOver", "rtl", "extLst"):
            following = child
    if rgb:
        marker = child_element(props, "highlight")
        color = child_element(marker, "srgbClr")
        color.setAttribute("val", rgb)
        marker.appendChild(color)
        props.insertBefore(marker, following)


def formatted_properties(run, original, flags):
    if original is None and not any(flags):
        return None
    props = original.cloneNode(True) if original is not None else child_element(run, "rPr")
    for state, name in zip(flags, CHARACTER_FLAGS.values()):
        if not state:
            continue
        if name == "highlight":
            set_highlight(props, state)
            continue
        if name == "color":
            set_font_color(props, state)
            continue
        if name == "sz":
            # 0 保留、1 清除，其餘數值以百分之一點記錄。
            size = state - 1
            if run.namespaceURI == W:
                if size:
                    for field in ("sz", "szCs"):
                        word_flag(props, field, str(size // 50))
                else:
                    for child in list(props.childNodes):
                        if child.namespaceURI == W and child.localName in ("sz", "szCs"):
                            props.removeChild(child)
            elif size:
                props.setAttribute("sz", str(size))
            elif props.hasAttribute("sz"):
                props.removeAttribute("sz")
            continue
        if name == "vertAlign":
            if run.namespaceURI == W:
                word_flag(props, name, ("baseline", "superscript", "subscript")[state-1])
            else:
                props.setAttribute("baseline", ("0", "30000", "-25000")[state-1])
            continue
        value = "1" if state == 2 else "0"
        if name == "u":
            value = ("single" if run.namespaceURI == W else "sng") if state == 2 else "none"
        if name == "strike":
            if run.namespaceURI == W:
                # 單線與雙線不能同時存在。只有明確修改刪除線才替換原設定。
                for child in list(props.childNodes):
                    if child.namespaceURI == W and child.localName == "dstrike":
                        props.removeChild(child)
            else:
                value = "sngStrike" if state == 2 else "noStrike"
        if run.namespaceURI == W:
            word_flag(props, name, value)
            if name in ("b", "i"):
                word_flag(props, name + "Cs", value)
        else:
            props.setAttribute(name, value)
    return props


def fragment_xml(node):
    # OOXML 屬性（例如超連結提示）可以藉由字元參照保留換行與 Tab。
    if node.nodeType == Node.TEXT_NODE:
        return escape(node.data).replace("\r", "&#13;")
    if node.nodeType != Node.ELEMENT_NODE:
        return node.toxml()
    attrs = "".join(" " + a.name + "=" + quoteattr(a.value) for a in node.attributes.values())
    opening = "<" + node.tagName + attrs
    if not node.childNodes:
        return opening + "/>"
    return opening + ">" + "".join(map(fragment_xml, node.childNodes)) + "</" + node.tagName + ">"


def format_run(part, run, start, end, flags, budget):
    bindings = part.run_namespaces[run]
    declarations = "".join(" xmlns" + (":" + prefix if prefix else "") + "=" + quoteattr(uri)
                           for prefix, uri in bindings.items())
    raw = b"<root" + declarations.encode("utf-8") + b">" + part.data[start:end] + b"</root>"
    output = bytearray()
    with minidom.parseString(raw) as doc:
        template = doc.documentElement.firstChild
        properties = [n for n in template.childNodes if n.nodeType == Node.ELEMENT_NODE and n.localName == "rPr"]
        if len(properties) > 1 or (properties and properties[0].getElementsByTagNameNS(W, "rPrChange")):
            boundary()
        props = properties[0] if properties else None
        groups = []
        pending = []
        offset = 0
        for node in template.childNodes:
            if node is props:
                continue
            if node.nodeType != Node.ELEMENT_NODE:
                # 文字節點間的 XML 空白、註解和處理指令只保留一次。
                (groups[-1][1] if groups else pending).append(node.cloneNode(True))
                continue
            if any(child.nodeType not in (Node.TEXT_NODE, Node.CDATA_SECTION_NODE) for child in node.childNodes):
                boundary()
            text = "".join(child.data for child in node.childNodes)
            pieces = groupby(flags[offset:offset + len(text)])
            if not text:
                pieces = [((0,) * len(CHARACTER_FLAGS), ())]
            pos = 0
            for overrides, chars in pieces:
                n = sum(1 for _ in chars)
                if not groups or groups[-1][0] != overrides:
                    groups.append((overrides, pending))
                    pending = []
                piece = text[pos:pos + n]
                cell = node.cloneNode(False)
                if run.tag == tag(W, "r") and piece != piece.strip(" \t"):
                    cell.setAttributeNS("http://www.w3.org/XML/1998/namespace", "xml:space", "preserve")
                cell.appendChild(doc.createTextNode(piece))
                groups[-1][1].append(cell)
                pos += n
            offset += len(text)
        if offset != len(flags):
            boundary()
        for overrides, children in groups:
            fragment = template.cloneNode(False)
            style = formatted_properties(fragment, props, overrides)
            if style is not None:
                fragment.appendChild(style)
            for child in children:
                fragment.appendChild(child)
            encoded = fragment_xml(fragment).encode(part.encoding, "xmlcharrefreplace")
            if len(output) + len(encoded) > budget:
                raise ValueError("package_limit")
            output.extend(encoded)
            fragment.unlink()
    return start, end, output


def patch_marks(part, ns, paragraph, text, marks):
    # 只為實際修改的屬性建立向量，依原本欄位順序傳給文字區段。
    widths = {"fontSize": "H", "fontColor": "I", "highlight": "I"}
    used = {name for mark in marks for name in mark}
    vectors = {key: array(widths.get(key, "B"), [0]) * len(text) for key in CHARACTER_FLAGS if key in used}
    for mark in marks:
        start, end = mark["start"], mark["end"]
        if not 0 <= start < end <= len(text):
            boundary()
        for name, vector in vectors.items():
            if name in mark:
                if name in ("fontColor", "highlight"):
                    value = mark[name]
                    if value == "inherit":
                        state = 1
                    elif isinstance(value, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", value):
                        if name == "highlight" and value[1:].upper() not in HIGHLIGHT_NAMES:
                            boundary()
                        state = int(value[1:], 16) + 2
                    else:
                        boundary()
                elif name == "fontSize":
                    points = mark[name]
                    if type(points) not in (int, float) or not (points == 0 or 1 <= points <= 400):
                        boundary()
                    units = round(points * 100)
                    if units / 100 != points or (ns == W and units % 50):
                        boundary()
                    state = units + 1
                elif name == "baseline" and mark[name] in BASELINES:
                    state = BASELINES.index(mark[name]) + 1
                elif name != "baseline" and type(mark[name]) is bool:
                    state = 2 if mark[name] else 1
                else:
                    boundary()
                vector[start:end] = array(vector.typecode, [state]) * (end - start)
    offset = 0
    for run, _ in text_runs(paragraph, ns):
        content = "".join(t.text or "" for t in run.findall(tag(ns, "t")))
        end = offset + len(content)
        if text[offset:end] != content:
            boundary()
        if any(any(v[offset:end]) for v in vectors.values()):
            first, last = part.extent(run)
            budget = 32 * 1024 * 1024 - part.projected_size + last - first
            empty = bytes(end - offset)
            columns = (vectors[k][offset:end] if k in vectors else empty for k in CHARACTER_FLAGS)
            patch = format_run(part, run, first, last, list(zip(*columns)), budget)
            part.projected_size += len(patch[2]) - (last - first)
            part.patches.append(patch)
        offset = end
    if offset != len(text):
        boundary()


def check_package(archive):
    names = archive.namelist()
    content_types = xml_part(archive, "[Content_Types].xml").root
    if (len(names) != len(set(names))
            or any(name.lower().startswith("_xmlsignatures/") for name in names)
            or any("digital-signature" in item.get("ContentType", "").lower() for item in content_types)):
        boundary()


def write_package(archive, result, modified):
    originals = set(archive.namelist())
    if (len(originals | modified.keys()) > 4096 or any(len(data) > 32 * 1024 * 1024 for data in modified.values()) or
            sum(i.file_size for i in archive.infolist() if i.filename not in modified)
            + sum(map(len, modified.values())) > 256 * 1024 * 1024):
        raise ValueError("package_limit")
    with ZipFile(result, "x") as out:
        out.comment = archive.comment
        for info in archive.infolist():
            with out.open(copy(info), "w") as dst:
                if info.filename in modified:
                    dst.write(modified[info.filename])
                else:
                    with archive.open(info) as src:
                        copyfileobj(src, dst, 128 * 1024)
        for name, data in modified.items():
            if name not in originals:
                out.writestr(name, data, compress_type=ZIP_DEFLATED)


def paragraph_key(text):
    # 以數字長度及字面值比較，避免大型數字轉整數。等值保留原順序。
    text = unicodedata.normalize("NFKC", text.strip()).casefold()
    parts = re.split(r"([0-9]+)", text)
    for index in range(1, len(parts), 2):
        digits = parts[index].lstrip("0")
        parts[index] = (len(digits), digits)
    return parts


def move_paragraphs(archive, start, count, to):
    # to 為搬完後第一段的位置。只旋轉受影響的 XML，兩端以外的段落保持原樣。
    if min(start, to, count) < 1 or start == to:
        raise ValueError("invalid_part")
    distance = abs(start - to)
    return _reorder_paragraphs(archive, min(start, to), distance + count,
                               pivot=count if start < to else distance)


def sort_paragraphs(archive, start, count, descending=False, reverse=False):
    if reverse and descending:
        raise ValueError("invalid_part")
    return _reorder_paragraphs(archive, start, count, descending=descending, reverse=reverse)


def _reorder_paragraphs(archive, start, count, descending=False, pivot=None, reverse=False):
    name = "word/document.xml"
    part = xml_part(archive, name)
    bodies = part.root.findall(tag(W, "body"))
    if part.root.tag != tag(W, "document") or len(bodies) != 1:
        boundary()
    body = bodies[0]
    end = start - 1 + count
    if start < 1 or not 2 <= count <= 10000 or end > len(body):
        raise ValueError("invalid_part")
    # 表格佔一個正文編號，不能跨表格、節或修訂範圍搬動。
    if any(node.tag not in (tag(W, "p"), tag(W, "tbl")) for node in body[:start-1]):
        boundary()
    selected = body[start-1:end]
    spans, rows = [], []
    for paragraph in selected:
        if paragraph.tag != tag(W, "p") or paragraph.find(".//" + tag(W, "sectPr")) is not None:
            boundary()
        text = "".join(node.text or "" for node in text_nodes(paragraph, W))
        left, right = part.extent(paragraph)
        spans.append((left, right))
        rows.append((paragraph_key(text) if pivot is None and not reverse else None, part.data[left:right]))
    if reverse:
        rows.reverse()
    elif pivot is None:
        rows.sort(key=lambda row: row[0], reverse=descending)
    else:
        rows = rows[pivot:] + rows[:pivot]
    for (left, right), (_, raw) in zip(spans, rows):
        part.patches.append((left, right, raw))
    return {name: part.bytes()}


def append_paragraphs(archive, values):
    name = "word/document.xml"
    part = xml_part(archive, name, (tag(W, "body"), tag(W, "sectPr")))
    bodies = part.root.findall(tag(W, "body"))
    if part.root.tag != tag(W, "document") or len(bodies) != 1:
        boundary()
    body = bodies[0]
    sections = body.findall(tag(W, "sectPr"))
    if len(sections) > 1 or (sections and sections[0] is not body[-1]):
        boundary()
    # 每段使用自己的命名空間；原始文件可使用不同前綴或預設命名空間。
    markup = "".join(f'<w:p xmlns:w="{W}"><w:r><w:t xml:space="preserve">{escape(value)}</w:t></w:r></w:p>'
                     for value in values).encode("ascii", "xmlcharrefreplace")
    start, opening = part.opening(body)
    if opening.endswith(b"/>"):
        body_name = re.match(rb"<([^\s/>]+)", opening)[1]
        part.patches.append((start, start + len(opening), opening[:-2] + b">" + markup + b"</" + body_name + b">"))
    else:
        offset = part.spans[sections[0]][0] if sections else part.spans[body][1]
        part.patches.append((offset, offset, markup))
    return {name: part.bytes()}


def save(source, result, kind, grouped, native_count=None):
    with ZipFile(source) as archive:
        check_package(archive)
        slides = slide_names(archive) if kind == "pptx" else []
        modified = {}
        for part_number, edits in grouped.items():
            ns, name = (W, "word/document.xml") if kind == "docx" else (A, slides[part_number - 1])
            track = (tag(ns, "r"),) if any(edit.get("marks") for edit in edits.values()) else ()
            if any(edit.get("alignment") for edit in edits.values()):
                track += (tag(ns, "pPr"), tag(W, "jc"), *AFTER_JC_TAGS)
            spacing = [key for key in SPACING_FIELDS if any(key in edit for edit in edits.values())]
            indents = [key for key in INDENT_FIELDS if any(key in edit for edit in edits.values())]
            pagination = [key for key in PAGE_FLAGS if any(key in edit for edit in edits.values())]
            if pagination:
                track += (tag(W, "pPr"), *PAGE_PREFIX)
            outline = any("outlineLevel" in edit for edit in edits.values())
            if outline:
                track += (tag(W, "pPr"), tag(W, "outlineLvl"), *AFTER_OUTLINE)
            if spacing or indents:
                track += (tag(ns, "pPr"), tag(W, "spacing"), *(tag(A, item) for _, item in SPACING_FIELDS.values()), *AFTER_SPACING)
            part = xml_part(archive, name, track)

            def paragraphs(xml):
                if kind == "docx":
                    return dict(word_paragraphs(xml.root.find(tag(W, "body")), "body"))
                tree = xml.root.find(f"{tag(P, 'cSld')}/{tag(P, 'spTree')}")
                return dict(slide_paragraphs(tree, f"slide/{part_number}"))

            items = paragraphs(part)
            aliases = {}
            if kind == "docx" and native_count is not None:
                aliases = word_tail_ids(part.root.find(tag(W, "body")), native_count, edits)
            formatted = {}
            for ident, edit in edits.items():
                target = aliases.get(ident, ident)
                paragraph = items.get(target)
                if paragraph is None:
                    boundary()
                if edit["before"] != edit["text"] or edit.get("runLengths") is not None:
                    lengths = edit.get("runLengths")
                    if edit.get("preserve_width_runs"):
                        # 英數寬度轉換不改碼點數，沿用各文字節點的原始邊界。
                        nodes = text_nodes(paragraph, ns)
                        if len(nodes) > 1:
                            lengths = [len(node.text or "") for node in nodes]
                    patch_paragraph(part, ns, paragraph, edit["before"], edit["text"], lengths, edit.get("replacement_span"))
                if edit.get("marks") or edit.get("alignment"):
                    formatted[target] = edit
            had_text_changes = bool(part.patches)
            if formatted and had_text_changes:
                # 區段索引指向編輯後的文字；每個部件只需重新解析一次。
                part = XmlPart(part.bytes(), track)
                items = paragraphs(part)
            for target, edit in formatted.items():
                if edit.get("alignment"):
                    patch_alignment(part, ns, items[target], edit)
                if edit.get("marks"):
                    patch_marks(part, ns, items[target], edit["text"], edit["marks"])
            # Word 共用一個 spacing 節點。簡報的三個子節點可能共用插入點，
            # 每一類操作完成後重新定位，避免覆寫同一個空白 pPr。
            groups = [spacing] if ns == W and spacing else [[field] for field in spacing]
            groups += [indents] if ns == W and indents else [[field] for field in indents]
            if outline:
                groups.append(["outlineLevel"])
            groups.extend([key] for key in pagination)
            for fields in groups:
                patch = patch_page_flag if fields[0] in PAGE_FLAGS else patch_outline if fields[0] == "outlineLevel" else patch_indent if fields[0] in INDENT_FIELDS else patch_spacing
                if part.patches:
                    part = XmlPart(part.bytes(), track)
                    items = paragraphs(part)
                    had_text_changes = True
                for ident, edit in edits.items():
                    if any(field in edit for field in fields):
                        patch(part, ns, items[aliases.get(ident, ident)], edit, fields)
            if had_text_changes or part.patches:
                modified[name] = part.bytes()
        write_package(archive, result, modified)
