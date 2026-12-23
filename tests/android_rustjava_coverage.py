#!/usr/bin/env python3
"""以固定樣本核對 RustJava 註冊的方法原型。全程不建立 JVM，也不執行 APK。"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import subprocess

from android_samples import collect

REVISION = "464ce1966f9a4c470412a19e55bc4e2695e5292d"
PROBE = r"""
use rustjava_runtime::{classes::{java,org},get_runtime_class_proto};
fn main() {
    for name in [CLASSES] {
        let c = get_runtime_class_proto(name).unwrap();
        println!("C\t{}\t{}\t{}",name,c.parent_class.unwrap_or(""),c.interfaces.join(","));
        for method in c.methods {
            println!("M\t{}\t{}{}\t{}", name,method.name,method.descriptor,method.access_flags.bits());
        }
    }
}
"""


def registry(repo, out):
    rev = subprocess.check_output(["git", "-C", repo, "rev-parse", "HEAD"], text=True).strip()
    if rev != REVISION:
        raise ValueError("請使用 RustJava " + REVISION)
    loader = (repo / "rustjava-runtime/src/loader.rs").read_text()
    registered = loader.split("= runtime_classes![", 1)[1].split("];", 1)[0]
    names = [name.strip() for name in registered.split(",") if name.strip()]
    assert all(re.fullmatch(r"(?:java|org)::[\w:#]+", name) for name in names)
    out.mkdir(parents=True, exist_ok=True)
    src = out / "prototype.rs"
    src.write_text(PROBE.replace("CLASSES", ",\n".join(f"{n}::NAME" for n in names)))
    subprocess.run(["cargo", "build", "--lib", "--locked", "--manifest-path", repo / "Cargo.toml",
                    "-p", "rustjava-runtime", "--target-dir", out], check=True)
    exe = out / "prototype"
    subprocess.run(["rustc", "--edition", "2024", src, "-L", f"dependency={out}/debug/deps",
                    "--extern", f"rustjava_runtime={out}/debug/librustjava_runtime.rlib",
                    "-o", exe], check=True)
    classes, methods = {}, {}
    for line in subprocess.check_output([exe], text=True).splitlines():
        kind, cls, key, payload = line.split("\t")
        if kind == "C":
            classes[cls] = [p for p in [key, *payload.split(",")] if p]
        else:
            methods[cls, key] = int(payload)
    return classes, methods


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("rustjava", type=Path)
    p.add_argument("samples", type=Path)
    p.add_argument("out", type=Path)
    args = p.parse_args()
    classes, methods = registry(args.rustjava, args.out)

    def match(cls, key):
        seen, queue = set(), [cls]
        while queue:
            current = queue.pop()
            if current in seen:
                continue
            seen.add(current)
            flags = methods.get((current, key))
            if flags is not None:
                if flags & 0x400:  # 抽象宣告
                    return "abstract"
                if current == cls:
                    return "direct"
                if not flags & 2:  # 私有方法不能繼承
                    return "inherited"
            if not key.startswith("<"):
                queue.extend(reversed(classes.get(current, [])))
        return "missing"

    def summarize(items):
        java = {(c, m) for c, m in items if c.startswith("java/")}
        owners = {c for c, _ in java}
        counts = Counter(match(*k) for k in java)
        return dict(classes=len(owners), known=len(owners & classes.keys()), methods=len(java),
                    direct=counts["direct"], inherited=counts["inherited"], abstract=counts["abstract"],
                    missing=counts["missing"], javax=sum(c.startswith("javax/") for c, _ in items),
                    android=sum(c.startswith("android/") for c, _ in items))

    totals = set()
    result = {"revision": REVISION, "registry": dict(classes=len(classes), methods=len(methods),
              java_classes=sum(c.startswith("java/") for c in classes),
              java_concrete=sum(c.startswith("java/") and not (v & 0x400)
                                for (c, _), v in methods.items())), "packages": {}}
    for row in Path(__file__).with_name("android_samples.tsv").read_text().splitlines():
        name, digest, _ = row.split("\t")
        refs = collect(args.samples / name, digest)
        result["packages"][name] = summarize(refs)
        totals.update(refs)
    result["union"] = summarize(totals)
    missing = Counter(c for c, key in totals if c.startswith("java/") and match(c, key) == "missing")
    result["missing_classes"] = sorted(missing.items(), key=lambda p: (-p[1], p[0]))[:15]
    (args.out / "coverage.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n")
    print(result["registry"], result["union"])
    for name, data in result["packages"].items():
        if any(s in name for s in ["facebook", "line.android", "youtube", "eval_"]):
            print(name, data)
    print(result["missing_classes"][:7])


if __name__ == "__main__":
    main()
