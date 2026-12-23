"""透過私有 UNO 管線處理暫存文件。輸入與輸出路徑由 Rust 工作程序管理。"""
import contextlib
from functools import cache
from itertools import islice
import hashlib
import importlib.util
from zipimport import zipimporter
import json
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import time
from xml.parsers.expat import ExpatError
from zipfile import BadZipFile, ZipFile

import uno

FILTERS = {
    "xlsx": ("scalc", "Calc MS Excel 2007 XML", "calc_pdf_Export", "com.sun.star.sheet.SpreadsheetDocument"),
    "docx": ("swriter", "Office Open XML Text", "writer_pdf_Export", "com.sun.star.text.TextDocument"),
    "pptx": ("simpress", "Impress MS PowerPoint 2007 XML", "impress_pdf_Export", "com.sun.star.presentation.PresentationDocument"),
}
ABORT_MACROS = uno.getConstantByName("com.sun.star.document.MacroExecMode.NEVER_EXECUTE")
IGNORE_UPDATES = uno.getConstantByName("com.sun.star.document.UpdateDocMode.NO_UPDATE")
READ_LIMIT = 8192


def properties(**values):
    result = []
    for key, value in values.items():
        entry = uno.createUnoStruct("com.sun.star.beans.PropertyValue")
        entry.Name = key
        entry.Value = value
        result.append(entry)
    return tuple(result)


@contextlib.contextmanager
def office(stage):
    name = "agenticos_" + secrets.token_hex(12)
    connection = "pipe,name=" + name + ";urp;"
    process = subprocess.Popen(
        [
            "/usr/bin/libreoffice", "--headless", "--norestore",
            "--nodefault", "--nofirststartwizard",
            "-env:UserInstallation=" + (stage / "profile").as_uri(),
            "--accept=" + connection + "StarOffice.ServiceManager",
        ],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
    )
    desktop = None
    try:
        local = uno.getComponentContext()
        resolver = local.ServiceManager.createInstanceWithContext(
            "com.sun.star.bridge.UnoUrlResolver", local,
        )
        remaining = time.monotonic() + 12
        while True:
            try:
                remote = resolver.resolve("uno:" + connection + "StarOffice.ComponentContext")
                break
            except Exception as error:
                if process.poll() is not None or time.monotonic() >= remaining:
                    raise RuntimeError("office_start_failed") from error
                time.sleep(0.05)
        desktop = remote.ServiceManager.createInstanceWithContext("com.sun.star.frame.Desktop", remote)
        yield desktop, remote
    finally:
        if desktop is not None:
            with contextlib.suppress(Exception):
                desktop.terminate()
        if process.poll() is None:
            try:
                process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                process.terminate()
                try:
                    process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def paragraphs(text, path):
    entries = text.createEnumeration()
    for index in range(100_000):
        if not entries.hasMoreElements():
            return
        element = entries.nextElement()
        label = f"{path}/{index + 1}"
        if element.supportsService("com.sun.star.text.TextTable"):
            for cell in element.getCellNames():
                yield from paragraphs(element.getCellByName(cell), label + "/" + cell)
        elif element.supportsService("com.sun.star.text.Paragraph"):
            yield label, element, text
    raise ValueError("document_limit")


def slide_shapes(shapes, path):
    for index in range(shapes.getCount()):
        shape = shapes.getByIndex(index)
        label = f"{path}/{index + 1}"
        shape_type = shape.getShapeType()
        if shape_type == "com.sun.star.drawing.GroupShape":
            yield from slide_shapes(shape, label)
        elif shape_type == "com.sun.star.drawing.TableShape":
            table = shape.Model
            for row in range(table.getRows().getCount()):
                for col in range(table.getColumns().getCount()):
                    cell = table.getCellByPosition(col, row)
                    # 透過 XText 取得完整的段落列舉與文字游標。
                    yield from paragraphs(cell.getText(), f"{label}/{row + 1}:{col + 1}")
        elif hasattr(shape, "createEnumeration") and hasattr(shape, "getString"):
            yield from paragraphs(shape, label)


def text_blocks(doc, kind, part):
    if kind == "docx":
        return paragraphs(doc.getText(), "body")
    return slide_shapes(doc.getDrawPages().getByIndex(part - 1), f"slide/{part}")


def replace_range(kind, owner, element, before, after):
    prefix = 0
    common = min(len(before), len(after))
    while prefix < common and before[prefix] == after[prefix]:
        prefix += 1
    suffix = 0
    while suffix < common - prefix and before[-1-suffix] == after[-1-suffix]:
        suffix += 1
    cursor = owner.createTextCursorByRange(element.getStart())
    # Writer 逐 Unicode 字元移動，Impress 的繪圖文字使用 UTF-16 位置。
    units = len if kind == "docx" else lambda text: len(text.encode("utf-16-le")) // 2
    deleted = before[prefix:len(before)-suffix]
    if prefix:
        if not cursor.goRight(units(before[:prefix]), True) or cursor.getString() != before[:prefix]:
            raise ValueError("text_style_boundary")
        cursor.collapseToEnd()
    if deleted and (not cursor.goRight(units(deleted), True) or cursor.getString() != deleted):
        raise ValueError("text_style_boundary")
    cursor.setString(after[prefix:len(after)-suffix])


