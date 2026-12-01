#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
case "$(uname -s)" in
  Darwin)
    say -v Samantha -r 135 -o build/voice-en.aiff 'Open a new conversation'
    say -v "$(say -v '?' | awk '/^Meijia / && /zh_TW/ { sub(/ *zh_TW.*/, ""); print; exit }')" -r 155 -o build/voice-zh.aiff '請打開新的對話'
    suffix=aiff ;;
  *)
    espeak-ng -v en-us -w build/voice-en.wav 'Open a new conversation'
    espeak-ng -v cmn-latn-pinyin -w build/voice-zh.wav '請打開新的對話'
    suffix=wav ;;
esac
for language in en zh; do
    ffmpeg -loglevel error -y -i "build/voice-$language.$suffix" -ar 16000 -ac 1 -f s16le "build/voice-$language.pcm"
done
cargo test --locked --release --test services native_bilingual_speech -- --ignored --nocapture
