#!/bin/sh
# 在離線非 root 測試容器中使用 AdaptiveIconDemo，另可指定高於 API 27 的反例。
set -eu
test "$(id -u)" != 0
cli=/opt/agenticos/agenticos
# 桌面工作程序依 passwd 取得家目錄，與測試 CLI 共用容器的空白 tmpfs。
test -x /check && test -f /sample.apk
test "$(awk -F: -v uid="$(id -u)" '$3==uid {print $6}' /etc/passwd)" = /tmp
export HOME=/tmp
test ! -e "$HOME/.config/agenticos/android-engine"
"$cli" --android --set-engine shiraz
"$cli" --android --status --json > "$HOME/status"
grep -q '"runtime":"/usr/local/libexec/agenticos-shiraz"' "$HOME/status"
grep -q '"private_wayland":true' "$HOME/status"
if test "$#" -gt 0; then
    "$cli" --android --check "$1" --json > "$HOME/info"
    grep -o '"min_sdk":[0-9]*' "$HOME/info"
    if "$cli" --android --desktop "$1" --json > "$HOME/rejected"; then exit 1; fi
    cat "$HOME/rejected"
    grep -q '"dispatched":false' "$HOME/rejected"
    grep -q 'API 27' "$HOME/rejected"
fi
export AOS_ANDROID_SHIRAZ_SMOKE=1 AOS_ANDROID_UI_SMOKE=/sample.apk AOS_ANDROID_MCP_SMOKE=/mcp
/check /fonts
grep -a -q "SHIRAZ_WINDOW backend=wayland" "$HOME"/.cache/shiraz-apps/*/runs/*/stderr.log
test -z "$(find /tmp -type d -name 'shiraz-run-*' -print -quit)"