def apply(doc, kind, edits, parts):
    targets = {}
    for edit in edits:
        position = edit["part"]
        if not 1 <= position <= parts or (position, edit["id"]) in targets:
            raise ValueError("invalid_edit")
        targets[position, edit["id"]] = edit
    # 先核對整份請求，再修改文件。每筆都帶讀取時的原文字。
    validated = []
    parts_to_edit = sorted(set(part for part, _ in targets))
    expected = {}
    for part in parts_to_edit:
        for ident, element, owner in text_blocks(doc, kind, part):
            edit = targets.pop((part, ident), None)
            if edit is None:
                continue
            before, after = edit["before"], edit["text"]
            if before != element.getString():
                raise ValueError("paragraph_changed")
            if before != after:
                validated.append((owner, element, before, after))
                expected[part, ident] = after
    if targets:
        raise ValueError("invalid_edit")
    for owner, element, before, after in reversed(validated):
        replace_range(kind, owner, element, before, after)
    # 重新列舉，避免使用仍保留舊段落長度的 Impress 文字範圍檢查結果。
    for part in parts_to_edit:
        for ident, element, _ in text_blocks(doc, kind, part):
            after = expected.pop((part, ident), None)
            if after is not None and element.getString() != after:
                raise ValueError("text_style_boundary")
    if expected:
        raise ValueError("text_style_boundary")


def add_first_shape(doc):
    page = doc.getDrawPages().getByIndex(0)
    shape = doc.createInstance("com.sun.star.drawing.TextShape")
    shape.setPosition(uno.createUnoStruct("com.sun.star.awt.Point", 1600, 1800))
    shape.setSize(uno.createUnoStruct("com.sun.star.awt.Size", 18000, 3500))
    page.add(shape)


def check_text(doc, kind, grouped, key):
    for part, edits in grouped.items():
        remaining = set(edits)
        for ident, element, _ in text_blocks(doc, kind, part):
            if ident in remaining:
                if element.getString() != edits[ident][key]:
                    raise ValueError("paragraph_changed" if key == "before" else "text_style_boundary")
                remaining.remove(ident)
                if not remaining:
                    break
        if remaining:
            raise ValueError("invalid_edit")


def body_count(doc):
    entries = doc.getText().createEnumeration()
    count = 0
    while entries.hasMoreElements():
        entries.nextElement()
        count += 1
        if count > 100_000:
            raise ValueError("document_limit")
    return count


def stage_module(stage, name):
    # 只從本次作業的內建封裝載入，不加入文件所在目錄或使用者模組路徑。
    spec = zipimporter(str(stage / "office.pyz")).find_spec("office_" + name)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def slide_texts(archive, names, number, preserve, layouts):
    """辨識文字方塊與表格，略去 UNO 為圖表產生的空白段落。"""
    try:
        part = preserve.xml_part(archive, names[number - 1])
        tree = part.root.find(f"{preserve.tag(preserve.P, 'cSld')}/{preserve.tag(preserve.P, 'spTree')}")
        if tree is not None:
            paragraphs = preserve.slide_paragraphs(tree, f"slide/{number}")
            if not layouts:
                return {ident for ident, _ in paragraphs}
            return {ident: preserve.paragraph_data(p, preserve.A) for ident, p in paragraphs}
    except (BadZipFile, ExpatError, IndexError, KeyError, ValueError):
        pass
    return {}


def utf16_length(text):
    return len(text.encode("utf-16-le")) // 2


def width_literal(char):
    # 每個字元僅匹配一個原始碼點。保留原文、UTF-16 選取位置與取代樣式的索引。
    code = ord(char)
    if code in (32, 0x3000):
        return "[ 　]"
    if 0xff01 <= code <= 0xff5e:
        code -= 0xfee0
    if 33 <= code <= 126:
        return "[" + re.escape(chr(code)) + chr(code + 0xfee0) + "]"
    return re.escape(char)


# 只匹配水平空白，不跨換行。前後斷言讓整串只命中一次，避免在長空白內逐字重試。
HORIZONTAL = r"[\t \u00a0\u1680\u2000-\u200a\u202f\u205f\u3000]"
SPACE_RUN = re.compile(HORIZONTAL + "+")


def search_pattern(search):
    query = search["query"]
    case_sensitive = search.get("case_sensitive", False)
    whole_word = search.get("whole_word", False)
    literal = width_literal if search.get("ignore_width") else re.escape
    if search.get("flexible_spaces"):
        separator = f"(?<!{HORIZONTAL}){HORIZONTAL}+(?!{HORIZONTAL})"
        expression = separator.join("".join(map(literal, part)) for part in SPACE_RUN.split(query))
    else:
        expression = "".join(map(literal, query))
    if whole_word:
        expression = r"(?<!\w)" + expression + r"(?!\w)"
    return re.compile(expression, 0 if case_sensitive else re.IGNORECASE)


