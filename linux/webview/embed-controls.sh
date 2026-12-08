#!/bin/sh
# 發行引擎與圖形測試使用相同的系統調色盤、控制項樣式與提示行為。
set -eu
cd "$(dirname "$0")"

embed() {
    od -An -v -tu1 | LC_ALL=C awk -v symbol="$1" '
        BEGIN {print "static const char " symbol "[] = {"}
        {for (i=1; i<=NF; i++) printf "%s,", $i; print ""}
        END {print "0};"}'
}

{
    awk -F '[(),[:space:]]+' 'BEGIN {print ":root {"}
        /^AOS_COLOR/ {print "--aos-" $3 ": #" $4 ";"}
        /^AOS_METRIC/ {print "--aos-" $3 ": " $4 $5 ";"}
        END {print "}"}' ../theme.def
    cat controls.css
} | embed system_style
embed system_controls < controls.js
