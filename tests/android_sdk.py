#!/usr/bin/env python3
"""從本機 SDK 產生型別關係，並把實際阻塞點與 DEX 靜態引用分開統計。"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct
import xml.etree.ElementTree as ET
from zipfile import ZipFile

from android_samples import collect

ROOT = Path(__file__).resolve().parents[1]
API = 28  # 與執行端 Build.VERSION.SDK_INT 同步
ASSET = ROOT / "assets/android-types.tsv"


def index(path):
    graph = {}
    methods = {}
    fields = {}
    for cls in ET.parse(path).iter("class"):
        owner = cls.get("name")
        start = int(cls.get("since", 1))
        if not owner.startswith(("android/", "java/", "javax/", "dalvik/system/", "org/json/", "org/xml/sax/")):
            continue
        if start > API or int(cls.get("removed", 999)) <= API:
            continue
        graph[owner] = []
        for member in cls:
            since = int(member.get("since", start))
            if since > API or int(member.get("removed", 999)) <= API:
                continue
            name = member.get("name")
            if member.tag in ("extends", "implements"):
                graph[owner].append(name)
            if member.tag == "method":
                methods[owner, name] = since
            if member.tag == "field":
                fields[owner, name] = since
    return graph, methods, fields


def lookup(key, graph, items):
    owner, signature = key
    seen, queue = set(), [owner]
    while queue:
        cls = queue.pop(0)
        if cls in seen:
            continue
        seen.add(cls)
        if (cls, signature) in items:
            return dict(owner=cls, since=items[cls, signature])
        if not signature.startswith("<"):
            queue.extend(graph.get(cls, []))
    return None


def types(graph, jar):
    # 以 API 版本表過濾成員，再依 SDK class 檔案中的宣告順序輸出直接介面。
    # 已從新版 SDK 移除的父型別仍保留舊版可見性，按 XML 順序接在末尾。
    lines = []
    with ZipFile(jar) as source:
        files = set(source.namelist())
        for name, parents in graph.items():
            active = {f"L{x};": None for x in parents if x != "java/lang/Object"}
            order = []
            if len(active) > 1 and name + ".class" in files:
                next(class_members(source.read(name + ".class"), name, order))
            declared = dict.fromkeys(x for x in order if x in active)
            declared.update(active)
            lines.append("\t".join([f"L{name};", *declared]))
    return "".join(line + "\n" for line in sorted(lines))


def class_members(data, owner, parents=None):
    """只讀本機 SDK .class 的常數池與成員宣告。SDK stub 的排序不能推論 ordinal。"""
    def short(offset):
        return struct.unpack_from(">H", data, offset)[0]

    if data[:4] != b"\xca\xfe\xba\xbe":
        raise ValueError(f"SDK 類別標頭無效 {owner}")
    sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4, 12: 4,
             15: 3, 16: 2, 17: 4, 18: 4, 19: 2, 20: 2}
    pool = {}
    count, pos, index = short(8), 10, 1
    while index < count:
        tag = data[pos]
        pos += 1
        if tag == 1:
            size = short(pos)
            pos += 2
            pool[index] = data[pos:pos + size]
            pos += size
        else:
            if tag == 7:
                pool[index] = short(pos)
            pos += sizes[tag]
        index += 2 if tag in (5, 6) else 1
    if parents is not None:
        for i in [pos+4, *(pos+8+2*j for j in range(short(pos+6)))]:
            if short(i):
                parent = pool[pool[short(i)]].decode()
                if parent != "java/lang/Object":
                    parents.append(f"L{parent};")
    # .class 的 ACC_SUPER 與 Java 成員的 synchronized 共用位元，不能回報給 Class。
    yield "class", short(pos) & ~0x20, owner, ""
    pos += 8 + 2 * short(pos + 6)  # 略過類別、父類別及介面
    for kind in ("field", "method"):
        count = short(pos)
        pos += 2
        for _ in range(count):
            flags, name, desc, attributes = struct.unpack_from(">4H", data, pos)
            pos += 8
            yield kind, flags, pool[name].decode(), pool[desc].decode()
            for _ in range(attributes):
                pos += 6 + struct.unpack_from(">I", data, pos + 2)[0]


def optional_http(jar):
    """選用程式庫的型別與成員獨立保存，避免變成所有 APK 的內建類別。"""
    rows = []
    with ZipFile(jar) as source:
        for filename in source.namelist():
            if not filename.startswith("org/apache/http/") or not filename.endswith(".class"):
                continue
            owner = filename[:-6]
            parents, methods, fields = [], [], []
            for kind, flags, name, desc in class_members(source.read(filename), owner, parents):
                if kind == "class":
                    access = flags
                elif kind == "method":
                    methods.append(f"{flags:x}:{name}{desc}")
                else:
                    fields.append(f"{flags:x}:{name}:{desc}")
            if access & 1:
                rows.append(f"L{owner};\t" + "|".join([f"{access:x}", "\t".join(parents), "\t".join(sorted(methods)), "\t".join(sorted(fields))]))
    return "".join(row+"\n" for row in sorted(rows, key=lambda s: s.split("\t", 1)[0]))


def identities(jar, graph, fields, methods):
    enums, signatures, declarations, classes = set(), [], [], []
    with ZipFile(jar) as source:
        files = set(source.namelist())
        for owner, parents in graph.items():
            if owner + ".class" not in files:
                continue
            row, attrs = [], []
            for kind, flags, name, desc in class_members(source.read(owner + ".class"), owner):
                if kind == "class":
                    classes.append(f"L{owner};\t{flags:x}\n")
                elif kind == "method":
                    # 須同時有 API 28 宣告及 SDK stub 可核對旗標。
                    # 版本表會省略沿用同一 API 的覆寫，例 String.length 只列於 CharSequence。
                    if lookup((owner, name + desc), graph, methods):
                        row.append(f"{flags:x}:{name}{desc}")
                elif (owner, name) in fields:
                    attrs.append(f"{flags:x}:{name}:{desc}")
                    if "java/lang/Enum" in parents and flags & 0x4019 == 0x4019 and desc == f"L{owner};":
                        enums.add(f"L{owner};\t{name}\n")
            if attrs:
                declarations.append("\t".join([f"L{owner};", *sorted(attrs)]) + "\n")
            if row:
                signatures.append("\t".join([f"L{owner};", *sorted(row)]) + "\n")
    return tuple("".join(sorted(rows)) for rows in (enums, signatures, declarations, classes))


def resource_ids(data):
    return {(e.get("type"), e.get("name")): int(e.get("id"), 16)
            for e in ET.parse(data / "res/values/public-final.xml").iter("public") if e.get("id")}


def resource_names(data):
    rows = sorted((i, kind, name) for (kind, name), i in resource_ids(data).items())
    if len({i for i, _, _ in rows}) != len(rows):
        raise ValueError("SDK 公開資源 ID 重複")
    return "".join(f"{i:08x}\t{kind}\t{name}\n" for i, kind, name in rows)


def resources(data):
    """收錄無條件且可靜態確定的 SDK 公開單值資源。名稱與 ID 都取自平台資源表。"""
    folder = data / "res/values"
    identifiers = resource_ids(data)
    rows = {}
    for kind in ("color", "string"):
        for elem in ET.parse(folder / (kind + "s.xml")).iter(kind):
            name = elem.get("name")
            key = kind, name
            value = (elem.text or "").strip()
            # 資源 ID 在編譯時已寫入 DEX。直接按 SDK 的公開 ID 核對，
            # 避免由 API 28 的 Java 成員表排除後續版本的系統色票。
            if key not in identifiers or len(elem):
                continue
            if not value or value.startswith(("@", "?")) or any(c in value for c in "\t\n\r"):
                continue
            if kind == "color":
                if not re.fullmatch("#[0-9a-fA-F]{3,8}", value):
                    continue
                value = value[1:]
                if len(value) in (3, 4):
                    value = "".join(c * 2 for c in value)
                if len(value) == 6:
                    value = "ff" + value
                if len(value) != 8:
                    continue
            else:
                value = value.replace(r"\'", "'")
                if "\\" in value:
                    continue
            rid = identifiers[key]
            if rid in rows:
                raise ValueError("SDK 資源 ID 重複")
            rows[rid] = f"{rid:08x}\t{kind}\t{name}\t{value}\n"
    # 排除功能旗標、轉參照與不同配置。尺寸保留 Android TypedValue 的單位。
    units = {"px": 0, "dp": 1, "dip": 1, "sp": 2, "pt": 3, "in": 4, "mm": 5}
    for filename in ("config.xml", "dimens.xml", "integers.xml", "bools.xml"):
        source = folder / filename
        if not source.exists():
            continue
        for elem in ET.parse(source).getroot():
            kind, name = elem.tag, elem.get("name")
            rid = identifiers.get((kind, name))
            if rid is None or len(elem) or any(k.endswith("featureFlag") for k in elem.attrib):
                continue
            value = (elem.text or "").strip()
            if kind == "integer" and re.fullmatch("-?[0-9]+", value):
                bits = int(value)
            elif kind == "bool" and value in ("true", "false"):
                bits = -1 if value == "true" else 0
            elif kind == "dimen" and (match := re.fullmatch("(-?[0-9]+)(px|dp|dip|sp|pt|in|mm)", value)):
                bits = (int(match[1]) << 8) | units[match[2]]
            else:
                continue
            if rid in rows or not -(1 << 31) <= bits < (1 << 31):
                raise ValueError(f"SDK 資源 ID 重複或超出範圍 {name}")
            rows[rid] = f"{rid:08x}\t{kind}\t{name}\t{bits & 0xffffffff:08x}\n"
    if not rows:
        raise ValueError("找不到平台資源")
    return "".join(rows[i] for i in sorted(rows))


def markdown(output, result, matrix):
    def safe(s):
        return str(s).replace("|", "｜").replace("\n", " ").replace("`", "'")

    reasons = result["other_stops"].copy()
    for api in result["first_api_blockers"]:
        signature = api["owner"].replace("/", ".") + "." + api["member"]
        for name in api["packages"]:
            reasons[name] = signature
    common = Counter(reasons.values())
    launched = set(result["launched"])
    assert len(launched) + len(reasons) == result["samples"] and not launched.intersection(reasons)
    lines = ["# Android 網路樣本相容性", "",
             f'本輪共檢查 {result["samples"]} 個樣本，{len(launched)} 個產生首個畫面。'
             "測試只涵蓋指定操作，未測登入、網路服務或完整功能。"
             "樣本版本與雜湊見[下載清單](../tests/android_samples.tsv)，測試環境及驗證步驟見[直接執行說明](android-direct.md)。",
             "", "## 共通停止原因", "", "只統計實際啟動中第一個未通過的操作。同一套件只計一次。", "",
             "| 套件數 | 原因 |", "|---:|---|"]
    for reason, n in sorted(common.items(), key=lambda item: (-item[1], item[0])):
        if n > 1:
            lines.append(f"| {n} | `{safe(reason)}` |")
    lines += ["", "## 各套件結果", "",
              "ABI 欄顯示本輪選用的架構，無相容架構時改列檔內架構。"
              "載入數只計算首畫面回報的根函式庫，未計入間接相依庫。"
              "「—」代表未取得計數，啟動中途停止時也可能已載入原生庫。", "",
              "| 套件 | 版本碼 | DEX 數 | ABI | 原生庫載入數 | 首個畫面或停止原因 |",
              "|---|---:|---:|---|---:|---|"]
    for row in sorted(matrix.values(), key=lambda r: (r["package"] not in launched, r["package"])):
        package = row["package"]
        status = "已顯示" if package in launched else f"`{safe(reasons[package])}`"
        if package in launched and row.get("dialog_title") is not None:
            title = " ".join(safe(row["dialog_title"]).split())[:80]
            status = "已顯示對話框" + (f" `{title}`" if title else "")
        abi = row["selected"] or ("未選用 " + "、".join(sorted(row["abis"])) if row["abis"] else "無")
        loaded = row.get("loaded_libraries")
        count = loaded if package in launched and loaded is not None else "—"
        lines.append(f'| `{safe(package)}` | {safe(row["version"])} | {row["dex"]} | {safe(abi)} | {count} | {status} |')
    output.write_text("\n".join(lines) + "\n")


def report(args, graph, methods, fields):
    matrix = {}
    for line in args.matrix.read_text().splitlines():
        if line.startswith("{"):
            row = json.loads(line)
            if row["file"] in matrix:
                raise ValueError("矩陣內有重複樣本")
            matrix[row["file"]] = row
    blockers, references = defaultdict(list), Counter()
    declared_refs = Counter()

    def declared(key, kind):
        sdk = lookup(key, graph, methods if kind == "method" else fields)
        return (sdk["owner"], key[1]) if sdk else key
    other = {}
    ready = []
    catalog = [line.split("\t") for line in Path(__file__).with_name("android_samples.tsv").read_text().splitlines()]
    if set(matrix) != {r[0] for r in catalog}:
        raise ValueError("須提供和測試清單一致的完整 --matrix 結果")
    for filename, digest, _ in catalog:
        refs = collect(args.samples / filename, digest)
        references.update(refs)
        declared_refs.update({declared(key, "method") for key in refs})
        row = matrix[filename]
        error = row["error"]
        if not error:
            ready.append(row["package"])
            continue
        # 僅接受最內層已回報的缺口，不能把堆疊裡呼叫者的名稱誤當成缺口。
        fault = re.search(r"L((?:android|java|javax|dalvik/system|org/json|org/xml/sax)/[^;]+);\.([^: ]+\([^: ]*\)[^: ]+): 尚未支援此[^:]*$", error)
        field = re.search(r"尚未支援靜態欄位 L([^;]+);\.([^: ]+)$", error)
        if fault or field:
            key = (fault or field).groups()
            kind = "method" if fault else "field"
            blockers[kind, declared(key, kind)].append(row["package"])
        else:
            # 僅去除 DEX 呼叫堆疊，保留訊號編號與含冒號的原生錯誤。
            other[row["package"]] = re.sub(r"^(?:L[^: ;]+;\.[^: ]+: )+", "", error)
    priority = []
    for (kind, key), names in blockers.items():
        priority.append(dict(kind=kind, owner=key[0], member=key[1], blocked=len(names),
                             packages=sorted(names), referenced=declared_refs[key] if kind == "method" else None,
                             sdk=lookup(key, graph, methods if kind == "method" else fields)))
    priority.sort(key=lambda x: (-x["blocked"], -(x["referenced"] or 0), x["owner"], x["member"]))
    api = sum(lookup(key, graph, methods) is not None for key in references)
    result = dict(api_level=API, source_sha256=hashlib.sha256(args.xml.read_bytes()).hexdigest(),
                  samples=len(catalog), launched=sorted(ready), distinct_method_refs=len(references),
                  sdk_method_refs=api, first_api_blockers=priority, other_stops=other)
    if args.summary:
        markdown(args.summary, result, matrix)
    args.report.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n")
    print(f'成功啟動畫面 {len(ready)}，API 阻塞 {sum(x["blocked"] for x in priority)}，其他 {len(other)}')
    print(f'靜態引用 {len(references)}，SDK 有宣告 {api}，此數值不代表實作率')
    for x in priority[:8]:
        print(x["blocked"], x["owner"], x["member"], x["sdk"] or "SDK 查無宣告")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("xml", type=Path, help="Android SDK 36 的 data/api-versions.xml")
    p.add_argument("--generate", action="store_true", help="更新直接執行使用的型別表")
    p.add_argument("--samples", type=Path)
    p.add_argument("--matrix", type=Path)
    p.add_argument("--report", type=Path)
    p.add_argument("--summary", type=Path, help="另存為繁體中文 Markdown 結果表")
    args = p.parse_args()
    graph, methods, fields = index(args.xml)
    assert lookup(("android/widget/Button", "getText()Ljava/lang/CharSequence;"), graph, methods)["owner"] == "android/widget/TextView"
    assert "dalvik/system/DexClassLoader" in graph
    assert lookup(("org/json/JSONArray", "getString(I)Ljava/lang/String;"), graph, methods)
    assert not lookup(("java/lang/String", "length(I)I"), graph, methods)
    assert lookup(("org/xml/sax/XMLReader", "parse(Lorg/xml/sax/InputSource;)V"), graph, methods)
    data = types(graph, args.xml.parents[1] / "android.jar")
    values = resources(args.xml.parent)
    names = resource_names(args.xml.parent)
    names_file = ASSET.with_name("android-resource-names.tsv")
    resource_file = ASSET.with_name("android-resources.tsv")
    enum_file = ASSET.with_name("android-enums.tsv")
    signature_file = ASSET.with_name("android-methods.tsv")
    field_file = ASSET.with_name("android-fields.tsv")
    class_file = ASSET.with_name("android-class-flags.tsv")
    enums, signatures, declarations, classes = identities(args.xml.parents[1] / "android.jar", graph, fields, methods)
    string = next(line for line in signatures.splitlines() if line.startswith("Ljava/lang/String;\t"))
    assert ":length()I" in string and "9:valueOf(I)Ljava/lang/String;" in string
    assert "Landroid/graphics/PorterDuff$Mode;\tSRC_IN\n" in enums
    legacy = optional_http(args.xml.parents[1] / "optional/org.apache.http.legacy.jar")
    legacy_file = ASSET.with_name("android-http-legacy.tsv")
    assert "Lorg/apache/http/params/BasicHttpParams;\t" in legacy
    if args.generate:
        legacy_file.write_text(legacy)
        ASSET.write_text(data)
        resource_file.write_text(values)
        names_file.write_text(names)
        enum_file.write_text(enums)
        signature_file.write_text(signatures)
        field_file.write_text(declarations)
        class_file.write_text(classes)
    if legacy != legacy_file.read_text():
        raise ValueError("選用 HTTP 程式庫和版本庫不同")
    print("SDK 選用 HTTP 類別", len(legacy.splitlines()))
    if names != names_file.read_text():
        raise ValueError("SDK 公開資源名稱和版本庫不同")
    print("SDK 公開資源名稱", len(names.splitlines()))
    if classes != class_file.read_text():
        raise ValueError("SDK 類別旗標和版本庫不同")
    print("SDK 可核對旗標的類別", len(classes.splitlines()))
    if declarations != field_file.read_text():
        raise ValueError("SDK 欄位宣告和版本庫不同")
    print("SDK 可核對旗標的欄位", declarations.count("\t"))
    if signatures != signature_file.read_text():
        raise ValueError("SDK 方法宣告和版本庫不同")
    print("SDK 可核對旗標的方法", signatures.count("\t"))
    if enums != enum_file.read_text():
        raise ValueError("SDK 產生的列舉表和版本庫不同")
    print("SDK 公開列舉", len(enums.splitlines()))
    if values != resource_file.read_text():
        raise ValueError("SDK 產生的資源表和版本庫不同")
    print("SDK 公開單值資源", len(values.splitlines()))
    if data != ASSET.read_text():
        raise ValueError("SDK 產生的型別表和版本庫不同")
    print(f"API {API}，共 {len(graph)} 類別、{len(methods)} 方法、{len(fields)} 欄位，產生 {sum(chr(9) in row for row in data.splitlines())} 筆型別關係")
    if any((args.samples, args.matrix, args.report, args.summary)):
        if not all((args.samples, args.matrix, args.report)):
            p.error("產生報告時請一起提供 --samples、--matrix 和 --report")
        report(args, graph, methods, fields)
