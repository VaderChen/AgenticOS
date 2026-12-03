#!/bin/sh
set -eu

if [ "$#" -ne 3 ]; then
    echo '用法：prepare-tablet-webview-kernel.sh <Linux 核心原始碼目錄> <原始核心組態> <輸出組態>' >&2
    exit 2
fi
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)
kernel=$(CDPATH='' cd "$1" && pwd -P)
baseline=$2
output=$3
fragment="$root/linux/webview/native-kernel.config"
if ! grep -qx 'CONFIG_ARM64=y' "$baseline"; then
    echo '請提供既有板級 ARM64 核心組態。' >&2
    exit 1
fi
if [ -e "$output" ] || [ -L "$output" ]; then
    echo '輸出組態已存在，請指定新的檔名。' >&2
    exit 1
fi

cd "$root"
. ./scripts/build-env.sh
cd - >/dev/null
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-kconfig.XXXXXX")
temporary=''
trap 'rm -rf "$stage"; if [ -n "$temporary" ]; then rm -f "$temporary"; fi' EXIT
config="$stage/.config"
export KCONFIG_CONFIG="$config"
cp "$baseline" "$stage/baseline.config"
cp "$fragment" "$stage/webview.config"
(cd "$stage" && sh "$kernel/scripts/kconfig/merge_config.sh" -m baseline.config webview.config) >/dev/null
make -s -C "$kernel" O="$stage" ARCH=arm64 olddefconfig

while IFS= read -r setting; do
    if ! grep -Fqx "$setting" "$config"; then
        printf '所選核心無法啟用 %s\n' "$setting" >&2
        exit 1
    fi
done < "$fragment"

# 保留原始板級組態的模組 ABI 與簽章政策。模組本身仍須與候選核心分別驗證。
module_settings='^CONFIG_(MODULES|MODVERSIONS|MODULE_SIG(_[A-Z0-9_]+)?)='
grep -E "$module_settings" "$baseline" > "$stage/module-before" || :
grep -E "$module_settings" "$config" > "$stage/module-after" || :
LC_ALL=C sort -o "$stage/module-before" "$stage/module-before"
LC_ALL=C sort -o "$stage/module-after" "$stage/module-after"
if ! cmp -s "$stage/module-before" "$stage/module-after"; then
    echo '解析後的核心組態改動了模組或簽章設定。' >&2
    diff -u "$stage/module-before" "$stage/module-after" >&2 || :
    exit 1
fi

sed -nE 's/^(CONFIG_[A-Z0-9_]+)=(y|m)$/\1/p' "$baseline" | LC_ALL=C sort -u > "$stage/enabled-before"
sed -nE 's/^(CONFIG_[A-Z0-9_]+)=(y|m)$/\1/p' "$config" | LC_ALL=C sort -u > "$stage/enabled-after"
LC_ALL=C comm -23 "$stage/enabled-before" "$stage/enabled-after" > "$stage/removed-settings"
if [ -s "$stage/removed-settings" ]; then
    echo '所選核心來源解析後停用或缺少下列原設定。' >&2
    cat "$stage/removed-settings" >&2
fi

temporary=$(mktemp "$(dirname "$output")/.agenticos-native-config.XXXXXX")
cp "$config" "$temporary"
chmod 644 "$temporary"
ln "$temporary" "$output"
printf '已產生 ARM64 原生 WebView 核心候選組態 %s\n' "$output"
