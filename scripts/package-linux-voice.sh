#!/bin/sh
# 打包可在 musl 系統執行的獨立 ALSA 錄放音、離線語音合成與 Vosk 辨識環境。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
arch=${1:?請指定 ARM64 或 X64}
case "$arch" in
    ARM64) cpu=aarch64; platform=arm64; sha=45e95d37755deb07568e79497d7feba8c03aee5a9e071df29961aa023fd94541;;
    X64) cpu=x86_64; platform=amd64; sha=bbdc8ed85c43979f6443142889770ea95cbfbc56cffb5c5dcd73afa875c5fbb2;;
    *) exit 2;;
esac
mkdir -p build/voice-packages dist
cache=${AGENTICOS_VOICE_CACHE:-build/voice-packages}
lib="$cache/vosk-native-linux-$arch.zip"
if [ ! -f "$lib" ]; then
    mkdir -p "$cache"
    curl -fLsS "https://github.com/alphacep/vosk-api/releases/download/v0.3.45/vosk-linux-$cpu-0.3.45.zip" -o "$lib.next"
    mv "$lib.next" "$lib"
fi
if command -v sha256sum >/dev/null; then hash=$(sha256sum "$lib"); else hash=$(shasum -a 256 "$lib"); fi
hash=${hash%% *}
test "$hash" = "$sha"
cargo run --quiet --locked --release --bin voice-assets -- --models-only
cargo zigbuild --locked --release --target "$cpu-unknown-linux-gnu" --bin dictate --bin voice-phones
stage=$(mktemp -d "$PWD/build/voice-packages/work-$arch.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/context" "$stage/runtime"
unzip -p "$lib" '*/libvosk.so' > "$stage/context/libvosk.so"
cp linux/voice/Containerfile "$stage/context/"
cp "${CARGO_TARGET_DIR:-target}/$cpu-unknown-linux-gnu/release/dictate" "$stage/context/"
docker build --platform "linux/$platform" -f "$stage/context/Containerfile" --output "type=local,dest=$stage/runtime" "$stage/context"
sh scripts/package-linux-narrator.sh "$arch" "$stage/runtime"
cp "$stage/context/libvosk.so" "$stage/runtime/"
cp "${CARGO_TARGET_DIR:-target}/$cpu-unknown-linux-gnu/release/dictate" "$stage/runtime/"
cp "${CARGO_TARGET_DIR:-target}/$cpu-unknown-linux-gnu/release/voice-phones" "$stage/runtime/"
cp linux/voice/play linux/voice/capture linux/voice/speak linux/voice/mandarin.awk linux/voice/decode linux/voice/alsa.conf "$stage/runtime/"
chmod 755 "$stage/runtime/play" "$stage/runtime/decode" "$stage/runtime/speak" "$stage/runtime/capture" "$stage/runtime/loader"
cp assets/Apache-2.0.txt "$stage/runtime/licenses/Vosk-Apache-2.0"
COPYFILE_DISABLE=1 tar -czf "dist/AgenticOS-Voice-$arch.tar.gz.next" -C "$stage/runtime" . -C "$PWD/build/voice" en zh-TW ja ko
mv "dist/AgenticOS-Voice-$arch.tar.gz.next" "dist/AgenticOS-Voice-$arch.tar.gz"
