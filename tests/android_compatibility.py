#!/usr/bin/env python3
"""一次執行互動測試、啟動矩陣與 SDK／NDK 比對。拒絕把介面名稱相符視為程式可用。"""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

TESTS = Path(__file__).resolve().parent


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def differences(previous, current):
    if previous["platform"] != current["platform"] or previous["catalog"] != current["catalog"]:
        raise ValueError("測試平台或樣本雜湊不同，請將報告放入不同目錄")
    before = set(previous["launched"])
    after = set(current["launched"])
    return sorted(after - before), sorted(before - after)


def link_failures(matrix, ndk):
    """依啟動時實際發生的連結錯誤彙整。只把同一 ABI 的相同符號算入共同缺口。"""
    entries = []
    users = defaultdict(set)
    for line in matrix.read_text(encoding="utf-8").splitlines():
        if not line.startswith("{"):
            continue
        row = json.loads(line)
        problem = row.get("link_error")
        if not problem:
            continue
        names = problem["symbols"]
        if (not row["error"] or not row["selected"] or names != sorted(set(names))
                or len(names) > problem["missing_count"]
                or problem["truncated"] != (len(names) < problem["missing_count"])):
            raise ValueError("連結錯誤清單不一致")
        entries.append(dict(package=row["package"], abi=row["selected"], **problem))
        for symbol in names:
            users[row["selected"], symbol].add(row["package"])
    providers = defaultdict(list)
    for library, names in ndk["missing_by_provider"].items():
        for symbol in names:
            providers[symbol].append(library)
    shared = [dict(abi=abi, symbol=symbol, packages=sorted(affected),
                   providers=sorted(providers[symbol]))
              for (abi, symbol), affected in sorted(users.items()) if len(affected) > 1]
    for item in entries:
        item["shared_count"] = sum(len(users[item["abi"], symbol]) > 1 for symbol in item["symbols"])
    return dict(failures=entries, shared=shared)


