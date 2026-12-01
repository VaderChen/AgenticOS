#!/bin/sh
# 把離線國語模型、C 推論程式和授權放進同一個 Linux 語音套件。
set -eu
arch=${1:?請指定 ARM64 或 X64}
runtime=${2:?請指定已備妥的語音套件目錄}
case "$arch" in
    ARM64) cpu=aarch64; sdk=linux-aarch64-shared-cpu-lib; sdk_hash=e67c22b1d06a20cd5e1577d14be2d80d9be7cf555dc0732b9af3dbc37843a5dc ;;
    X64) cpu=x86_64; sdk=linux-x64-shared-lib; sdk_hash=898e710a00ae0ed64e82d8696f65e40969e18c65e664b41fa80c52c4d865bd33 ;;
    *) exit 2 ;;
esac
cache=${AGENTICOS_VOICE_CACHE:-build/voice-packages}/narrator
mkdir -p "$cache" "$runtime/mandarin" "$runtime/licenses"
tmp=$(mktemp -d "$cache/work.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fetch() {
    name=$1 url=$2 digest=$3
    if ! { test -f "$cache/$name" && printf '%s  %s\n' "$digest" "$cache/$name" | shasum -a 256 -c - >/dev/null; }; then
        curl -fLsS --retry 2 "$url" -o "$tmp/$name"
        printf '%s  %s\n' "$digest" "$tmp/$name" | shasum -a 256 -c -
        mv -f "$tmp/$name" "$cache/$name"
    fi
}
version=v2.0.3
repo=https://github.com/k2-fsa/sherpa-onnx
ort=https://cdn.jsdelivr.net/gh/microsoft/onnxruntime@v1.28.2
sdk_name=sherpa-onnx-$version-$sdk
prime=https://huggingface.co/Luigi/PrimeTTS/resolve/7c47a46121d7006b2fc3cf7c49349fe5a86a9c5d
prism=https://huggingface.co/PrismLive/PrismVoice-TW/resolve/f2ce751a6bd50794c7df4c29d3a49cec4b781b9c
fetch "$sdk_name.tar.bz2" "$repo/releases/download/$version/$sdk_name.tar.bz2" "$sdk_hash"
fetch prime.onnx "$prime/v21_mbistft_16k/primetts_v21_3voice.onnx" 0cf64ad010a9b92201222533900ece31562a0181e7a8e435e5de83b3d72b4bdf
fetch prime-lexicon.json "$prism/lexicon.json" 0b70bde59e385b0387d733fdc095424962171eb6c24ec3197f038a3eda077a6d
fetch McBopomofo "$prism/LICENSE-McBopomofo.txt" 72ed32193b0c629def66df63791b2fb125946b593a3251380e6b949488f47b72
fetch cmudict.dict "$prism/cmudict.dict" 81917843c7f44ce2b094ac63873c2c7a4cf802040792c455ba3ca406891c3d22
fetch LICENSE-cmudict.txt "$prism/LICENSE-cmudict.txt" bd4ce8e44170a5f9f481310ca85c51de3c4f851a65e679b40e603b143bd3542a
fetch onnxruntime_c_api.h https://cdn.jsdelivr.net/gh/microsoft/onnxruntime@v1.18.1/include/onnxruntime/core/session/onnxruntime_c_api.h 1e12ca259f96f6311bc7a4f66d8c61a7c158eeb1c341dd39be9dd1ebf1ef5b75
fetch onnxruntime "$ort/LICENSE" 2f07c72751aed99790b8a4869cf2311df85a860b22ded05fa22803587a48922c
fetch onnxruntime-third-party "$ort/ThirdPartyNotices.txt" 0e07b95f3a8d6230037707c5c4a2b554d12c4cb67369669ac255635528ffcee2
tar -xjf "$cache/$sdk_name.tar.bz2" -C "$runtime/lib" --strip-components 2 "$sdk_name/lib/libonnxruntime.so"
cp "$cache/prime.onnx" "$cache/cmudict.dict" "$runtime/mandarin/"
cp "$cache/prime-lexicon.json" "$runtime/mandarin/lexicon.json"
cp "$cache/McBopomofo" "$cache/LICENSE-cmudict.txt" "$cache/onnxruntime" "$cache/onnxruntime-third-party" "$runtime/licenses/"
cp assets/Apache-2.0.txt "$runtime/licenses/PrimeTTS-Apache-2.0"
zig cc -target "$cpu-linux-gnu.2.28" -std=c11 -O2 -s -Wall -Wextra -Werror -I"$cache" -L"$runtime/lib" linux/voice/narrate.c -lonnxruntime -pthread -lm -o "$runtime/narrate"
ln -s libonnxruntime.so "$runtime/lib/libonnxruntime.so.1.28.2"

case "$arch" in ARM64) platform=arm64 ;; X64) platform=amd64 ;; esac
# 在對應架構預先最佳化計算圖，平板不必每次重新最佳化。
docker run --rm --platform "linux/$platform" -v "$runtime:/voice" debian:bookworm-slim /voice/loader --library-path /voice/lib /voice/narrate /voice --optimize
test -s "$runtime/mandarin/prime.ort" && rm "$runtime/mandarin/prime.onnx"
