# 活動分組

適用於工作坊、內訓、讀書會或社團活動。在 AgenticOS 應用程式庫安裝「活動分組」，或在 Mac App「本機工具」選取同名表單。桌面、命令列和 Agent 使用同一套本機計算。名單只存在於操作中的視窗，關閉前請另存名單。

## 用名單分組

1. 修改範例或按「＋ 新增」。也可展開「貼上試算表或名單 JSON」，貼入無標題的資料，按「檢查並取代」。每行依序放姓名、選填的類別與出席狀態，以 Tab 分隔。缺席填 `out`，出席填 `in` 或省略。沒有類別時，出席狀態前仍須保留兩個 Tab。匯入成功後才會替換原名單。
2. 「指定組數」直接填組數。「人數上限」會找出容納全部出席者所需的最少組數。例如 103 人、上限 21 人會分成五組，人數依序為 21、21、21、20、20。
3. 以部門、專長或年級作為類別。「分散同類成員」會使同一類別在各組的人數最多差一人，空白也視為一類。取消勾選時會忽略類別。兩種方式都讓各組總人數最多差一人。
4. 按「開始分組」。洗牌編號填 0 時，按類別首次出現順序及類別內的名單順序輪流分派，換類別時接續上一組。若關閉分散並填 0，則完全依名單順序輪派。「重新洗牌」會換一個編號再分組。同一版計算器可用原名單、原設定及原編號重現結果。成員很少時，不同編號也可能得到相同分組。
5. 取消勾選一人可立即重新分組，缺席者會獨立列在最後。同名的人以行號區分。搜尋姓名或類別會保留符合條件的整組，可按組內「複製」只分享該組。
6. 上方「複製分組」及「匯出 TSV」一律包含完整名單與缺席者，不受搜尋篩選影響。請先確認分享範圍。含前導零或開頭類似試算表公式的文字會加上單引號。剪貼簿上限為 16 KiB，較長的名單可匯出 TSV。「另存名單」會保留原始文字、出席狀態和設定，下次可貼回 JSON 繼續編輯。

## 命令列與 MCP

~~~sh
agenticos --team-plan - <<'JSON'
{"mode":"teams","size":2,"spread":true,"seed":0,"rows":"小林\t研發\n小安\t設計\n阿杰\t研發\n小美\t設計\n小陳\t\tout"}
JSON
agenticos --find-tools app:office.team-plan
agenticos --mcp --allow team_plan
~~~

第一組是小林和小安，第二組是阿杰和小美。小陳缺席，保留在最後一列。Mac App 的主執行檔也提供 `--team-plan`、`--local-tool` 及 `--mcp`。工具探索的 `--find-tools` 在 OS 命令列使用。

本機 MCP 初始化後，可用下列請求。將 `arguments` 物件送到 `agenticos --local-tool team_plan` 的標準輸入會得到相同結果。工作流程可直接引用 `/teams` 或 `/items/0/name`。本工具可用於一般、按需及桌面 Agent 模式。

~~~json
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"team_plan","arguments":{"request":"{\"size\":2,\"rows\":\"小林\\t研發\\n小安\\t設計\\n阿杰\\t研發\\n小美\\t設計\\n小陳\\t\\tout\"}"}}}
~~~

| 欄位 | 用途 |
| --- | --- |
| `rows` | 必填。最多 256 人，姓名必填，姓名及類別去除首尾空白後各限單行 64 字。跳過空白行。整份 request 上限 64 KiB。 |
| `mode`、`size` | 預設 `teams`，也可選 `capacity`。size 必填，為 1 到 256 的整數。至少一人出席，指定組數不能超過出席人數。 |
| `spread`、`seed` | 預設分散同類成員，編號預設 0。編號上限 4294967295。依類別文字完全相同判定。 |
| `included`、`excluded`、`teams` | 依序為出席人數、缺席人數及實際組數。`smallest` 和 `largest` 表示最小與最大組的人數。 |
| `items` | 先依組號，再依原始行號排序。`team` 和 `row` 從 1 起算。缺席者的 `team` 是 `null`。桌面貼入資料會先移除空白行再編號，命令列及 MCP 依傳入文字的原行號。 |
| `groups`、`limit`、`offset` | 共用報表欄位 `groups` 為名單總列數，組數請讀 `teams`。每頁預設 20 列，最多 50 列，長文字會縮減 `page_size`。保留其餘輸入，以 `next_offset` 續查，直到回傳 `null`。 |

## 驗證

~~~sh
python3 -B tests/team_plan_smoke.py target/debug/agenticos
node tests/team_plan_webview_smoke.cjs target/debug/agenticos
~~~

第二項需要 Playwright、WebKit 及 Chromium。可用 `WEBKIT_BIN` 或 `CHROMIUM_BIN` 指定瀏覽器執行檔。Mac 的原生桌面測試階段為 `team-plan-a`，請使用隔離測試環境。
