#!/bin/sh
# 使用同一組 ARM64 客體檔案測試 Agent 新功能及既有桌面，逐項列出失敗項目。
set -eu
scripts=$(cd "$(dirname "$0")" && pwd)
bin=${1:?請指定含 agenticos 和 agenticos-monitor 的 ARM64 Linux 目錄}
xc=${2:?請指定 llama.xcframework 絕對路徑}
python=${PYTHON:-python3}
failed=0
check() {
    name=$1
    shift
    printf '\n【%s】\n' "$name"
    if ! "$@"; then
        printf '失敗：%s\n' "$name" >&2
        failed=1
    fi
}
check "ARM64 工具通道" "$python" -B "$scripts/agent-tools-smoke.py" "$bin/agenticos"
check "主機資源、MCP 與工作數調度" "$python" -B "$scripts/agent-pressure-smoke.py" "$bin/agenticos-monitor"
check "模型工具往返與推論預算" sh "$scripts/inference-budget-smoke.sh" "$xc"
for test in desktop-control panel-input widget-line wallpaper-metal wallpaper-gif embedded-media; do
    check "$test" sh "$scripts/$test-smoke.sh"
done
if [ -n "${3:-}" ]; then
    check "外接磁碟五分鐘播放" sh "$scripts/long-media-smoke.sh" 300 "$3"
fi
exit "$failed"
