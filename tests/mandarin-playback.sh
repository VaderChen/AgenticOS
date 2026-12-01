#!/bin/sh
# 檢查正式播報入口的注音、數字、語速和實際音訊，不需要收音或連網。
set -eu
base=$(cd "${1:-/opt/agenticos/voice}" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
phones() { "$base/loader" --library-path "$base/lib" "$base/voice-phones" "$base/mandarin"; }
test "$(printf '%s\n' '23°C、−2.5～3°C、0％、3:45' | LC_ALL=C awk -f "$base/mandarin.awk")" = '攝氏23度、攝氏負2.5到3度、百分之0、3點45分'
# 「垃圾」在這本台灣詞典讀 ㄌㄜˋ ㄙㄜˋ，「銀行」是 ㄧㄣˊ ㄏㄤˊ。
test "$(printf '垃圾\n' | phones)" = '11:4:0 27:4:0 24:4:0 27:4:0 '
test "$(printf '銀行\n' | phones)" = '38:2:0 34:2:0 14:2:0 35:2:0 '
cat > "$tmp/paplay" <<'PLAY'
#!/bin/sh
printf '%s\n' "$*" > "$QA_WAV.args"
cat > "$QA_WAV"
PLAY
chmod +x "$tmp/paplay"
unset AGENTICOS_ALSA_OUTPUT
export PATH="$tmp:$PATH" PULSE_SERVER=qa
for lang in zh-TW en; do
    if [ "$lang" = zh-TW ]; then phrase='你好，這是台灣華語，氣溫是23°C。'; else phrase='This is a speaking rate test.'; fi
    for rate in 75 125; do
        printf '%s\n' "$phrase" | AGENTICOS_SPEECH_RATE="$rate" QA_WAV="$tmp/$rate.wav" "$base/speak" "$lang"
    done
    slow=$(wc -c < "$tmp/75.wav")
    fast=$(wc -c < "$tmp/125.wav")
    test "$slow" -gt "$((fast * 12 / 10))" && test "$fast" -gt 22050
    printf '%s 0.75×=%d 1.25×=%d bytes\n' "$lang" "$slow" "$fast"
    if [ "$lang" = zh-TW ]; then
        grep -q -- '--raw --format=s16le --rate=48000 --channels=2' "$tmp/125.wav.args"
        test "$((fast % 4))" -eq 0
        od -v -An -td2 "$tmp/125.wav" | awk '{for(i=1;i<=NF;i+=2){if($i!=$(i+1))bad=1;v=($i<0?-$i:$i);if(v>peak)peak=v}} END{exit(bad||peak<3000||peak>29700)}'
    fi
done
echo '台灣華語、溫度、時間、語速及雙聲道波形通過。'
