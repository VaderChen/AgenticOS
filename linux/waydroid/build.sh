#!/bin/sh
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
dest=${1:?請指定輸出目錄}
sdk=${ANDROID_HOME:-$HOME/Library/Android/sdk}
tools=$sdk/build-tools/${ANDROID_BUILD_TOOLS:-36.0.0}
api=$sdk/platforms/android-${ANDROID_SDK_VERSION:-36}/android.jar
mkdir -p "$dest"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$JAVA_HOME/bin/javac" --release 11 -encoding UTF-8 -classpath "$api" -d "$work" "$here/Window.java"
"$tools/d8" --lib "$api" --min-api 33 --output "$dest/window.jar" "$work"/os/agentic/waydroid/*.class

ndk=${ANDROID_NDK_HOME:-$sdk/ndk/27.2.12479018}
cc=$(find "$ndk/toolchains/llvm/prebuilt" -name aarch64-linux-android33-clang -print -quit)
"$cc" -O3 -shared -fPIC -Wall -Wextra -Werror -Wl,-z,max-page-size=16384 -o "$dest/libaosframes.so" "$here/frames.c"
if [ "${2:-}" = --window-only ]; then exit 0; fi

# 此開發版身分只用於 AgenticOS 自有的帳號元件，與 Android 的帳號加密金鑰分開。
umask 077
keys="$dest/private"
mkdir -p "$keys"
if [ ! -f "$keys/account.p12" ]; then
    openssl rand -hex 32 > "$keys/store.pass"
    "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$keys/account.p12" -alias agenticos \
        -storepass:file "$keys/store.pass" -keyalg RSA -keysize 3072 -validity 3650 \
        -dname 'CN=AgenticOS development'
fi
# 讓 Gradle 在臨時目錄合併官方 Play 服務的資源與宣告，簽章仍在建置程序之外完成。
project="$work/account"
mkdir -p "$project/src/main/java"
cp "$here/account/"*.gradle "$project/"
cp "$here/account/AndroidManifest.xml" "$project/src/main/"
cp "$here/account/"*.java "$project/src/main/java/"
ANDROID_HOME="$sdk" "${GRADLE_BIN:-gradle}" --no-daemon --max-workers=4 -p "$project" \
    -Pandroid.useAndroidX=true assembleRelease
unsigned="$project/build/outputs/apk/release/account-release-unsigned.apk"
"$tools/apksigner" sign --ks "$keys/account.p12" --ks-pass "file:$keys/store.pass" \
    --v4-signing-enabled false --out "$work/Google.apk" "$unsigned"
"$tools/apksigner" verify "$work/Google.apk"
if "$tools/aapt2" dump permissions "$work/Google.apk" | grep -q 'android.permission.INTERNET'; then
    echo '帳號元件不可直接取得網路權限。' >&2
    exit 1
fi
install -m 600 "$work/Google.apk" "$dest/Google.apk"
