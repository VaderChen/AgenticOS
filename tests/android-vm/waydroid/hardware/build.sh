#!/bin/bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
sdk=$ANDROID_HOME/platforms/android-36/android.jar
out=$(cd "$1" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
mkdir assets classes
codecs=(avc hevc)
case ${3:-} in
    --graphics-only) codecs=() ;;
    '') ;;
    *) echo '第三個參數只接受 --graphics-only' >&2; exit 2 ;;
esac
for codec in ${codecs[@]+"${codecs[@]}"}; do
    args=(-c:v libx264 -profile:v main)
    if [[ $codec == hevc ]]; then args=(-c:v libx265 -x265-params log-level=error:pools=2 -tag:v hvc1); fi
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=320x180:rate=24 -frames:v 12 "${args[@]}" -bf 3 "assets/$codec.mp4"
done
aapt2 link -I "$sdk" --manifest "$src/AndroidManifest.xml" -A assets -0 mp4 -o probe.apk
case ${2:-3} in
    3) cp "$src/Probe.java" . ;;
    2) sed 's/boolean ES3=true/boolean ES3=false/' "$src/Probe.java" > Probe.java ;;
    *) echo '請指定 GLES 版本 2 或 3' >&2;exit 2 ;;
esac
if [[ ${3:-} == --graphics-only ]]; then
    sed 's/boolean VIDEO=true/boolean VIDEO=false/' Probe.java > graphics
    mv graphics Probe.java
fi
"$JAVA_HOME/bin/javac" --release 11 -cp "$sdk" -d classes Probe.java
d8 --lib "$sdk" --min-api 29 classes/os/agentic/hwprobe/*.class
zip -q probe.apk classes.dex
"$JAVA_HOME/bin/keytool" -genkeypair -alias smoke -keystore test.jks -storepass android -keypass android -dname CN=Smoke -keyalg RSA -validity 2
apksigner sign --ks test.jks --ks-pass pass:android --out "$out/Probe.apk" probe.apk