def document_outline(doc, offset):
    """依 Writer 套用樣式後的有效大綱層級列出正文標題。段落位移沿用編輯器列舉順序。"""
    headings = []
    following = None
    for index, (ident, element, _) in enumerate(text_blocks(doc, "docx", 1)):
        if index > 100_000:
            raise ValueError("document_limit")
        if index < offset or ident.count("/") != 1:
            continue
        level = element.getPropertyValue("OutlineLevel")
        if not level or not 1 <= level <= 9:
            continue
        text = element.getString().strip()
        if not text:
            continue
        if len(headings) == 256:
            following = index
            break
        headings.append(dict(id=ident, offset=index, level=level, text=text[:256], truncated=len(text)>256))
    return dict(part=1, parts=1, outline=headings, next_offset=following)


def document_statistics(parts, current, page_blocks):
    # 漢字、假名逐字計，其他文字按連續字母與數字計，保留字中的撇號。
    cjk = r"\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff\U00020000-\U000323af\u3041-\u3096\u30a1-\u30fa\u30fc"
    unit = rf"[^\W_{cjk}]"
    words = re.compile(rf"[{cjk}]|{unit}+(?:['’]{unit}+)*")
    total = dict(words=0, characters=0, nonspace=0, paragraphs=0)
    selected = None
    for part in range(1, parts + 1):
        counts = dict.fromkeys(total, 0)
        blocks, _ = page_blocks(part, False)
        for index, (_, element, _) in enumerate(blocks):
            if index > 100_000:
                raise ValueError("document_limit")
            text = element.getString()
            counts["characters"] += len(text)
            counts["nonspace"] += sum(map(len, text.split()))
            counts["words"] += sum(1 for _ in words.finditer(text))
            counts["paragraphs"] += bool(text.strip())
        for key in total:
            total[key] += counts[key]
        if part == current:
            selected = counts
    return {"part": current, "parts": parts, "statistics": total, "part_statistics": selected}


def search_blocks(kind, request, parts, page_blocks):
    search = request["search"]
    query = search["query"]
    limit = search.get("limit") or 32
    case_sensitive = search.get("case_sensitive", False)
    whole_word = search.get("whole_word", False)
    pattern = search_pattern(search)
    # 分頁沿用磁碟版本、來源種類、查詢和未儲存內容。每個位置均為非重疊符合項的起點。
    options = [kind, request["revision"], query, case_sensitive, whole_word, request["edits"], request.get("append", [])]
    if request.get("slide_step"):
        options.append(("slide_step", request["slide_step"]))
    if request.get("slide_sort"):
        options.append(("slide_sort", request["slide_sort"]))
    if request.get("slide_reverse"):
        options.append(request["slide_reverse"])
    if request.get("slide_move"):
        options.append(request["slide_move"])
    if request.get("slide_order"):
        options.append(request["slide_order"])
    if search.get("ignore_width"):
        options.append("ignore_width")
    if search.get("flexible_spaces"):
        options.append("flexible_spaces")
    scope = hashlib.sha256(json.dumps(options, sort_keys=True, ensure_ascii=False).encode()).digest()

    def cursor(part, index, pos):
        location = f"{part}.{index}.{pos}"
        return location + "." + hashlib.sha256(scope + location.encode()).hexdigest()[:32]

    first_part, first_index, first_pos = 1, 0, 0
    token = search.get("cursor")
    if token:
        fields = token.split(".")
        if len(fields) != 4 or not all(s.isascii() and s.isdigit() for s in fields[:3]):
            raise ValueError("invalid_cursor")
        first_part, first_index, first_pos = map(int, fields[:3])
        if not 1 <= first_part <= parts or first_index > 100_000 or token != cursor(first_part, first_index, first_pos):
            raise ValueError("invalid_cursor")

    matches = []
    for part in range(first_part, parts + 1):
        blocks, _ = page_blocks(part, False)
        for index, (ident, element, _) in enumerate(blocks):
            if index > 100_000:
                raise ValueError("document_limit")
            if part == first_part and index < first_index:
                continue
            text = element.getString()
            pos = first_pos if (part, index) == (first_part, first_index) else 0
            previous, units = 0, 0
            for match in pattern.finditer(text, pos):
                start, end = match.span()
                if len(matches) == limit:
                    return {"matches": matches, "next_cursor": cursor(part, index, start)}
                if end - start > READ_LIMIT:
                    raise ValueError("document_limit")
                units += utf16_length(text[previous:start])
                finish = units + utf16_length(match[0])
                left, right = max(0, start - 32), min(len(text), end + 32)
                snippet = ("…" if left else "") + text[left:right] + ("…" if right < len(text) else "")
                snippet_start = int(left > 0) + utf16_length(text[left:start])
                matches.append({"part": part, "offset": index, "id": ident, "start": units,
                                "end": finish, "snippet": snippet, "matched": match[0],
                                "snippet_start": snippet_start, "snippet_end": snippet_start + finish - units})
                previous, units = end, finish
    return {"matches": matches, "next_cursor": None}


