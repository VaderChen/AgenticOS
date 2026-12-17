#!/bin/sh
# 在隔離的 Linux 環境一起驗證計畫、系統資源調度與既有 MCP 行為。
set -eu
binary=${1:?請提供 agenticos 執行檔路徑}
tests=$(dirname "$0")
for suite in plan_checklist dispatch_mcp app_tool_discovery device_archive_discovery uuid_time mcp_deferred mcp_progress mcp_parallel mcp_cancel; do
    python3 -B "$tests/${suite}_smoke.py" "$binary"
done
