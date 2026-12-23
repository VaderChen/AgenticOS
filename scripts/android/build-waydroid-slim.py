#!/usr/bin/env python3
"""從已校驗的 Waydroid GAPPS 封裝建立獨立的極簡測試映像，不掛載或改寫來源。"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CORE = set("""
android com.android.systemui com.android.settings com.android.launcher3
com.google.android.gms com.google.android.gms.policy_sidecar_aps com.google.android.gsf
com.android.vending com.google.android.setupwizard com.google.android.packageinstaller
com.google.android.tts
com.android.location.fused com.android.networkstack com.android.permissioncontroller
com.android.inputmethod.latin com.android.providers.downloads com.android.keychain
com.android.providers.settings com.android.providers.contacts com.android.documentsui
com.google.android.overlay.gmsconfig.common com.google.android.overlay.gmsconfig.geotz
org.lineageos.jelly org.lineageos.waydroidupdater
""".split())
# Android 16 的權限控制器由 Permission APEX 提供，套件安裝程式改採 AOSP 版。
ANDROID16_CORE = (CORE - {
    "com.google.android.overlay.gmsconfig.common", "com.google.android.overlay.gmsconfig.geotz",
    "com.google.android.gms.policy_sidecar_aps", "com.google.android.packageinstaller",
    "com.android.permissioncontroller",
}) | {"com.android.packageinstaller", "com.mtg.gmsoverlay", "com.mtg.gmssettingsoverlay",
      "com.mtg.gmssettingsprovideroverlay", "com.mtg.gmssetupwizardoverlay"}
ANDROID16_SHA256 = "2f6b2abdb721f1cb1ea63276317ae9de9727cfcb1c55058bc52ce1529ea64ac2"
GOOGLE_WEBVIEW = {"com.google.android.webview", "com.google.android.trichromelibrary"}
PROTECTED = CORE | ANDROID16_CORE | GOOGLE_WEBVIEW | {"com.android.webview", "com.google.android.apps.maps"}
FLAGS = "ext_attr,dir_index,filetype,extent,sparse_super,large_file,huge_file,uninit_bg,dir_nlink,extra_isize"
TYPES = {"d": 0o040000, "-": 0o100000, "l": 0o120000}


def check(valid, reason):
    if not valid:
        raise ValueError(reason)


def table(name):
    lines = (ROOT / name).read_text(encoding="utf-8").splitlines()
    return [line.split("\t") for line in lines[1:]]


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def run(*args, cwd=None, commands=None):
    result = subprocess.run(args, cwd=cwd, input=commands, capture_output=True,
                            env={**os.environ, "LC_ALL": "C"}, text=True)
    # debugfs 即使命令失敗也可能回傳 0。只接受單行版本訊息。
    if result.returncode or (commands and not re.fullmatch(r"debugfs [^\n]*\n?", result.stderr)):
        raise RuntimeError(f"{args[0]} 執行失敗\n{result.stderr[:1500]}\n{result.stdout[-300:]}")
    return result.stdout


def debug(img, work, lines, write=False):
    return run("debugfs", *(["-w"] if write else []), "-f", "-", img,
               cwd=work, commands="\n".join(lines) + "\n")


def unpack(arch, folder, work):
    images = {}
    for target, role, checksum, url in table("waydroid-images.tsv"):
        if target != arch:
            continue
        archive = folder / url.split("/")[-2]
        print(f"校驗 {archive.name}", flush=True)
        check(digest(archive) == checksum, f"{archive.name} 的 SHA-256 與官方記錄不符")
        path = work / f"{role}.img"
        with zipfile.ZipFile(archive) as z:
            check(z.namelist() == [path.name], "封裝內檔案與預期不符")
            with z.open(path.name) as src, path.open("xb") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)
        images[role] = path
    return images["system"], images["vendor"]


def unpack_pair(archive, work):
    check(digest(archive) == ANDROID16_SHA256, "Android 16 社群測試映像校驗失敗")
    images = (work/"system.img", work/"vendor.img")
    with zipfile.ZipFile(archive) as z:
        check(sorted(z.namelist()) == [p.name for p in images], "分區與預期不符")
        for p in images:
            with z.open(p.name) as src, p.open("xb") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)
    return images


def inventory(img, work):
    """用 inode 編號讀出檔案與屬性，主機不會建立 Android 的絕對符號連結。"""
    work.mkdir()
    run("e2fsck", "-fn", img)
    text = run("7zz", "l", "-slt", img)
    head, records = text.split("----------\n", 1)
    check("Type = Ext\n" in head and "Cluster Size = 4096\n" in head, "需要 4 KiB ext4")
    nodes = {"/": {"iNode": "2", "Mode": "d", "Symbolic Link": ""}}
    for record in records.strip().split("\n\n"):
        row = dict(line.split(" = ", 1) for line in record.splitlines() if " = " in line)
        path = "/" + row["Path"]
        link = row["Symbolic Link"]
        check(re.fullmatch(r"/[A-Za-z0-9_@=+.,:~/\[\]-]+", path) and
              all(part not in ("", ".", "..") for part in path[1:].split("/")) and
              re.fullmatch(r"[A-Za-z0-9_@=+.,:~/-]*", link), f"不支援的路徑 {path}")
        check(path not in nodes and row["iNode"].isdigit() and row["Mode"][0] in TYPES,
              f"不支援的項目 {path}")
        nodes[path] = row
    check(len({r["iNode"] for r in nodes.values()}) == len(nodes), "映像含硬連結")
    stats = debug(img, work, [f"stat <{r['iNode']}>" for r in nodes.values()])
    parts = stats.split("debugfs: stat ")[1:]
    check(len(parts) == len(nodes), "inode 讀取不完整")
    reads = []
    for row, part in zip(nodes.values(), parts):
        ino = row["iNode"]
        check(part.startswith(f"<{ino}>\nInode: {ino} "), "inode 順序錯誤")
        mode, flags = re.search(r"Mode:\s+([0-7]+)\s+Flags: (0x\w+)", part).groups()
        check(flags in {"0x80000", "0x0"}, f"未支援的 inode 旗標 {flags}")
        row["mode"] = TYPES[row["Mode"][0]] | int(mode, 8)
        row["uid"], row["gid"] = re.search(r"User:\s+(\d+)\s+Group:\s+(\d+)", part).groups()
        row["times"] = dict(re.findall(r"(\w+time): 0x([0-9a-f]+):00000000", part))
        check(len(row["times"]) == 4, "不支援的時間精度")
        attrs = re.findall(r"^  (\S+) \((\d+)\)", part, re.M)
        check({a for a, _ in attrs} in ({"security.selinux"}, {"security.selinux", "security.capability"}),
              f"無法完整複製 inode {ino} 的屬性")
        row["attrs"] = {}
        for attr, size in attrs:
            copy = work / f"{ino}.{attr}"
            row["attrs"][attr] = (copy, int(size))
            reads.append(f"ea_get -f {copy.name} <{ino}> {attr}")
        if row["Mode"][0] == "-":
            row["data"] = work / f"{ino}.bin"
            reads.append(f"dump <{ino}> {ino}.bin")
    debug(img, work, reads)
    for path, row in nodes.items():
        for copy, length in row["attrs"].values():
            check(copy.stat().st_size == length, f"屬性不完整 {path}")
        if "data" in row:
            check(row["data"].stat().st_size == int(row["Size"]), f"內容不完整 {path}")
    return nodes


def packages(nodes):
    def package(path):
        name = run("aapt2", "dump", "packagename", nodes[path]["data"]).strip()
        check(re.fullmatch(r"[A-Za-z0-9_.]+", name), f"無法辨識 {path}")
        return path, name

    with ThreadPoolExecutor(4) as pool:
        return dict(pool.map(package, sorted(p for p in nodes if p.endswith(".apk"))))


def select(nodes, apps, keep, *, api36=False):
    rules = table("waydroid-remove.tsv")
    groups = {name: group for group, name in rules}
    check(len(groups) == len(rules) and not groups.keys() & PROTECTED, "精簡規則重複或命中必要套件")
    check(keep <= set(groups.values()), f"未知的保留群組 {keep - set(groups.values())}")
    required = ANDROID16_CORE if api36 else CORE
    if api36:
        check("/system/apex/com.android.permission.apex" in nodes, "缺少權限 APEX")
        check("ro.build.version.sdk=36" in nodes["/system/build.prop"]["data"].read_text().splitlines(),
              "系統版本不符")
    check(required <= set(apps.values()), f"缺少必要元件 {required - set(apps.values())}")
    names = set(apps.values())
    check(GOOGLE_WEBVIEW <= names or ("com.android.webview" in names and not GOOGLE_WEBVIEW & names),
          "缺少完整的 WebView 實作")
    removed = {}
    for path, name in apps.items():
        if name not in groups or groups[name] in keep:
            continue
        # 只處理預裝應用的專用目錄或單一資源覆蓋檔，禁止擴及 APEX 和其他套件。
        if re.fullmatch(r"/system/(?:product/|system_ext/)?(?:app|priv-app|overlay)/[^/]+/[^/]+\.apk", path):
            prefix = path.rsplit("/", 1)[0]
        else:
            check(re.fullmatch(r"/system/product/overlay/[^/]+\.apk", path), f"路徑不在精簡範圍 {path}")
            prefix = path
        targets = {p for p in nodes if p == prefix or p.startswith(prefix + "/")}
        check(targets & apps.keys() == {path}, f"目錄內另含 APK {path}")
        removed.update(dict.fromkeys(targets, groups[name]))
    kept = {p: r for p, r in nodes.items() if p not in removed}
    check(removed and all(p in kept for p, name in apps.items() if name in PROTECTED), "精簡結果不符")
    return kept, removed


def rebuild(img, nodes, work, label="/"):
    # 重新分配 inode，避免原本的每區塊群組 inode 上限妨礙縮容。
    blocks = sum((int(r.get("Size") or 0) + 4095) // 4096 for r in nodes.values()) + 8192
    run("mke2fs", "-q", "-t", "ext4", "-m", "0", "-I", "256", "-b", "4096", "-L", label, "-M", "/" if label == "/" else "/" + label,
        "-N", str(len(nodes) * 2), "-O", "none," + FLAGS, img, str(blocks))
    create, metadata = [], []
    for path in sorted(nodes):
        row = nodes[path]
        if path not in ("/", "/lost+found"):
            if "data" in row:
                create.append(f"write {row['data'].name} {path}")
            elif row["Symbolic Link"]:
                create.append(f"symlink {path} {row['Symbolic Link']}")
            else:
                create.append(f"mkdir {path}")
        for name, (copy, _) in row["attrs"].items():
            metadata.append(f"ea_set -f {copy.name} {path} {name}")
        for field in ("mode", "uid", "gid"):
            metadata.append(f"sif {path} {field} {row[field]}")
        for field, value in row["times"].items():
            metadata.append(f"sif {path} {field} @{int(value, 16)}")
    debug(img, work, create + metadata, write=True)
    run("e2fsck", "-fn", img)
    run("resize2fs", "-M", img)


def verify(kept, actual):
    check(kept.keys() == actual.keys(), f"路徑清單不符 {kept.keys() ^ actual.keys()}")
    for path, before in kept.items():
        after = actual[path]
        for field in ("mode", "uid", "gid", "times", "Symbolic Link"):
            check(before[field] == after[field], f"{path} 的 {field} 改變")
        check(before["attrs"].keys() == after["attrs"].keys(), f"屬性清單不符 {path}")
        for key, (copy, _) in before["attrs"].items():
            check(copy.read_bytes() == after["attrs"][key][0].read_bytes(), f"屬性不符 {path} {key}")
        if "data" in before:
            check(digest(before["data"]) == digest(after["data"]), f"檔案內容不符 {path}")



# 只移除相機實作。保留公開的 Camera2、媒體框架和 VNDK 介面，讓應用仍可查詢硬體能力。
CAMERA_GROUP = "相機與相簿"
CAMERA_FILES = re.compile(
    r"/(?:system/(?:bin/cameraserver|etc/init/cameraserver\.rc|"
    r"etc/vintf/manifest/manifest_android\.frameworks\.cameraservice\.[^/]+\.xml|"
    r"product/media/audio/ui/camera_(?:click|focus)\.ogg)|"
    r"(?:bin/hw|etc/init)/android\.hardware\.camera\.provider[^/]*|"
    r"etc/(?:external_camera_config\.xml|permissions/android\.hardware\.camera[^/]*\.xml))"
)
CAMERA_LIBS = re.compile(
    r"/(?:system/lib(?:64)?/libcameraservice|lib(?:64)?/"
    r"(?:camera\.device@[^/]+-impl|android\.hardware\.camera\.[^/]+))\.so"
)


def camera_config(path, text):
    """移除混合設定檔中的相機服務和功能宣告，其他區段原樣保留。"""
    if path == "/etc/vintf/manifest.xml":
        text = re.sub(r'(?ms)^ *<hal\b[^>]*>\s*<name>android\.hardware\.camera\.provider</name>'
                      r'.*?</hal>[ \t]*\n?', '', text)
    elif path == "/etc/permissions/handheld_core_hardware.xml":
        text = re.sub(r'(?m)^ *<feature name="android\.hardware\.camera(?:\.[^"]+)?"\s*/>[ \t]*\n?', '', text)
    elif path == "/system/etc/init/init.waydroid.rc":
        text = re.sub(r'(?m)^service vendor\.camera-provider\S* [^\n]+\n(?:[ \t]+[^\n]*\n)*', '', text)
    elif path.startswith("/system/etc/init/hw/init.zygote"):
        text = re.sub(r'(?m)^[ \t]+onrestart restart cameraserver[ \t]*\n', '', text)
    elif path == "/system/etc/init/hw/init.rc":
        text = re.sub(r'(?m)^ +(?:mkdir /data/misc/cameraserver |[^#\n]*/camera-daemon\b)[^\n]*\n', '', text)
    elif path == "/system/etc/permissions/platform.xml":
        text = re.sub(r'(?m)^ *<assign-permission [^>]*uid="cameraserver" */>[ \t]*\n?', '', text)
    return text


def strip_camera(nodes, part, report):
    dropped = {p for p in nodes if CAMERA_FILES.fullmatch(p)}
    libs = {p for p in nodes if CAMERA_LIBS.fullmatch(p)}
    # 若非相機 ELF 或其相依程式庫仍有引用，保留該程式庫。
    refs = {}
    for path, row in nodes.items():
        if path in dropped or "data" not in row:
            continue
        if path.endswith((".rc", ".xml")) and (path.startswith("/system/etc/init/") or
                path in {"/etc/permissions/handheld_core_hardware.xml", "/etc/vintf/manifest.xml",
                         "/system/etc/permissions/platform.xml"}):
            src = row["data"].read_text()
            dst = camera_config(path, src)
            if src != dst:
                if path.endswith(".xml"):
                    ET.fromstring(dst)
                row["data"].write_text(dst)
                report.append((part, "更新", path))
        if not libs or not (path.endswith(".so") or "/bin/" in path):
            continue
        blob = row["data"].read_bytes()
        if blob.startswith(b"\x7fELF"):
            refs[path] = {lib for lib in libs if Path(lib).name.encode() + b"\0" in blob}
    unused = set(libs)
    while True:
        previous = len(unused)
        for path, dependencies in refs.items():
            if path not in unused:
                unused -= dependencies
        if len(unused) == previous:
            break
    for path in sorted(dropped | unused):
        del nodes[path]
        report.append((part, "移除", path))


def trim_arm32(nodes, root, report):
    # Android 16 的 HVF 測試機只啟動 zygote64。只精簡對應分區的 32 位元共享庫。
    for path, row in list(nodes.items()):
        if not path.startswith(root + "/lib/") or not path.endswith(".so") or "data" not in row:
            continue
        with row["data"].open("rb") as binary:
            if binary.read(5) != b"\x7fELF\x01":
                continue
        del nodes[path]
        print(root or "/vendor", path, row["Size"], sep="\t", file=report)


def rebuild_pair(system, vendor, result, work, keep, arm64_test=False):
    changes = []
    if arm64_test or CAMERA_GROUP not in keep:
        hardware = inventory(vendor, work / "hardware")
        if CAMERA_GROUP not in keep:
            strip_camera(system, "system", changes)
            strip_camera(hardware, "vendor", changes)
        if arm64_test:
            with (result / "arm32.tsv").open("w", encoding="utf-8") as report:
                print("分區", "移除的共享庫", "位元組", sep="\t", file=report)
                trim_arm32(system, "/system", report)
                trim_arm32(hardware, "", report)
        target = result / "vendor.img"
        rebuild(target, hardware, work / "hardware", label="vendor")
        verify(hardware, inventory(target, work / "hardware_check"))
    else:
        shutil.copyfile(vendor, result / "vendor.img")
    with (result / "camera.tsv").open("w", encoding="utf-8") as report:
        print("分區", "處理", "路徑", sep="\t", file=report)
        for change in changes:
            print(*change, sep="\t", file=report)
    target = result / "system.img"
    rebuild(target, system, work / "before")
    print("比對全部保留檔案與安全屬性", flush=True)
    verify(system, inventory(target, work / "after"))


def checksums(result):
    with (result / "SHA256SUMS").open("w") as report:
        for item in ("system.img", "vendor.img", "packages.tsv", "camera.tsv"):
            print(digest(result / item), item, sep="  ", file=report)
        if (result / "arm32.tsv").is_file():
            print(digest(result / "arm32.tsv"), "arm32.tsv", sep="  ", file=report)



def build(args, work):
    if args.android16:
        check(args.arch=="arm64", "這份 Android 16 測試映像只支援 arm64")
        original, vendor = unpack_pair(args.android16, work)
    else:
        original, vendor = unpack(args.arch, args.archives, work)
    result = work / "result"
    result.mkdir()
    img = result / "system.img"
    print("讀取來源檔案、權限、APK 名稱", flush=True)
    nodes = inventory(original, work / "before")
    apps = packages(nodes)
    kept, removed = select(nodes, apps, set(args.keep), api36=bool(args.android16))
    check(f"ro.product.system.device=waydroid_{args.arch}" in
          nodes["/system/build.prop"]["data"].read_text().splitlines(), "架構與來源不符")
    print(f"重建映像，移除 {len(removed.keys() & apps.keys())} 個 APK", flush=True)
    rebuild_pair(kept, vendor, result, work, set(args.keep), arm64_test=bool(args.android16))
    check(img.stat().st_size < original.stat().st_size, "映像未縮小")
    with (result / "packages.tsv").open("w", encoding="utf-8") as report:
        print("處理", "功能群組", "套件名稱", "位元組", "原始位置", "SHA256", sep="\t", file=report)
        for path, name in apps.items():
            print("移除" if path in removed else "保留", removed.get(path, ""), name,
                  nodes[path]["Size"], path, digest(nodes[path]["data"]), sep="\t", file=report)
    checksums(result)
    print(f"{args.arch} 共 {len(apps)} 個 APK，保留 {len(kept.keys() & apps.keys())} 個")
    print(f"system.img 從 {original.stat().st_size} 縮到 {img.stat().st_size} 位元組")
    print(f"通過 {len(kept)} 個項目核對，含 {sum('data' in r for r in kept.values())} 份檔案")
    check(not args.output.exists(), "輸出目錄已存在")
    result.rename(args.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("arm64", "arm64_only", "x86_64"), required=True)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--archives", type=Path, help="官方 ZIP 所在目錄")
    source.add_argument("--android16", type=Path, help="Dragon Waydroid 20260412 雙分區測試 ZIP")
    parser.add_argument("--output", type=Path, required=True, help="新的輸出目錄")
    parser.add_argument("--keep", action="append", default=[], help="要保留的功能群組，可重複指定")
    args = parser.parse_args()
    check(not args.output.exists() and not args.output.is_symlink(), "請指定尚未存在的輸出目錄")
    for tool in ("aapt2", "7zz", "debugfs", "e2fsck", "mke2fs", "resize2fs"):
        check(shutil.which(tool), f"找不到 {tool}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent.resolve(), prefix=".waydroid-") as tmp:
        build(args, Path(tmp))


if __name__ == "__main__":
    main()