def block_view(ident, text, focus):
    encoded = text.encode("utf-8")
    truncated = len(encoded) > READ_LIMIT
    start = 0
    if truncated and focus and ident == focus["id"]:
        before = text.encode("utf-16-le")[:2 * focus["start"]].decode("utf-16-le", "ignore")
        start = max(0, len(before) - 32)
        encoded = text[start:].encode("utf-8")
    result = {"id": ident, "text": encoded[:READ_LIMIT].decode("utf-8", "ignore"),
              "editable": not truncated and not any(c in text for c in "\r\n\0")}
    if start:
        result["text_start"] = utf16_length(text[:start])
    return result


def font_style(weight, posture):
    return weight >= 150, posture.value in ("ITALIC", "OBLIQUE", "REVERSE_ITALIC", "REVERSE_OBLIQUE")


@cache
def script_iterator():
    context = uno.getComponentContext()
    return context.ServiceManager.createInstanceWithContext("com.sun.star.i18n.BreakIterator", context)


def script_ranges(text):
    """以與排版引擎相同的文字系統分段，將 UNO 的 UTF-16 邊界轉為 Unicode 字碼點。"""
    iterator = script_iterator()
    encoded = text.encode("utf-16-le")
    position = offset = 0
    ranges = []
    previous = 1  # com.sun.star.i18n.ScriptType.LATIN
    while position < len(encoded) // 2:
        kind = iterator.getScriptType(text, position)
        stop = iterator.endOfScript(text, position, kind)
        if not position < stop <= len(encoded) // 2:
            raise ValueError("text_style_boundary")
        offset += len(encoded[position * 2:stop * 2].decode("utf-16-le"))
        # 弱文字（標點與部分符號）沿用前方的文字系統。
        if kind in (1, 2, 3):
            previous = kind
        ranges.append((offset, previous - 1))
        position = stop
    return ranges


def baseline_for(offset):
    return "superscript" if offset > 0 else "subscript" if offset < 0 else None


def effective_marks(element, text, direct):
    # 保留字級與顏色的直接設定，避免把母片或段落樣式的預設值寫死。
    marks = effective_effects(element, text, direct)
    fields = ("fontSize", "fontColor", "highlight")
    explicit = [m for m in direct if any(key in m for key in fields)]
    if not explicit or marks is direct:
        return marks
    result = []
    i = j = 0
    edges = sorted({m[key] for spans in (marks, explicit) for m in spans for key in ("start", "end")})
    for start, end in zip(edges, edges[1:]):
        while i < len(marks) and marks[i]["end"] <= start:
            i += 1
        while j < len(explicit) and explicit[j]["end"] <= start:
            j += 1
        span = marks[i].copy() if i < len(marks) and marks[i]["start"] <= start else {}
        if j < len(explicit) and explicit[j]["start"] <= start:
            for key in fields:
                if key in explicit[j]:
                    span[key] = explicit[j][key]
        if span:
            span.update(start=start, end=end)
            result.append(span)
    return result


def effective_effects(element, text, direct):
    """從文字區段讀取套用範本、段落及字元樣式後的結果。"""
    marks = []
    scripts = None
    script_index = position = 0
    portions = element.createEnumeration()
    while portions.hasMoreElements():
        portion = portions.nextElement()
        content = portion.getString()
        if not content:
            continue
        if not text.startswith(content, position):
            return direct
        end = position + len(content)
        props = portion.getPropertyValues(("CharWeight", "CharPosture", "CharWeightAsian", "CharPostureAsian",
                                           "CharWeightComplex", "CharPostureComplex", "CharUnderline", "CharStrikeout", "CharEscapement"))
        underline, strike = map(bool, props[-3:-1])
        baseline = baseline_for(props[-1])
        styles = [font_style(w, p) for w, p in zip(props[:-3:2], props[1:-3:2])]
        uniform = styles[0] == styles[1] == styles[2]
        while position < end:
            stop, (bold, italic) = end, styles[0]
            if not uniform:
                if scripts is None:
                    scripts = script_ranges(text)
                while scripts[script_index][0] <= position:
                    script_index += 1
                boundary, kind = scripts[script_index]
                stop, (bold, italic) = min(end, boundary), styles[kind]
            if bold or italic or underline or strike or baseline:
                if (marks and marks[-1]["end"] == position
                        and marks[-1].get("bold", False) == bold and marks[-1].get("italic", False) == italic
                        and marks[-1].get("underline", False) == underline
                        and marks[-1].get("strike", False) == strike
                        and marks[-1].get("baseline") == baseline):
                    marks[-1]["end"] = stop
                else:
                    mark = {"start": position, "end": stop}
                    if bold:
                        mark["bold"] = True
                    if italic:
                        mark["italic"] = True
                    if underline:
                        mark["underline"] = True
                    if strike:
                        mark["strike"] = True
                    if baseline:
                        mark["baseline"] = baseline
                    marks.append(mark)
            position = stop
    return marks if position == len(text) else direct


