"""在另一個 XLSX 副本注入命名範圍。只重寫活頁簿名稱宣告所在的 XML。"""
import sys
from xml.dom.minidom import parseString
from zipfile import ZipFile


def seed(source, output, extra=False, count=0):
    with ZipFile(source) as src, ZipFile(output, "x") as dst:
        for part in src.infolist():
            data = src.read(part)
            if part.filename == "xl/workbook.xml":
                xml = parseString(data)
                root = xml.documentElement
                ns = root.namespaceURI
                prefix = root.prefix + ":" if root.prefix else ""
                sheets = root.getElementsByTagNameNS(ns, "sheets")[0]
                first = next(s for s in sheets.getElementsByTagNameNS(ns, "sheet")
                             if s.getAttribute("state") in ("","visible"))
                target = "'" + first.getAttribute("name").replace("'", "''") + "'!"
                groups = root.getElementsByTagNameNS(ns, "definedNames")
                if groups:
                    names = groups[0]
                else:
                    names = xml.createElementNS(ns, prefix+"definedNames")
                    calc = root.getElementsByTagNameNS(ns, "calcPr")
                    root.insertBefore(names, calc[0] if calc else sheets.nextSibling)

                def add(name, value, **attrs):
                    node = xml.createElementNS(ns, prefix+"definedName")
                    node.setAttribute("name", name)
                    for k,v in attrs.items():
                        node.setAttribute(k, v)
                    node.appendChild(xml.createTextNode(value))
                    names.appendChild(node)

                add("AosSales", target+"$M$29:$N$31")
                for index in range(count):
                    add(f"TestArea_{index:03}",target+"$D$4")
                if extra:
                    add("AosSales", "'O''Brien 報表'!$B$2", localSheetId="1")
                    add("私有名稱", target+"$A$1", hidden="1")
                    add("相對位置", target+"A1")
                    add("多重位置", target+"$B$1,"+target+"$B$4")
                    add("外部位置", "'[other.xlsx]Sheet1'!$C$2")
                    add("動態位置", "OFFSET("+target+"$A$1,0,1)")
                    add("遮蔽", target+"$B$3")
                    add("遮蔽", "123", localSheetId="1")
                    add("_xlnm.Print_Area", target+"$B$7")
                data = xml.toxml(encoding="utf-8")
            dst.writestr(part, data)


if __name__ == "__main__":
    seed(sys.argv[1],sys.argv[2],count=int(sys.argv[3]) if len(sys.argv)>3 else 0)
