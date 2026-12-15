#!/bin/sh
# 在隔離的暫存家目錄核對桌面通訊、儲存搜尋、終端機與本機 MCP。
set -eu
bin=$1
work=$(mktemp -d)
export HOME="$work"
trap 'rm -rf "$work"' EXIT
root=$HOME/docs
mkdir -p "$root/old.bak"
for name in "季報.PDF" "old.bak/季報.docx" "季報.bak" "季報" ".季報.pdf"; do
  printf 'header\nunique-content\n' > "$root/$name"
done
criteria='kind:file ext:pdf ext:.DOCX 季報'
printf '%s\n' "$root/季報.PDF" "$root/old.bak/季報.docx" | sort > "$HOME/expected"
"$bin" --files search-filtered "$root" "$criteria" > "$HOME/out"
{ cat "$HOME/expected"; echo "$root/.季報.pdf"; } | sort > "$HOME/all"
sort "$HOME/out" | diff "$HOME/all" -
"$bin" --files saved-search-add 報告 criteria "$root" "$criteria" visible >/dev/null
"$bin" --files saved-search-run 報告 > "$HOME/out"
sort "$HOME/out" | diff "$HOME/expected" -
"$bin" --files --ui --hide-dotfiles search-filtered "$root" "$criteria" > "$HOME/out"
test "$(grep -c '^R' "$HOME/out")" = 2
grep -q '季報.PDF' "$HOME/out"
grep -q '季報.docx' "$HOME/out"
"$bin" --files --ui search-filtered "$root" 'ext:pdf -ext:.PDF' | grep -q search_criteria
"$bin" --files search-filtered-json "$root" '-ext:bak' > "$HOME/out"
grep -q '/季報"' "$HOME/out"
if grep -q '/季報.bak"' "$HOME/out"; then exit 1; fi
"$bin" --mcp --allow host_filtered_search,host_filtered_text_search > "$HOME/reply" <<EOF
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"host_filtered_search","arguments":{"path":"$root","query":"$criteria"}}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"host_filtered_text_search","arguments":{"path":"$root","query":"unique-content","mode":"literal","filter":"ext:pdf ext:docx"}}}
EOF
tail -2 "$HOME/reply" > "$HOME/matches"
test "$(grep -c '季報.PDF' "$HOME/matches")" = 2
test "$(grep -c '季報.docx' "$HOME/matches")" = 2
grep -q '"line":2' "$HOME/matches"
if grep -Eq '/季報.bak|/\.季報.pdf|unique-content|"isError":true' "$HOME/matches"; then exit 1; fi
echo '桌面搜尋通訊、終端機、儲存查詢與 MCP 檔名及內容搜尋通過'
for term in '多副檔名搜尋' '排除副檔名' 'search multiple extensions' '複数の拡張子を検索' '여러 확장자 검색'; do
  "$bin" --find-tools "$term" --limit 1 --json > "$HOME/discovery"
  grep -q 'host_filtered_search' "$HOME/discovery" || { echo "$term"; exit 1; }
done
echo '四語搜尋工具探索通過'

# 同名的一般檔案仍應被搜尋。排除目錄不占筆數，也不應嘗試讀取。
mkdir -p "$root/Old Files" "$root/pkg/BUILD" "$root/builds" "$root/封存"
for file in 'Old Files/off.txt' 'pkg/BUILD/off.txt' 'builds/on.txt' '封存/off.txt' 'build'; do
  printf 'needle\n' > "$root/$file"
done
chmod 000 "$root/pkg/BUILD"
skip='-dir:"old files" -dir:build -dir:封存'
"$bin" --files search-filtered "$root" "$skip ext:txt" > "$HOME/out"
test "$(cat "$HOME/out")" = "$root/builds/on.txt"
"$bin" --files saved-search-add 排除 criteria "$root" "$skip ext:txt" visible >/dev/null
test "$("$bin" --files saved-search-run 排除)" = "$root/builds/on.txt"
"$bin" --files --ui search-filtered "$root" "$skip ext:txt" > "$HOME/out"
test "$(grep -c '^R' "$HOME/out")" = 1
grep -q 'on.txt' "$HOME/out"
"$bin" --mcp --allow host_filtered_search,host_filtered_text_search > "$HOME/reply" <<EOF
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"host_filtered_search","arguments":{"path":"$root","query":"-dir:build -dir:封存 -dir:\"old files\" kind:file"}}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"host_filtered_text_search","arguments":{"path":"$root","query":"needle","mode":"literal","filter":"-dir:build -dir:封存 -dir:\"old files\""}}}
EOF
chmod 700 "$root/pkg/BUILD"
tail -2 "$HOME/reply" > "$HOME/matches"
test "$(grep -c '/builds/on.txt' "$HOME/matches")" = 2
test "$(grep -c '/build"' "$HOME/matches")" = 2
test "$(grep -c '"skipped":0' "$HOME/matches")" = 2
if grep -Eq 'off.txt|"isError":true' "$HOME/matches"; then exit 1; fi
for term in '排除資料夾' 'exclude directories' 'フォルダを除外' '폴더 제외'; do
  "$bin" --find-tools "$term" --limit 1 --json |grep -q 'host_filtered_search'
done
echo '略過目錄、具空白與中文名稱、同名檔案、儲存條件及 MCP 搜尋通過'

# 萬用字元只篩選各層的項目名稱，無須符合上層目錄名稱。
mkdir -p "$root/archive"
for file in '季報 甲.PDF' '季報 舊.pdf' '季報 12.pdf' 'archive/notes[1].TXT' 'notes1.txt'; do
  printf 'intro\nglob-marker\n' > "$root/$file"
