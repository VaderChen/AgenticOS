"""為編輯歷程測試建立並獨立讀回 OOXML 文字分段及字元樣式。"""
import json
import os
import sys
from pathlib import Path
from xml.dom.minidom import parseString
from zipfile import ZipFile

W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
P = "http://schemas.openxmlformats.org/presentationml/2006/main"
A = "http://schemas.openxmlformats.org/drawingml/2006/main"
S = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
TEXTS = ("前😀文", "粗體🎵字", "末🙂")
COLORS = ("125BB2", "BC233C", "248050")


def direct(parent, ns, name):
    return [node for node in parent.childNodes if node.namespaceURI == ns and node.localName == name]


def text(element):
    return "".join(node.data for node in element.childNodes if node.nodeType == node.TEXT_NODE)


def target(archive, kind, seeding):
    if kind == "docx":
        part = "word/document.xml"
        doc = parseString(archive.read(part))
        body = doc.getElementsByTagNameNS(W, "body")[0]
        return part, doc, direct(body, W, "p")[0], W
    if kind == "pptx":
        part = "ppt/slides/slide1.xml"
        doc = parseString(archive.read(part))
        for shape in doc.getElementsByTagNameNS(P, "sp"):
            body = direct(shape, P, "txBody")
            if body:
                return part, doc, direct(body[0], A, "p")[0], A
        raise ValueError("測試簡報沒有文字方塊")
    part = "xl/worksheets/sheet1.xml"
    doc = parseString(archive.read(part))
    cell = next(c for c in doc.getElementsByTagNameNS(S, "c") if c.getAttribute("r") == "A1")
    if cell.getAttribute("t") == "s":
        index = int(text(direct(cell, S, "v")[0]))
        part = "xl/sharedStrings.xml"
        doc = parseString(archive.read(part))
        return part, doc, doc.getElementsByTagNameNS(S, "si")[index], S
    inline = direct(cell, S, "is")
    if not inline and seeding:
        for child in list(cell.childNodes):
            cell.removeChild(child)
        cell.setAttribute("t", "inlineStr")
        inline.append(element(cell, S, "is", cell.prefix or ""))
    return part, doc, inline[0] if inline else cell, S


def element(parent, ns, name, prefix):
    doc = parent.ownerDocument
    child = doc.createElementNS(ns, prefix + ":" + name if prefix else name)
    parent.appendChild(child)
    return child


def seed(holder, ns):
    for node in list(holder.childNodes):
        if node.localName not in ("pPr", "endParaRPr"):
            holder.removeChild(node)
    prefix = holder.prefix or ""
    final = direct(holder, ns, "endParaRPr")
    for index, (value, color) in enumerate(zip(TEXTS, COLORS)):
        run = element(holder, ns, "r", prefix)
        if final:
            holder.insertBefore(run, final[0])
        style = element(run, ns, "rPr", prefix)
        if ns == W:
            if index == 1:
                element(style, ns, "b", prefix)
            element(style, ns, "color", prefix).setAttributeNS(W, prefix + ":val", color)
        elif ns == A:
            if index == 1:
                style.setAttribute("b", "1")
            fill = element(style, ns, "solidFill", prefix)
            element(fill, ns, "srgbClr", prefix).setAttribute("val", color)
        else:
            if index == 1:
                element(style, ns, "b", prefix)
            element(style, ns, "color", prefix).setAttribute("rgb", "FF" + color)
        element(run, ns, "t", prefix).appendChild(holder.ownerDocument.createTextNode(value))


def read_runs(holder, ns):
    runs = []
    for run in direct(holder, ns, "r"):
        style = direct(run, ns, "rPr")
        if not style:
            color, bold = "", False
        else:
            style = style[0]
            if ns == A:
                colors = style.getElementsByTagNameNS(A, "srgbClr")
                color = colors[0].getAttribute("val") if colors else ""
                bold = style.getAttribute("b") in ("1", "true")
            else:
                colors = direct(style, ns, "color")
                color = ""
                if colors:
                    color = colors[0].getAttributeNS(W, "val") if ns == W else colors[0].getAttribute("rgb")[2:]
                b = direct(style, ns, "b")
                bold = bool(b)
                if bold:
                    explicit = b[0].getAttributeNS(W, "val") if ns == W else b[0].getAttribute("val")
                    bold = explicit not in ("0", "false")
        runs.append({"text": "".join(text(t) for t in direct(run, ns, "t")), "bold": bold, "color": color})
    return runs


def main():
    operation, path = sys.argv[1], Path(sys.argv[2])
    with ZipFile(path) as archive:
        part, doc, holder, ns = target(archive, path.suffix[1:], operation == "seed")
        if operation == "seed":
            seed(holder, ns)
            output = path.with_suffix(".tmp")
            with ZipFile(output, "x") as new:
                for info in archive.infolist():
                    new.writestr(info, doc.toxml(encoding="utf-8") if info.filename == part else archive.read(info))
        result = read_runs(holder, ns)
    if operation == "seed":
        os.replace(output, path)
    storage = "shared" if part == "xl/sharedStrings.xml" else "inline" if ns == S else path.suffix[1:]
    print(json.dumps({"storage": storage, "runs": result}))


if __name__ == "__main__":
    main()