def word_layouts(archive, preserve, rows, at_end, doc):
    wanted = {row["id"] for row in rows if row["editable"]}
    layouts = preserve.word_texts(archive, wanted)
    if not any(ident.count("/") == 1 for ident in wanted):
        return layouts
    # 一般視窗串流取回。到達正文尾端或段落無法核對時，用結尾的純文字段落校正。
    if not at_end and all(layouts.get(row["id"]) and layouts[row["id"]][0] == row["text"]
                          for row in rows if row["editable"]):
        return layouts
    part = preserve.xml_part(archive, "word/document.xml")
    body = part.root.find(preserve.tag(preserve.W, "body"))
    if body is None:
        preserve.boundary()
    aliases = preserve.word_tail_ids(body, body_count(doc), wanted)
    if aliases:
        targets = set(aliases.values())
        parsed = {ident: preserve.paragraph_data(p, preserve.W)
                  for ident, p in preserve.word_paragraphs(body, "body") if ident in targets}
        layouts.update({ident: parsed.get(target) for ident, target in aliases.items()})
    return layouts


def replacement_plan(search, kind, parts, page_blocks, source, doc, preserve):
    """建立可供檢閱的批次修改。先核對所有區塊，再回傳完整結果。"""
    pattern = search_pattern(search)
    value = search["replace_all"]
    edits, originals = [], []
    count = size = original_size = 0
    budget = 512 * 1024 - 1024
    for number in range(1, parts + 1):
        blocks, layouts = page_blocks(number, True)
        selected = []
        for offset, (ident, element, _) in enumerate(blocks):
            if offset > 100_000:
                raise ValueError("document_limit")
            text = element.getString()
            if not pattern.search(text):
                continue
            row = block_view(ident, text, None)
            if not row["editable"]:
                raise ValueError("replace_readonly")
            spans = [m.span() for m in pattern.finditer(text) if m[0] != value]
            if not spans:
                continue
            # 先計算長度，避免大量相同字元展開成過大的暫存字串。
            count += len(spans)
            length = len(text) + sum(len(value) - (b - a) for a, b in spans)
            if length > READ_LIMIT or len(edits) >= 256 or count > 65536:
                raise ValueError("replace_limit")
            after = pattern.sub(lambda _: value, text)
            if len(after.encode()) > READ_LIMIT:
                raise ValueError("replace_limit")
            edit = {"part": number, "id": ident, "before": text, "text": after}
            size += len(json.dumps(edit, ensure_ascii=False).encode()) + 1
            if size > budget:
                raise ValueError("replace_limit")
            edits.append(edit)
            row.update(offset=offset, spans=spans)
            selected.append((row, element, edit))
        if not selected:
            continue
        if kind == "docx" and source.exists():
            with ZipFile(source) as archive:
                layouts = word_layouts(archive, preserve, [row for row, _, _ in selected], True, doc)
        for row, element, edit in selected:
            layout = layouts.get(row["id"]) if layouts is not None else None
            if source.exists() and (not layout or layout[0] != row["text"]):
                raise ValueError("replace_readonly")
            runs = layout[1] if layout else None
            if runs:
                # 每個替換字串繼承命中起點的樣式，未命中的字元不改動。
                row["runLengths"] = runs
                owners = [i for i, n in enumerate(runs) for _ in range(n)]
                lengths = list(runs)
                for a, b in row["spans"]:
                    lengths[owners[a]] += len(value)
                    for pos in range(a, b):
                        lengths[owners[pos]] -= 1
                edit["runLengths"] = lengths
                size += len(json.dumps(lengths)) + 16
            row["marks"] = effective_marks(element, row["text"], layout[2] if layout else [])
            originals.append(row)
            original_size += len(json.dumps(row, ensure_ascii=False).encode()) + 1
            if size > budget or original_size > 3 * 1024 * 1024:
                raise ValueError("replace_limit")
    return {"count": count, "edits": edits, "originals": originals}


def stage_existing(source, result, kind, doc, edits, parts, saving, preserve):
    grouped = {}
    for edit in edits:
        position = edit["part"]
        group = grouped.setdefault(position, {})
        if not 1 <= position <= parts or edit["id"] in group:
            raise ValueError("invalid_edit")
        group[edit["id"]] = edit
    check_text(doc, kind, grouped, "before")
    if all(edit["before"] == edit["text"] and edit.get("runLengths") is None and not edit.get("marks") and not edit.get("alignment") and not any(key in edit for key in ("lineSpacing", "spaceBefore", "spaceAfter", "indentLeft", "indentRight", "indentFirst", "outlineLevel", "keepNext", "keepLines", "pageBreakBefore", "widowControl"))
           for edit in edits):
        if saving:
            shutil.copyfile(source, result)
        return None
    preserve.save(source, result, kind, grouped, body_count(doc) if kind == "docx" else None)
    return grouped


@contextlib.contextmanager
def opened(desktop, url, service, options):
    doc = desktop.loadComponentFromURL(url, "_blank", 0, options)
    if doc is None:
        raise ValueError("unsupported_document")
    try:
        if not doc.supportsService(service):
            raise ValueError("unsupported_document")
        yield doc
    finally:
        doc.close(True)


def export_pdf(doc, stage, pdf_filter, options=()):
    doc.storeToURL((stage / "render.pdf").as_uri(),
                   properties(FilterName=pdf_filter, FilterData=uno.Any("[]com.sun.star.beans.PropertyValue", options)))
    return {"exported": True}


