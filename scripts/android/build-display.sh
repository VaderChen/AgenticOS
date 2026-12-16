#!/bin/sh
# 從 ATL 的 api-impl.jar 建置單顯示器版本，原始檔和使用者 APK 保持不變。
set -eu
src=$(cd "$(dirname "$0")" && pwd)
input=${1:?請指定 ATL api-impl.jar}
output=${2:?請指定新的輸出 jar 路徑}
: "${ANDROID_HOME:?需要 Android SDK}" "${DEXLIB_CP:?需要 dexlib2 與 Guava 類別路徑}"
sdk=${ANDROID_API:-35}
d8="$ANDROID_HOME/build-tools/${BUILD_TOOLS:-36.0.0}/d8"
lib="$ANDROID_HOME/platforms/android-$sdk/android.jar"
test ! -e "$output" && test ! -L "$output" || { echo '輸出檔已存在' >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unzip -p "$input" classes.dex > "$tmp/base.dex"
python3 - "$tmp/base.dex" <<'PY2'
from pathlib import Path
import sys, hashlib
# 只對已核對的 ATL 0_git20261019-r1 實作合併，避免覆蓋上游的新方法。
if hashlib.sha256(Path(sys.argv[1]).read_bytes()).hexdigest() != "b32f5057df2b8abfab832e0e5e6a222151c6f9197cecda927e4c5e7b24f76971":
    raise SystemExit("未驗證的 ATL 基底，請先確認上游的顯示和媒體路由實作")
PY2
mkdir "$tmp/patch" "$tmp/result"
javac --release 8 -classpath "$lib" -d "$tmp" "$src/compat/android/hardware/display/DisplayManager.java" "$src"/compat/android/media/*.java \
    "$src"/compat/android/app/job/*.java "$src/compat/android/os/Environment.java" "$src/compat/android/content/Context.java" "$src/compat/android/app/ActivityManager.java" "$src/compat/android/provider/Settings.java" "$src"/compat/android/net/*.java "$src/compile-only/android/os/SystemProperties.java"
"$d8" --min-api 28 --lib "$lib" --output "$tmp/patch" "$tmp/android/hardware/display/DisplayManager.class" "$tmp"/android/media/*.class "$tmp"/android/net/*.class "$tmp"/android/app/job/*.class "$tmp/android/os/Environment.class" "$tmp/android/content/Context.class" "$tmp/android/app/ActivityManager.class" "$tmp/android/provider/Settings\$System.class"
javac -classpath "$DEXLIB_CP" -d "$tmp" "$src/MergeDisplay.java"
java -cp "$tmp:$DEXLIB_CP" MergeDisplay "$tmp/base.dex" "$tmp/patch/classes.dex" "$tmp/result/classes.dex"
python3 - "$input" "$tmp/result/classes.dex" "$output" <<'PY'
from pathlib import Path
from zipfile import ZipFile
import sys
with ZipFile(sys.argv[1]) as source:
    names = source.namelist()
    if names.count("classes.dex") != 1 or any(n.upper().endswith((".RSA", ".DSA", ".EC", ".SF")) for n in names):
        raise SystemExit("不支援已簽章或結構異常的 ATL 程式庫")
    with ZipFile(sys.argv[3], "x") as target:
        for entry in source.infolist():
            data = Path(sys.argv[2]).read_bytes() if entry.filename == "classes.dex" else source.read(entry)
            target.writestr(entry, data)
PY
