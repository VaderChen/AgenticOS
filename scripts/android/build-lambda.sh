#!/bin/sh
# 從 ART 的 core-oj-hostdex.jar 建置標準 Lambda 測試版本，原始檔和使用者 APK 保持不變。
set -eu
src=$(cd "$(dirname "$0")" && pwd)
input=${1:?請指定 ART core-oj-hostdex.jar}
output=${2:?請指定新的輸出 jar 路徑}
: "${ANDROID_HOME:?需要 Android SDK}" "${DEXLIB_CP:?需要 dexlib2 與 Guava 類別路徑}"
sdk=${ANDROID_API:-35}
d8="$ANDROID_HOME/build-tools/${BUILD_TOOLS:-36.0.0}/d8"
lib="$ANDROID_HOME/platforms/android-$sdk/android.jar"
test ! -e "$output" && test ! -L "$output" || { echo '輸出檔已存在' >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unzip -p "$input" classes.dex > "$tmp/base.dex"
test "$(shasum -a 256 "$input" | cut -d ' ' -f1)" = dd7ed78316d66d160d761dd23aff60695de5433ab6dabb3260920fed642c530c || {
    echo '僅支援已確認缺少標準 Lambda 實作的 ART 版本' >&2
    exit 1
}
mkdir "$tmp/patch" "$tmp/result"
javac --release 8 -d "$tmp" "$src/compat/java/lang/invoke/LambdaMetafactory.java"
"$d8" --min-api 28 --lib "$lib" --output "$tmp/patch" "$tmp"/java/lang/invoke/*.class
javac -classpath "$DEXLIB_CP" -d "$tmp" "$src/MergeLambda.java"
java -cp "$tmp:$DEXLIB_CP" MergeLambda "$tmp/base.dex" "$tmp/patch/classes.dex" "$tmp/result/classes.dex"
python3 - "$input" "$tmp/result/classes.dex" "$output" <<'PY'
from pathlib import Path
from zipfile import ZipFile
import sys
with ZipFile(sys.argv[1]) as source:
    names = source.namelist()
    if names.count("classes.dex") != 1 or any(n.upper().endswith((".RSA", ".DSA", ".EC", ".SF")) for n in names):
        raise SystemExit("不支援已簽章或結構異常的 ART 程式庫")
    with ZipFile(sys.argv[3], "x") as target:
        for entry in source.infolist():
            data = Path(sys.argv[2]).read_bytes() if entry.filename == "classes.dex" else source.read(entry)
            target.writestr(entry, data)
PY