def process_document(desktop, stage, kind, command, request):
    factory, filter_name, pdf_filter, service = FILTERS[kind]
    source = stage / ("source." + kind)
    result = stage / ("result." + kind)
    pages = request.get("pdf_pages")
    pdf_options = properties(PageRange=pages) if pages else ()
    if kind == "xlsx":
        # 活頁簿草稿已由試算表引擎套用，保留原檔列印區域及分頁。
        options = properties(Hidden=True, Silent=True, ReadOnly=True,
                             MacroExecutionMode=ABORT_MACROS, UpdateDocMode=IGNORE_UPDATES)
        with opened(desktop, source.as_uri(), service, options) as doc:
            doc.calculateAll()
            return export_pdf(doc, stage, pdf_filter, pdf_options)
    additions = request.get("append", [])
    select_last = request.get("select_last", False)
    saving = command == "save"
    edits = request["edits"]
    # 文字格式直接套用至 OOXML。新檔沿用 LibreOffice 的空白範本，和既有檔共用相同的寫入流程。
    grid = request.get("slide_grid")
    mirror = request.get("slide_mirror")
    center = request.get("slide_center")
    align = request.get("slide_align")
    if align and center:
        raise ValueError("invalid_edit")
    placement = align or center
    spread = request.get("slide_spread")
    positions = request.get("slide_objects", [])
    layers = request.get("slide_layers", [])
    use_package = bool(grid or mirror or spread or placement or layers or positions) or (kind == "pptx" and request["preview"]) or source.exists() or bool(additions) or any(edit.get("marks") or edit.get("alignment") or any(key in edit for key in ("lineSpacing", "spaceBefore", "spaceAfter", "indentLeft", "indentRight", "indentFirst", "outlineLevel", "keepNext", "keepLines", "pageBreakBefore", "widowControl")) for edit in edits)
    preserve = stage_module(stage, "preserve") if use_package else None
    options = properties(Hidden=True, Silent=True, ReadOnly=use_package,
                         MacroExecutionMode=ABORT_MACROS, UpdateDocMode=IGNORE_UPDATES)
    expected_parts = None
    if use_package and not source.exists():
        source = stage / ("blank." + kind)
        with opened(desktop, "private:factory/" + factory, service, options) as blank:
            if kind == "pptx":
                add_first_shape(blank)
            blank.storeToURL(source.as_uri(), properties(FilterName=filter_name))
    paragraph_sort = request.get("paragraph_sort")
    paragraph_move = request.get("paragraph_move")
    if paragraph_sort or paragraph_move:
        if (paragraph_sort and paragraph_move) or kind != "docx" or not source.exists():
            raise ValueError("invalid_part")
        ordered = stage / "ordered.docx"
        with ZipFile(source) as archive:
            preserve.check_package(archive)
            if paragraph_move:
                modified = preserve.move_paragraphs(archive, **paragraph_move)
            else:
                modified = preserve.sort_paragraphs(archive, **paragraph_sort)
            preserve.write_package(archive, ordered, modified)
        source = ordered
    order = request.get("slide_order")
    move = request.get("slide_move")
    reverse = request.get("slide_reverse")
    sort = request.get("slide_sort")
    step = request.get("slide_step")
    if order or move or reverse or sort or step:
        if kind != "pptx" or not source.exists():
            raise ValueError("invalid_part")
        ordered = stage / "ordered.pptx"
        with ZipFile(source) as archive:
            preserve.check_package(archive)
            slides = stage_module(stage, "slide_append")
            if step and step["direction"] in ("title_asc", "title_desc"):
                order = slides.title_order(archive, preserve, order, selected=step["pages"],
                                           descending=step["direction"] == "title_desc")
            elif step:
                order = slides.step_order(len(preserve.slide_names(archive)), order, **step)
            elif sort:
                order = slides.title_order(archive, preserve, order, **sort)
            elif move:
                order = slides.move_order(len(preserve.slide_names(archive)), **move)
            elif reverse:
                order = slides.reverse_order(len(preserve.slide_names(archive)), **reverse)
            modified = slides.reorder_slides(archive, order, preserve)
            preserve.write_package(archive, ordered, modified)
        source = ordered
        expected_parts = len(order)
    if additions:
        appended = stage / ("appended." + kind)
        with ZipFile(source) as archive:
            preserve.check_package(archive)
            if kind == "docx":
                modified = preserve.append_paragraphs(archive, additions)
            else:
                expected_parts = len(preserve.slide_names(archive)) + len(additions)
                modified = stage_module(stage, "slide_append").append_slides(archive, additions, preserve)
            preserve.write_package(archive, appended, modified)
        source = appended
    if positions or grid or mirror or spread or placement:
        positioned = stage / "positioned.pptx"
        with ZipFile(source) as archive:
            preserve.check_package(archive)
            modified = stage_module(stage, "slide_append").position_objects(archive, positions, preserve, grid, mirror, spread, placement)
            preserve.write_package(archive, positioned, modified)
        source = positioned
    existing = source.exists()
    url = source.as_uri() if existing else "private:factory/" + factory
    with contextlib.ExitStack() as documents:
        doc = documents.enter_context(opened(desktop, url, service, options))
        if kind == "pptx" and not existing:
            add_first_shape(doc)
        parts = 1 if kind == "docx" else doc.getDrawPages().getCount()
        if expected_parts is not None and parts != expected_parts:
            raise ValueError("text_style_boundary")
        part = parts if select_last else request["part"]
        if not 1 <= part <= parts:
            raise ValueError("invalid_part")
        if existing and (saving or edits):
            grouped = stage_existing(source, result, kind, doc, edits, parts, saving, preserve)
            if grouped:
                # 先釋放原檔，再以同一份已核對的暫存文件讀取段落、預覽或儲存。
                documents.close()
                source = result
                doc = documents.enter_context(opened(desktop, source.as_uri(), service, options))
                if kind == "pptx" and doc.getDrawPages().getCount() != parts:
                    raise ValueError("text_style_boundary")
                check_text(doc, kind, grouped, "text")
        elif not existing:
            apply(doc, kind, edits, parts)
        # 段落 ID 依原始形狀順序編號。文字套用後才重排輸出，草稿仍沿用原編號。
        layered = None
        if layers:
            with ZipFile(source) as package:
                preserve.check_package(package)
                modified = stage_module(stage, "slide_append").layer_objects(package, layers, preserve)
                if saving or command == "pdf" or request["preview"]:
                    layered = stage / "layered.pptx"
                    preserve.write_package(package, layered, modified)
            if saving:
                documents.close()
                layered.replace(result)
                return {"saved": True}
        if command == "pdf":
            if layered:
                doc = documents.enter_context(opened(desktop, layered.as_uri(), service, options))
            return export_pdf(doc, stage, pdf_filter, pdf_options)
        if saving:
            if not existing:
                doc.storeToURL(result.as_uri(), properties(FilterName=filter_name))
            return {"saved": True}
        archive = None
        names = []
        if existing and kind == "pptx":
            archive = documents.enter_context(ZipFile(source))
            try:
                names = preserve.slide_names(archive)
            except (BadZipFile, ExpatError, KeyError, ValueError):
                pass

        def page_blocks(number, layouts):
            blocks = text_blocks(doc, kind, number)
            if archive is None:
                return blocks, None
            originals = slide_texts(archive, names, number, preserve, layouts)
            return (item for item in blocks if item[0] in originals or item[1].getString()), originals

        if request.get("outline"):
            return document_outline(doc, request["offset"])
        if request.get("statistics"):
            return document_statistics(parts, part, page_blocks)
        if request.get("search"):
            if "replace_all" in request["search"]:
                return replacement_plan(request["search"], kind, parts, page_blocks, source, doc, preserve)
            return search_blocks(kind, request, parts, page_blocks)
        # 保留前一批多讀的一段，密集格式提前截斷時亦不跳過剩餘段落。
        stream = None
        if request.get("prefetch_blocks"):
            stream = islice(text_blocks(doc, kind, part), request["offset"], None)
        pending = []

        def describe_page(part, offset):
            rows = []
            elements = []
            if stream is not None:
                pending.extend(islice(stream, 25 - len(pending)))
                blocks, originals = pending, None
            else:
                blocks, originals = page_blocks(part, True)
            if select_last and kind == "docx":
                last = None
                for offset, last in enumerate(blocks):
                    if offset > 100_000:
                        raise ValueError("document_limit")
                blocks = (last,) if last else ()
            row_start = offset if select_last or stream is not None else 0
            for index, (ident, element, _) in enumerate(blocks, row_start):
                if index < offset:
                    continue
                if len(rows) == 24:
                    break
                rows.append(block_view(ident, element.getString(), request.get("focus")))
                elements.append(element)
            else:
                index = offset
            has_more = len(rows) == 24 and index >= offset + len(rows)
            if existing and originals is None:
                try:
                    with ZipFile(source) as word_archive:
                        originals = word_layouts(word_archive, preserve, rows, index == offset, doc)
                except (BadZipFile, ExpatError, KeyError, ValueError):
                    originals = {}
            mark_count = 0
            for position, (block, element) in enumerate(zip(rows, elements)):
                direct = []
                if existing:
                    layout = originals.get(block["id"])
                    block["editable"] = block["editable"] and layout is not None and layout[0] == block["text"]
                    if block["editable"]:
                        if layout[1] is not None:
                            block["runLengths"] = layout[1]
                        direct = layout[2]
                        block["alignment"] = layout[3]
                        block.update(layout[4])
                if not block["editable"]:
                    continue
                if not block["text"]:
                    weight, posture, line, crossed, escapement = element.getPropertyValues(
                        ("CharWeight", "CharPosture", "CharUnderline", "CharStrikeout", "CharEscapement"))
                    bold, italic = font_style(weight, posture)
                    underline, strike = bool(line), bool(crossed)
                    baseline = baseline_for(escapement)
                    if bold or italic or underline or strike or baseline:
                        block["caretStyle"] = {"bold": bold, "italic": italic, "underline": underline, "strike": strike}
                        if baseline:
                            block["caretStyle"]["baseline"] = baseline
                    continue
                marks = effective_marks(element, block["text"], direct)
                if marks:
                    # 預留 PDF 預覽的回覆空間。密集交錯的樣式從下一頁繼續讀取。
                    if position and mark_count + len(marks) > READ_LIMIT:
                        rows = rows[:position]
                        has_more = True
                        break
                    block["marks"] = marks
                    mark_count += len(marks)
            if stream is not None:
                del pending[:len(rows)]
            geometry = {}
            if archive is not None and 1 <= part <= len(names):
                try:
                    slides = stage_module(stage, "slide_append")
                    bounds = slides.slide_geometry(archive, names[part-1], preserve)[1]
                    for layer in layers:
                        if layer["part"] == part:
                            selected = {o["id"]: o for o in bounds["objects"] if o["id"] in layer["ids"]}
                            ids = iter(layer["ids"])
                            bounds["objects"] = [selected[next(ids)] if o["id"] in selected else o for o in bounds["objects"]]
                    geometry["slide_geometry"] = bounds
                except (ValueError, KeyError, BadZipFile, ExpatError):
                    pass  # 特殊版面仍可閱讀與放映。
            return {**geometry, **({"slide_order": order} if sort or step else {}),
                    "part": part, "parts": parts, "offset": offset, "blocks": rows,
                    "next_offset": offset + len(rows) if has_more else None}
        # 翻閱排版頁時只需輸出已套用草稿的 PDF，略過逐段 UNO 與原檔樣式查詢。
        if request.get("preview_only"):
            result_page = {"part": part}
        else:
            result_page = describe_page(part, 0 if select_last else request["offset"])
        if stream is not None:
            extras = []
            remaining = 3 * 1024 * 1024 - len(json.dumps(result_page, ensure_ascii=False).encode())
            start = time.monotonic()
            following = result_page["next_offset"]
            while (following is not None and following <= 100_000 and len(extras) < 3
                   and remaining > 0 and time.monotonic() - start < 0.3):
                try:
                    item = describe_page(part, following)
                    size = len(json.dumps(item, ensure_ascii=False).encode())
                except Exception:
                    break  # 附加段落讀取失敗時保留主批，切換到該位置再獨立讀取。
                if size > remaining:
                    break
                extras.append(item)
                remaining -= size
                following = item["next_offset"]
            result_page["block_batches"] = extras
        if request["preview"] and not request.get("reuse_render"):
            render = documents.enter_context(opened(desktop, layered.as_uri(), service, options)) if layered else doc
            try:
                export_pdf(render, stage, pdf_filter, properties(ExportHiddenSlides=True) if kind == "pptx" else ())
            except Exception:
                if not request.get("initial_preview"):
                    raise
                # 自動預覽失敗仍可編輯文字，勿使用未完成的 PDF。
                (stage / "render.pdf").unlink(missing_ok=True)
        # 沿用同一份 UNO 文件與 OOXML 封裝，額外頁面不能擠掉主頁的回覆空間。
        if kind == "pptx" and request.get("preview_pages") and not request.get("preview_only"):
            remaining = 3 * 1024 * 1024 - len(json.dumps(result_page, ensure_ascii=False).encode())
            extras = []
            for number in request["preview_pages"]:
                if number > parts or remaining <= 0:
                    continue
                try:
                    item = describe_page(number, 0)
                    size = len(json.dumps(item, ensure_ascii=False).encode())
                except Exception:
                    continue  # 特殊版面留給單頁讀取，仍送回主頁。
                if size <= remaining:
                    extras.append(item)
                    remaining -= size
            result_page["preview_pages"] = extras
        return result_page


