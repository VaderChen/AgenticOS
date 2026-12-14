#!/bin/sh
# 使用隔離的 Linux 桌面帳號，確認本機 MCP 讀回含絕對參照的公式。
set -eu
dir=$(mktemp -d)
file="$dir/source.xlsx"
trap 'rm -f "$file"; rmdir "$dir"' EXIT
saved=$(/agenticos --spreadsheet save - "$file" --stdin <<'JSON'
{"sheet_ops":[{"op":"add","name":"銷售"}],"edits":[{"sheet":1,"row":1,"column":2,"input":"5"},{"sheet":1,"row":2,"column":2,"input":"7"}]}
JSON
)
revision=$(printf '%s' "$saved" | sed -n 's/.*"revision":"\([^"]*\)".*/\1/p')
test -n "$revision"
result=$(/agenticos --mcp --allow spreadsheet_read,spreadsheet_update <<EOF
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"spreadsheet_read","arguments":{"path":"$file","request":"{\\"summary_range\\":{\\"sheet\\":1,\\"row\\":1,\\"column\\":2,\\"bottom\\":2,\\"right\\":2}}"}}}
{"jsonrpc":"2.0","method":"tools/call","id":6,"params":{"name":"spreadsheet_read","arguments":{"path":"$file","request":"{\\"revision\\": \\"$revision\\", \\"sheet\\": 1, \\"paste\\": {\\"sheet\\": 1, \\"row\\": 1, \\"column\\": 2, \\"skip_blanks\\": true, \\"tsv\\": \\"\\\\n17\\"}}"}}}
{"jsonrpc":"2.0","method":"tools/call","id":3,"params":{"name":"spreadsheet_read","arguments":{"path":"$file","request":"{\\"revision\\":\\"$revision\\",\\"sheet\\":1,\\"fill\\":{\\"sheet\\":1,\\"row\\":1,\\"column\\":2,\\"bottom\\":4,\\"right\\":2,\\"direction\\":\\"down\\",\\"series\\":true}}"}}}
{"jsonrpc":"2.0","method":"tools/call","id":4,"params":{"name":"spreadsheet_update","arguments":{"path":"$file","request":"{\\"revision\\":\\"$revision\\",\\"sheet\\":1,\\"fill\\":{\\"sheet\\":1,\\"row\\":1,\\"column\\":2,\\"bottom\\":4,\\"right\\":2,\\"direction\\":\\"down\\",\\"series\\":true}}"}}}
{"jsonrpc":"2.0","method":"tools/call","id":5,"params":{"name":"spreadsheet_update","arguments":{"path":"$file","request":"{\\"revision\\":\\"$revision\\",\\"sheet\\":1,\\"fill\\":{\\"sheet\\":1,\\"row\\":1,\\"column\\":2,\\"bottom\\":5,\\"right\\":2,\\"direction\\":\\"down\\",\\"series\\":true}}"}}}
EOF
)
reply=$(printf '%s\n' "$result" | grep -F '"id":2,')
for term in '"positive":{"count":2,"sum":12' '"negative":{"count":0,"sum":0' '"positive_sum":"=SUMIF(' '"negative_count":"=COUNTIF(' '"blanks":0'  "=COUNTBLANK('銷售'!\$B\$1:\$B\$2)" '"sum":12' '"p95":6.9' "=PERCENTILE.INC('銷售'!\$B\$1:\$B\$2,0.95)" '"variance":' "=VAR.P('銷售'!\$B\$1:\$B\$2)" "=VAR.S('銷售'!\$B\$1:\$B\$2)" "=SUM('銷售'!\$B\$1:\$B\$2)" "=QUARTILE.INC('銷售'!\$B\$1:\$B\$2,3)"; do
  printf '%s\n' "$reply" | grep -Fq "$term" || { printf '%s\n' "$reply"; exit 1; }
done
echo '本機 MCP 跨表統計與收支公式通過'
if [ "${OFFICE_TEST_SIGNS:-}" = 1 ]; then exit 0; fi

series=$(printf '%s\n' "$result" | grep -F '"id":3,')
for term in '"filled":' '"after":"9"' '"after":"11"'; do
  printf '%s\n' "$series" | grep -Fq "$term" || { printf '%.360s\n' "$series"; printf '等差數列缺少 %s\n' "$term"; exit 1; }
done
echo '本機 MCP 試算表等差數列預覽通過'

printf '%s\n' "$result" | grep -F '"id":4,' | grep -Fq '"saved":true'
printf '%s\n' "$result" | grep -F '"id":5,' | grep -Fq '"isError":true'
summary=$(/agenticos --spreadsheet read "$file" --stdin <<'JSON'
{"summary_range":{"sheet":1,"row":1,"column":2,"bottom":5,"right":2}}
JSON
)
printf '%s\n' "$summary" | grep -Fq '"sum":32'
echo '本機 MCP 寫回、拒絕過期版本與 CLI 交叉讀取通過'

for term in '計算空白格' 'COUNTBLANK' 'Excel count blank cells' 'Excel 空白セルの数' 'Excel 빈 셀 개수'; do
  /agenticos --find-tools "$term" --limit 1 --json |grep -q spreadsheet_read
done
echo '四語空白格統計工具探索通過'

for term in '試算表百分位數' 'Excel percentile' 'Excel パーセンタイル' 'Excel 백분위수'; do
  /agenticos --find-tools "$term" --limit 1 --json |grep -q spreadsheet_read
done
echo '四語百分位數工具探索通過'

preview=$(printf '%s\n' "$result" | grep -F '"id":6,')
for token in '"pasted":' '"after":"17"' '"before":"7"'; do
  printf '%s\n' "$preview" | grep -Fq "$token" || { printf '%.400s\n' "$preview"; exit 1; }
done
if printf '%s\n' "$preview" | grep -Fq '"before":"5"'; then exit 1; fi
echo '本機 MCP 略過空白並保留既有儲存格通過'
for term in '試算表略過空白貼上' 'Excel paste skip blanks' 'Excel 空白セルを無視' 'Excel 빈 셀 건너뛰기'; do
  /agenticos --find-tools "$term" --limit 1 --json |grep -q spreadsheet_update
done
echo '四語略過空白貼上工具探索通過'
