#!/bin/sh
# 在專案根目錄核對已解開的桌面 APK。僅讀取內容，不執行套件。
set -eu
arch=${1:?請指定 x86_64 或 aarch64}
root=${2:?請指定桌面 APK 解開後的目錄}
case "$arch" in x86_64|aarch64) ;; *) exit 2;; esac
test -d "$root"
for tool in local-ai-server local-ai-strata-model.py local-ai-install-image local-ai-inkling-rocm local-ai-z-image.txt; do
    grep -q "put linux/installer/$tool " linux/installer/packages || {
        echo "缺少 AI 封裝項目 $tool" >&2
        exit 1
    }
done
awk '$1 == "put" && $2 ~ /^linux\/installer\/local-ai/ {print $2, $3, $4}' linux/installer/packages |
while read -r source destination mode; do
    target=$root/$destination
    test ! -L "$target"
    case "${source##*/}" in
        local-ai|local-ai-server|local-ai-inkling-direct.jinja|local-ai.openrc|local-ai-api.openrc) ;;
        *) if [ "$arch" = aarch64 ]; then
               test ! -e "$target" || { echo "ARM64 意外包含 $destination" >&2; exit 1; }
               continue
           fi ;;
    esac
    test -f "$target" && cmp -s "$source" "$target" || {
        echo "$arch 缺少 $destination 或內容不符" >&2
        exit 1
    }
    test "$(stat -c %a "$target")" = "$mode" || {
        echo "$arch 的 $destination 權限不符" >&2
        exit 1
    }
done
echo "$arch 桌面套件的 AI 工具、模型清單與權限通過檢查。"
