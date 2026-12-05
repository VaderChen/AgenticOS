#!/bin/sh
set -eu

if [ "$#" -eq 1 ] && [ "$1" = --help ]; then
    printf '%s\n' '用法：file-summary.sh 檔案路徑'
    exit 0
fi
if [ "$#" -ne 1 ]; then
    printf '%s\n' '請提供一個檔案路徑。' >&2
    exit 2
fi
if [ ! -f "$1" ] || [ ! -r "$1" ]; then
    printf '%s\n' '無法讀取指定檔案。' >&2
    exit 1
fi
counts=$(LC_ALL=C wc -l -w -c < "$1")
# wc 的三個欄位為以空白分隔的數字。
set -- $counts
printf 'lines\t%s\nwords\t%s\nbytes\t%s\n' "$1" "$2" "$3"