done
pattern='kind:file glob:"季報 ?.pdf" glob:notes[1].* -glob:"* 舊.*"'
printf '%s\n' "$root/季報 甲.PDF" "$root/archive/notes[1].TXT" | sort >"$HOME/expected"
"$bin" --files search-filtered "$root" "$pattern" >"$HOME/actual"
sort "$HOME/actual" >"$HOME/out"
cmp "$HOME/out" "$HOME/expected"
"$bin" --files saved-search-add 萬用字元 criteria "$root" "$pattern" visible >/dev/null
"$bin" --files saved-search-run 萬用字元 |sort >"$HOME/out"
cmp "$HOME/out" "$HOME/expected"
"$bin" --files --ui search-filtered "$root" 'glob:"未結束' |grep -q search_criteria
"$bin" --mcp --allow host_filtered_search,host_filtered_text_search >"$HOME/reply" <<EOF
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"host_filtered_search","arguments":{"path":"$root","query":"glob:季報*PDF -glob:*舊* -glob:*12*"}}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"host_filtered_text_search","arguments":{"path":"$root","query":"glob-marker","mode":"literal","filter":"glob:季報*PDF -glob:*舊* -glob:*12*"}}}
EOF
test "$(grep -c '季報 甲.PDF' "$HOME/reply")" = 2
grep -q '"line":2' "$HOME/reply"
if grep -Eq '季報 舊|季報 12|glob-marker|"isError":true' "$HOME/reply"; then exit 1; fi
for term in '萬用字元搜尋' 'filename wildcard' 'ワイルドカード検索' '와일드카드 검색'; do
  "$bin" --find-tools "$term" --limit 1 --json |grep -q 'host_filtered_search'
done
echo '萬用字元、儲存查詢、檔名與內容搜尋、四語工具探索通過'

# 子樹篩選依名稱比對各層資料夾，離開已選子樹後應恢復父層狀態。
mkdir -p "$root/A/SRC/sub" "$root/A/src-old" "$root/B/測試 資料" "$root/A/SRC/excluded" "$root/excluded/src"
for file in "A/SRC/sub/one.log" "A/src-old/out.log" "B/測試 資料/two.log" "A/SRC/excluded/out.log" "excluded/src/out.log" "out.log"; do
  printf 'header\nsubtree-marker\n' > "$root/$file"
done
tree='dir:src dir:"測試 資料" -dir:excluded ext:log'
printf '%s\n' "$root/A/SRC/sub/one.log" "$root/B/測試 資料/two.log" |sort > "$HOME/expected"
"$bin" --files search-filtered "$root" "$tree" |sort > "$HOME/out"
cmp "$HOME/expected" "$HOME/out"
"$bin" --files saved-search-add 子樹 criteria "$root" "$tree" visible >/dev/null
"$bin" --files saved-search-run 子樹 |sort > "$HOME/out"
cmp "$HOME/expected" "$HOME/out"
"$bin" --files search-filtered "$root" "$tree depth:3" > "$HOME/out"
test "$(cat "$HOME/out")" = "$root/B/測試 資料/two.log"
"$bin" --mcp --allow host_filtered_search,host_filtered_text_search >"$HOME/reply" <<EOF
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"host_filtered_search","arguments":{"path":"$root","query":"dir:src dir:\\"測試 資料\\" -dir:excluded ext:log"}}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"host_filtered_text_search","arguments":{"path":"$root","query":"subtree-marker","mode":"literal","filter":"dir:src dir:\\"測試 資料\\" -dir:excluded ext:log"}}}
EOF
test "$(grep -c 'one.log' "$HOME/reply")" = 2
test "$(grep -c 'two.log' "$HOME/reply")" = 2
grep -q '"line":2' "$HOME/reply"
if grep -Eq 'out.log|subtree-marker|"isError":true' "$HOME/reply"; then exit 1; fi
for term in '指定子資料夾搜尋' 'search inside named folders' '指定フォルダー内検索' '지정 폴더 안에서 검색'; do
  "$bin" --find-tools "$term" --limit 1 --json |grep -q 'host_filtered_search'
done
"$bin" --find-tools '指定子資料夾搜尋文字' --limit 1 --json |grep -q 'host_filtered_text_search'
echo '子樹限制、搜尋深度、儲存條件、四語工具探索和 MCP 內容及檔名搜尋通過'
# 先檢查屬性，最後才讀內容，避免讀取動作改寫存取時間。
dates="$HOME/date-test"
mkdir "$dates"
printf 'needle\n' > "$dates/old.txt"
printf 'needle\n' > "$dates/new.txt"
touch -a -t 200101011200 "$dates/old.txt"
touch -a -t 202001011200 "$dates/new.txt"
touch -m -t 202101011200 "$dates/"*.txt
query='kind:file accessed:<2010-01-01 modified:>=2020-01-01'
test "$("$bin" --files search-filtered "$dates" "$query")" = "$dates/old.txt"
"$bin" --mcp --allow host_filtered_search,host_filtered_text_search > "$HOME/dates-reply" <<EOF
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"host_filtered_search","arguments":{"path":"$dates","query":"$query"}}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"host_filtered_text_search","arguments":{"path":"$dates","query":"needle","mode":"literal","filter":"$query"}}}
EOF
test "$(grep -c '/old.txt' "$HOME/dates-reply")" = 2
if grep -Eq 'new.txt|"isError":true' "$HOME/dates-reply"; then exit 1; fi
for term in '依存取日期找檔案' 'search files by access date' 'アクセス日時で検索' '접근 시간으로 검색'; do
  "$bin" --find-tools "$term" --limit 1 --json | grep -q 'host_filtered_search'
done
echo '存取日期、修改日期、四語探索和 MCP 篩選通過'