def summarize(markdown, sdk, ndk, platform, links):
    lines = [markdown.rstrip(), "", "## 介面缺口", "",
             f"實測平台為 {platform['host_abi']}，SDK 公開介面基準為 API {sdk['api_level']}。"
             "依實際停止的套件數排序，同一個繼承方法依 SDK 的宣告類別合併。"
             "靜態引用只用於排定優先順序。", "",
             "| 停止套件數 | 靜態引用套件數 | 平台宣告 |", "|---:|---:|---|"]
    for api in sdk["first_api_blockers"][:10]:
        owner = api["owner"].replace("/", ".")
        member = api["member"].replace("|", "｜").replace("`", "'").replace("\n", " ")
        count = api["referenced"] if api["referenced"] is not None else "未統計"
        verified = "" if api["sdk"] else "（未列入 SDK）"
        lines.append(f'| {api["blocked"]} | {count} | `{owner}.{member}`{verified} |')
    if links["failures"]:
        lines += ["", "## 啟動時未解析的原生符號", "",
                  "每個樣本只列出首個連結失敗的 ELF。共同缺口指同一 ABI 上另有樣本也在啟動時缺少的符號。", "",
                  "| 套件 | ABI | 函式庫 | 必要符號缺口 | 其中共同缺口 |", "|---|---|---|---:|---:|"]
        for item in links["failures"]:
            mark = "（清單截短）" if item["truncated"] else ""
            lines.append(f'| `{item["package"]}` | {item["abi"]} | `{item["library"]}` | '
                         f'{item["missing_count"]} | {item["shared_count"]}{mark} |')
        groups = defaultdict(list)
        for item in links["shared"]:
            groups[item["abi"], tuple(item["providers"])].append(item["symbol"])
        if groups:
            lines += ["", "下表按 NDK 公開名稱推定可能的來源。完整清單和受影響套件見測試輸出的 `link-errors.json`。", "",
                      "| ABI | 可能來源 | 共同缺口數 | 範例 |", "|---|---|---:|---|"]
            for (abi, sources), names in sorted(groups.items()):
                provider = "、".join(sources) or "未比對到"
                example = "、".join(name.replace("`", "'").replace("|", "｜")[:70]
                                   for name in names[:4] if name.isprintable())
                lines.append(f"| {abi} | {provider} | {len(names)} | `{example}` |")
    public = len(ndk["by_symbol"])
    missing = len(ndk["missing_public"])
    lines += ["", "## 原生函式庫", "",
              f'{len(ndk["packages"])} 個樣本含目標架構原生庫，合計直接引用 {public:,} 個不重複的 NDK 公開符號。'
              f"助手提供其中 {public - missing} 個名稱。統計涵蓋所有目標 ABI，"
              "未納入弱引用、間接連結或動態查找，也未驗證每個函式的行為。", "",
              "| NDK 函式庫 | 缺少的公開符號數 | 引用函式庫的套件數 |", "|---|---:|---:|"]
    for name, symbols in sorted(ndk["missing_by_provider"].items(), key=lambda kv: (-len(kv[1]), kv[0])):
        lines.append(f'| `{name}` | {len(symbols)} | {ndk["by_library"][name]} |')
    return "\n".join(lines) + "\n"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("cli", type=Path)
    p.add_argument("samples", type=Path)
    p.add_argument("out", type=Path, help="使用相同目錄可與上回的成功清單比較")
    p.add_argument("--sdk", type=Path, default=Path(os.environ.get("ANDROID_HOME", Path.home() / "Library/Android/sdk")))
    p.add_argument("--ndk", type=Path, default=os.environ.get("ANDROID_NDK_HOME"))
    p.add_argument("--helper", type=Path)
    p.add_argument("--download", action="store_true", help="下載清單內缺少的檔案，驗證後執行")
    args = p.parse_args()
    cli = args.cli.resolve()
    helper = (args.helper or cli.with_name("agenticos-android-native")).resolve()
    ndk = args.ndk or args.sdk / "ndk/27.2.12479018"
    xml = args.sdk / "platforms/android-36/data/api-versions.xml"
    if not xml.is_file() or not ndk.is_dir() or not helper.is_file() or not cli.is_file():
        p.error("需要本機 SDK 36、NDK、AgenticOS 與相同架構的原生助手")
    status = json.loads(subprocess.check_output([cli, "--android", "--status", "--json"]))
    platform = {k: status[k] for k in ("host_abi", "arm32_native", "native_helper_present")}
    platform["os"] = sys.platform
    current = dict(platform=platform, catalog=hashlib.sha256((TESTS / "android_samples.tsv").read_bytes()).hexdigest())
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    baseline = out / "baseline.json"
    previous = read_json(baseline) if baseline.exists() else None
    with tempfile.TemporaryDirectory(dir=out) as scratch:
        folder = Path(scratch)
        def run(test, *params, stdout=None):
            subprocess.run([sys.executable, TESTS / test, *params], check=True, stdout=stdout)

        matrix = folder / "matrix.log"
        with matrix.open("wb") as output:
            run("android_direct_smoke.py", cli, args.samples, "--matrix",
                *(["--download"] if args.download else []), stdout=output)
        print(matrix.read_text().splitlines()[0], flush=True)
        summary = folder / "android-compatibility.md"
        run("android_sdk.py", xml, "--samples", args.samples, "--matrix", matrix,
            "--report", folder / "sdk.json", "--summary", summary)
        symbols = folder / "symbols.txt"
        symbols.write_bytes(subprocess.check_output([helper, "--symbols"]))
        run("android_ndk.py", ndk, args.samples, folder / "ndk.json", "--symbols", symbols)
        sdk = read_json(folder / "sdk.json")
        native = read_json(folder / "ndk.json")
        if sdk["api_level"] != native["api_level"]:
            raise ValueError("SDK 與 NDK 的 API 基準不一致")
        current["launched"] = sdk["launched"]
        added, lost = differences(previous, current) if previous else ([], [])
        links = link_failures(matrix, native)
        (folder / "link-errors.json").write_text(json.dumps(links, ensure_ascii=False, indent=2) + "\n",
                                                 encoding="utf-8")
        print("啟動連結失敗", len(links["failures"]), "共同缺少符號", len(links["shared"]))
        summary.write_text(summarize(summary.read_text(), sdk, native, platform, links), encoding="utf-8")
        for item in folder.iterdir():
            item.replace(out / item.name)
        if previous:
            print("新增首畫面", added, "失去首畫面", lost)
        if lost:
            raise SystemExit("先前可啟動的樣本發生回歸，已保留原基準")
        snapshot = folder / "baseline.json"
        snapshot.write_text(json.dumps(current, indent=2) + "\n")
        snapshot.replace(baseline)
        print("報告", out / summary.name)


if __name__ == "__main__":
    main()
