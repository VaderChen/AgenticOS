#!/bin/sh
# 在非 root、離線的 apklayer 測試環境核對 APK 轉換，不啟動應用或存取顯示器。
# 比照 apklayer v0.5.19 的 cli/apps.cpp，保留原有 DenyInstrument 與 VerifyInstall。
set -eu
test "$(id -u)" != 0
converter=${1:?請提供 dex2jvm.jar}
apk=${2:?請提供 APK}
bundle=${3:?請提供已核對來源的執行環境 tar.zst}
native=${4:-/usr/lib/apklayer/native}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar --no-same-owner -xf "$bundle" -C "$work" ./aosp/Robolectric_all.jar ./aosp/android-all
host="$native/aosp/host-classes.jar"
export ANDROID_HOME="$work" ANDROID_SDK_ROOT="$work"
java -Duser.home="$work" -cp "$converter:$work/aosp/android-all/*" io.github.kksimp.dex2jvm.Main --store "$apk" "$work/raw.jar"
java -cp "$native/libs/*:$host" apklayer.tools.DenyInstrument "$work/raw.jar" "$work/classes.jar"
java -Xbootclasspath/a:"$work/aosp/Robolectric_all.jar" -cp "$host:$converter" apklayer.tools.VerifyInstall "$apk" "$work/classes.jar"