def run(stage, kind, command, request):
    with office(stage) as (desktop, context):
        # 同一程序內列舉段落，避免每個 UNO 節點各自往返管線。
        # 工作引擎與 Python 程式均來自已編譯的執行檔，只使用本次呼叫的新設定檔。
        script_dir = stage / "profile/user/Scripts/python"
        script_dir.mkdir(parents=True, exist_ok=True)
        with ZipFile(stage / "office.pyz") as archive:
            (script_dir / "AgenticOfficeBatch.py").write_bytes(archive.read("batch.py"))
        (stage / "job.json").write_text(json.dumps([kind, command, request]), encoding="utf-8")
        try:
            factory = context.ServiceManager.createInstanceWithContext(
                "com.sun.star.script.provider.MasterScriptProviderFactory", context)
            provider = factory.createScriptProvider("")
            script = provider.getScript("vnd.sun.star.script:AgenticOfficeBatch.py$run_job?language=Python&location=user")
        except Exception:
            # 未安裝 Python provider 的環境，沿用相同引擎的 UNO 管線。
            return process_document(desktop, stage, kind, command, request)
        return json.loads(script.invoke((), (), ())[0])


def main():
    try:
        print(json.dumps(run(Path(sys.argv[1]), sys.argv[2], sys.argv[3], json.load(sys.stdin)), ensure_ascii=False))
    except ValueError as error:
        print(json.dumps({"error": str(error)}))
    except Exception as error:
        print(json.dumps({"error": "office_start_failed" if str(error) == "office_start_failed" else "office_failed"}))
