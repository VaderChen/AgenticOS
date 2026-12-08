#!/bin/sh
# APK 寫入完成後，再整理本次交易影響的唯讀映像。
/opt/agenticos/compact-system-images --installed "$@" ||
    echo '瀏覽器映像尚未整理。可執行 /opt/agenticos/compact-system-images --installed 重試。' >&2
