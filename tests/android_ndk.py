#!/usr/bin/env python3
"""比對樣本中同一 ABI 的 ELF 與 NDK 公開介面。只讀取 ELF，不執行任何程式碼。"""
import argparse
from collections import defaultdict
from functools import lru_cache
from io import BytesIO
import json
from pathlib import Path
import re
from zipfile import ZipFile

from elftools.elf.elffile import ELFFile
from android_samples import verify

TARGETS = {
    "arm64-v8a": ("aarch64-linux-android", "EM_AARCH64", 64),
    "armeabi-v7a": ("arm-linux-androideabi", "EM_ARM", 32),
    "armeabi": ("arm-linux-androideabi", "EM_ARM", 32),
    "x86_64": ("x86_64-linux-android", "EM_X86_64", 64),
}


def elf_info(file, abi):
    elf = ELFFile(file)
    _, machine, bits = TARGETS[abi]
    if elf["e_machine"] != machine or elf.elfclass != bits or not elf.little_endian:
        raise ValueError("實際 ELF 架構與目錄不一致")
    exports, imports, needs = set(), set(), set()
    symbols = elf.get_section_by_name(".dynsym")
    features = set()
    if symbols is None:
        symbols = next((s for s in elf.iter_segments() if s["p_type"] == "PT_DYNAMIC"), None)
        features.add("缺少 .dynsym")
    for sym in symbols.iter_symbols() if symbols is not None else ():
        if not sym.name or sym["st_info"]["bind"] == "STB_LOCAL":
            continue
        if sym["st_shndx"] != "SHN_UNDEF":
            exports.add(sym.name)
        elif sym["st_info"]["bind"] != "STB_WEAK":
            imports.add(sym.name)
    if "JNI_OnLoad" in exports:
        features.add("JNI_OnLoad")
    for seg in elf.iter_segments():
        if seg["p_type"] == "PT_TLS":
            features.add("TLS")
        if seg["p_type"] == "PT_DYNAMIC":
            for tag in seg.iter_tags():
                key = tag.entry.d_tag
                if key == "DT_NEEDED":
                    needs.add(tag.needed)
                if key in (0x6000000f, 0x60000011, "DT_ANDROID_REL", "DT_ANDROID_RELA"):
                    features.add("Android packed relocations")
                if key in (0x6fffe000, 36, "DT_RELR", "DT_ANDROID_RELR"):
                    features.add("RELR")
    return exports, imports, needs, features


def apks(path):
    with ZipFile(path) as archive:
        if path.suffix == ".apk":
            yield archive
        else:
            for entry in json.loads(archive.read("manifest.json"))["split_apks"]:
                with ZipFile(BytesIO(archive.read(entry["file"]))) as apk:
                    yield apk


def jni_slots(header):
    """抽取 NDK 函式表欄名。實際安裝前用 Rust 的 offset_of! 逐欄檢查順序。"""
    data = header.read_text(encoding="utf-8")
    lines = ["// 由 tests/android_ndk.py 依 NDK 的 jni.h 產生。保留欄不配置函式。"]
    for interface, start, expected in [("JNINativeInterface", 4, 229), ("JNIInvokeInterface", 3, 5)]:
        body = data.split("struct " + interface + " {", 1)[1].split("};", 1)[0]
        functions = re.findall(r"\(\*([A-Za-z0-9_]+)\)\s*\(", body)
        if len(functions) != expected or len(set(functions)) != expected:
            raise ValueError(f"NDK 介面數不符 {interface}")
        lines.append(f"slots!({interface}_,")
        lines.extend(f"    {i} => {name}," for i, name in enumerate(functions, start))
        lines.append(");")
    return "\n".join(lines) + "\n"


