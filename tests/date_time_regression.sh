#!/bin/sh
# 在 Linux 同時驗證既有的日曆與時區功能，以及時間戳換算。
set -eu
binary=${1:?請提供 agenticos 執行檔路徑}
tests=$(dirname "$0")
for suite in calendar_query calendar_mcp world_clock_convert timestamp_calendar; do
    python3 -B "$tests/${suite}_smoke.py" "$binary"
done
