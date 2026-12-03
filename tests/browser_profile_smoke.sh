#!/bin/sh
# 使用可丟棄的 ext4 檔案測試設定檔移轉，適合用一般 Linux 帳號執行。
set -eu
source_dir=$(CDPATH= cd "$(dirname "$0")/.." && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
origin="$work/profile.ext4"
profile="$work/browser-profile"
entry=.config/agenticos-chrome/Default/Preferences
mkdir -p "$work/seed/${entry%/*}"
printf '%s\n' '{"homepage":"https://example.invalid/"}' > "$work/seed/$entry"
truncate -s 32M "$origin"
mkfs.ext4 -q -F -d "$work/seed" "$origin"
before=$(sha256sum "$origin")
sh "$source_dir/linux/browser/migrate-profile" "$origin" "$profile"
cmp "$work/seed/$entry" "$profile/$entry"
test "$(stat -c %a "$profile")" = 700
test "$(sha256sum "$origin")" = "$before"
if sh "$source_dir/linux/browser/migrate-profile" "$origin" "$profile"; then exit 1; fi
cmp "$work/seed/$entry" "$profile/$entry"

printf '%s\n' invalid > "$work/broken.ext4"
if sh "$source_dir/linux/browser/migrate-profile" "$work/broken.ext4" "$work/failed" 2>/dev/null; then exit 1; fi
test ! -e "$work/failed"
echo 'Chrome 設定移轉、來源校驗、重試及失敗回復均通過。'