def ndk_functions(lib, libraries):
    """API 35 的 64 位元函式匯出。每欄用平台庫清單的順序標示直接提供者。"""
    masks = defaultdict(lambda: [0, 0])
    if len(libraries) > 32:
        raise ValueError("平台庫清單超過位元遮罩容量")
    for column, abi in enumerate(("arm64-v8a", "x86_64")):
        for index, name in enumerate(libraries):
            with (lib / TARGETS[abi][0] / "35" / name).open("rb") as stream:
                table = ELFFile(stream).get_section_by_name(".dynsym")
                for symbol in table.iter_symbols():
                    if (symbol["st_info"]["type"] == "STT_FUNC"
                            and symbol["st_info"]["bind"] in ("STB_GLOBAL", "STB_WEAK")
                            and symbol["st_shndx"] != "SHN_UNDEF"
                            and re.fullmatch(r"[a-zA-Z_]\w*", symbol.name)):
                        masks[symbol.name][column] |= 1 << index
    if not 0 < len(masks) <= 4096:
        raise ValueError("NDK 函式數量超出終止入口容量")
    return "".join(f"{name}\t{arm:x}\t{x64:x}\n" for name, (arm, x64) in sorted(masks.items()))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("ndk", type=Path, help="本機 Android NDK 目錄")
    p.add_argument("samples", type=Path)
    p.add_argument("report", type=Path)
    p.add_argument("--generate", action="store_true", help="更新各目標 ABI 共用的 NDK 平台函式庫名稱")
    p.add_argument("--symbols", type=Path, help="原生助手 --symbols 所列的 C 符號")
    args = p.parse_args()
    provided = None
    missing = defaultdict(set)
    if args.symbols:
        rows = args.symbols.read_text().splitlines()
        provided = set(rows)
        if not rows or len(provided) != len(rows) or not all(re.fullmatch(r"[a-zA-Z_]\w*", s) for s in rows):
            p.error("原生助手符號表為空、重複或格式無效")
    lib = next((args.ndk / "toolchains/llvm/prebuilt").glob("*/sysroot/usr/lib"))
    catalog = Path(__file__).with_name("android_samples.tsv").read_text().splitlines()
    by_dependency = defaultdict(set)
    by_symbol = defaultdict(set)
    by_feature = defaultdict(set)
    by_provider = defaultdict(set)
    result = {}

    @lru_cache(None)
    def ndk(abi):
        folder = lib / TARGETS[abi][0] / "28"
        exports = {}
        for so in folder.glob("*.so"):
            with so.open("rb") as file:
                if file.read(4) != b"\x7fELF":  # libc++.so 等連結器指令稿
                    continue
                file.seek(0)
                exports[so.name] = elf_info(file, abi)[0]
        if "libc.so" not in exports:
            raise ValueError(f"找不到 {abi} 的 NDK API 28")
        return exports

    shared = set.intersection(*(set(ndk(abi)) for abi in TARGETS))
    if not all(re.fullmatch(r"lib[a-zA-Z0-9_+.]+\.so", name) for name in shared):
        raise ValueError("平台庫名稱錯誤")
    names = "".join(name + "\n" for name in sorted(shared))
    asset = Path(__file__).resolve().parents[1] / "assets/android-ndk-libraries.txt"
    slots = asset.parents[1] / "linux/android/native/src/jni_slots.rs"
    expected = jni_slots(lib.parent / "include/jni.h")
    functions = asset.with_name("android-ndk-functions.tsv")
    if args.generate:
        functions.write_text(ndk_functions(lib, sorted(shared)), encoding="utf-8")
        asset.write_text(names)
        slots.write_text(expected, encoding="utf-8")
    if slots.read_text(encoding="utf-8") != expected:
        raise ValueError("NDK 的 JNI 介面名稱或順序與版本庫不同")
    if names != asset.read_text():
        raise ValueError("NDK 平台庫和版本庫不同")
    for line in catalog:
        name, digest, _ = line.split("\t")
        path = args.samples / name
        verify(path, digest)
        selected = defaultdict(dict)
        for apk in apks(path):
            for member in apk.namelist():
                match = re.fullmatch(r"lib/([^/]+)/([^/]+\.so)", member)
                if not match or match[1] not in TARGETS:
                    continue
                abi, filename = match.groups()
                if filename in selected[abi]:
                    raise ValueError("同一 ABI 有重複原生庫")
                selected[abi][filename] = elf_info(BytesIO(apk.read(member)), abi)
        if not selected:
            continue
        result[name] = {}
        for abi, libraries in sorted(selected.items()):
            platform = ndk(abi)
            records = {}
            for filename, (_, imports, needs, features) in sorted(libraries.items()):
                local = needs & libraries.keys()
                system = (needs - local) & platform.keys()
                unknown = needs - local - system
                # 僅統計直接相依的候選來源。間接連結、dlopen、符號版本另行處理。
                external = imports.difference(*(libraries[dep][0] for dep in local))
                public = external.intersection(set().union(*(platform[dep] for dep in system)))
                records[filename] = dict(apk=sorted(local), ndk=sorted(system), other=sorted(unknown),
                                         features=sorted(features), ndk_imports=len(public),
                                         other_imports=len(external - public))
                if provided is not None:
                    gaps = public - provided
                    records[filename].update(mapped_imports=len(public & provided), missing_public_symbols=sorted(gaps))
                    for symbol in gaps:
                        missing[symbol].add(name)
                    for provider in system:
                        by_provider[provider].update(gaps & platform[provider])
                for dep in system:
                    by_dependency[dep].add(name)
                for symbol in public:
                    by_symbol[symbol].add(name)
                for feature in features:
                    by_feature[feature].add(name)
            result[name][abi] = records

    def ranking(groups):
        return dict(sorted(((key, len(names)) for key, names in groups.items()), key=lambda v: (-v[1], v[0])))

    report = dict(api_level=28, packages=result, by_library=ranking(by_dependency),
                  by_feature=ranking(by_feature), by_symbol=ranking(by_symbol))
    if provided is not None:
        report.update(provided=sorted(provided), missing_public=ranking(missing),
                      missing_by_provider={k: sorted(v) for k, v in sorted(by_provider.items()) if v})
        print("NDK 公開名稱在助手有對應", len(provided & by_symbol.keys()), "／", len(by_symbol))
        print("尚缺的共用符號", list(report["missing_public"].items())[:10])
    args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n")
    print("含目標原生庫的套件數", len(result))
    print("依相依套件數排序", list(report["by_library"].items())[:8])
    print("原生需求", report["by_feature"])


if __name__ == "__main__":
    main()
