# Agent 流程工作台

在應用程式庫的「開發」開啟「Agent 流程工作台」。先試跑內建範例，再把範本和每次要處理的資料分開保存。桌面、命令列與本機 Agent 使用同一套計算和驗證規則。

## 試跑與修改

要比較不同模型，可將[模型評比流程](../decision-matrix/model-flow.json)貼入範本欄，按「預檢流程」或「執行流程」。範例先整理無表頭 CSV，再按品質、延遲和記憶體用量評比。這三筆是示範數據，請以相同測試條件下的實測值替換 `inputs` 內的「測試資料」。詳見[評分與必要條件](../decision-matrix/README.md)。

初次開啟已載入表格版本比對。按「執行流程」或 Ctrl / ⌘ + Enter，即可查看四個統計值。展開步驟的「來源」可核對參數與相依關係。畫面從第 1 步開始，JSON 的步驟索引從 0 起算。

按「預檢流程」可保留範本原文，先核對工具權限、共用輸入和步驟間的引用。預檢報告列出含續頁的呼叫上限，以及須等前一步完成才能檢查的參數數量。按「複製報告」可取得完整的預檢 JSON。此時尚未執行工具，實際輸出仍待執行時確認。

若範本內已設定 `"plan_only":true`，主按鈕和快捷鍵都只做預檢。要執行請移除此欄位或改為 `false`。可透過 [CLI 與 MCP 預檢入口](../../docs/mcp-preflight.md#只檢查流程) 檢查相同的流程。

| 範例 | 換成自己的資料 | 原範例結果 |
| --- | --- | --- |
| 表格版本比對 | 貼上兩份含欄名的 CSV。先去除儲存格前後空白，再按「品號」比對 | 新增、刪除、修改、未變動各 1 筆 |
| 跨時區行程表 · CSV | 貼上行程、含時差的時間與目的地時區 | 台北晨會在當地 09:30，東京接機在當地隔日 00:30 |
| 試算表調價 · TSV | 從試算表複製編號、原價、調整率三欄，包含表頭 | 編號 001 的原價為 1200，調整率為 -10，結果為 1080.00 |
| 批次報價 | 填一次稅率，再為每件商品填寫品名、原價和調整率。品名不得重複 | 四筆報價。鍵盤原價 1200，九折後 1080.00，含稅 1134.00 |
| 跨頁盤點 | 貼上含「品號」與「件數」的 CSV，依品號比對，每頁讀兩筆異動 | 兩頁共四筆異動。新增、刪除各 1 筆，修改 2 筆，未變動 1 筆 |
| 雙表對帳 | 貼上兩份無標題列的單號與金額，使用同一幣別與正負方向 | 待核對 3 筆，淨差額 0.00，差額絕對值合計 20.00 |
| 首筆差異追查 | 先核對兩表，只有待核對單號才查明細。把兩份內容改成相同可試看略過結果 | 單號 B 有兩筆未配對明細，分別為 -20.00 與 -10.00 |
| 模型用量 | 編輯輸入 JSON 的 records 陣列 | 輸入 140、輸出 13，合計 153 個 token |
| 計算與字數 | 在「算式」填寫算式 | 137 × 2 得到 274，共 3 個字元 |

從「範例」選單選擇後按「載入範例」。修改過的草稿會停用載入按鈕，請先複製要保留的內容。按「清除」會移除範本、資料和結果。關閉視窗前請自行保存需要的內容。

- 「流程範本」填入含 `calls` 的物件，不含 `inputs`。每步指定工具及參數。
- 「輸入 JSON」只填本次資料物件。若有 1 至 16 個文字欄位、欄名非空白、值不含回車且鍵名不重複，可切換「填寫資料」。批次陣列也支援下方的逐筆表單。數字和巢狀物件請直接編輯 JSON。
- 「複製範本」略過本次輸入，仍會保留寫在範本內的固定值。分享前請檢查內容。「複製請求」包含資料，可直接交給 CLI。「複製結果」只包含選定的輸出。
- 視窗的工具請求和剪貼簿需要已解鎖的前景視窗。單次剪貼簿上限 16 KiB，視窗 JSON-RPC 訊息上限 256 KiB。較大的輸出可選取部分文字或改用 CLI。

## 直接使用試算表

1. 選「試算表調價 · TSV」並按「載入範例」。在試算表複製含標題列的三欄資料，貼到「商品表」。第一列的欄名要與範例相同，欄位順序可調整。調整率只填數字。
2. 按「預檢流程」核對資料筆數、呼叫上限與欄位，再按「執行流程」。成功且結果可完整顯示為表格時，按「複製表格」可取得以定位字元分隔的文字。以公式符號起頭的欄名與文字會加上單引號。要保留編號前導零，請先將目的欄設為文字。若需要精確的資料型別，請用「複製結果」取回 JSON。
3. 需要逐筆檢查時，可勾選「單筆出錯時繼續」。修正表格後請重新核對失敗筆次，再勾選只重跑這些筆次。重新貼上可能改變順序，工作台會取消原來的勾選。列號從表頭下方的第一筆開始計算，引號內的換行仍屬於同一筆。

「跨時區行程表 · CSV」使用逗號分欄。時間要包含時差或 `Z`。例如 `2026-03-29T01:30:00Z` 在倫敦是夏令時間 02:30。可用 IANA 時區名稱或系統支援的城市名稱。這個流程只換算時刻，不會寫入日曆或寄送邀請。

開發者還可使用[日誌時間範本](examples/log-times.json)和[混合格式日誌](examples/log-times.csv)。每筆可分別填寫 Unix 秒、毫秒、微秒、奈秒或 RFC 3339，輸出統一為 UTC 與 ISO 週日期。範例中的 `1711929600123456789` 會轉為 `2024-04-01T00:00:00.123456789Z`。在工作台使用時，先把範本貼到「流程範本」，在「輸入 JSON」填入 `{"紀錄":""}`，再切換到「填寫資料」貼上 CSV。

專案也包含[行程範本](examples/itinerary.json)、[行程資料](examples/itinerary.csv)、[調價範本](examples/prices.json)及[商品資料](examples/prices.tsv)。在專案根目錄可直接試跑。

```sh
folder=apps/flow-studio/examples
agenticos --local-tool --plan-flow --template "$folder/itinerary.json" --table --allow timestamp_zoned < "$folder/itinerary.csv"
agenticos --local-tool --calculate-flow --template "$folder/itinerary.json" --table --allow timestamp_zoned < "$folder/itinerary.csv"
agenticos --local-tool --calculate-flow --template "$folder/prices.json" --table --allow percentage_calc < "$folder/prices.tsv"
agenticos --local-tool --calculate-flow --template "$folder/log-times.json" --table --allow timestamp_convert < "$folder/log-times.csv"
```

要在兩種格式間切換，請在流程範本將 `batch.format` 設為 `csv` 或 `tsv`，再貼入對應格式的資料。進階用法及權限設定請見[表格批次與 MCP](../../docs/mcp-preflight.md#使用含表頭的-csv-與-tsv)。

## 依條件執行步驟

在「首筆差異追查」按「執行流程」。第一步按單號核對整份帳本和對帳單，第二步只在待核對數量大於零時查第一個單號。表格的「—」表示該側沒有配對的列，複製出的 JSON 保留 `null`。若兩表相同，第二步顯示「條件不符，已略過」，明細為空陣列。此範例不會一次查完所有待核對單號。

在「流程範本」為任一步加上 `when`。以下流程用於選填算式。欄位中有非空白字元才執行計算，否則回傳「未填」。把算式改成空字串即可觀察略過結果。

```json
{
  "inputs": {"算式": "137 * 2"},
  "calls": [
    {"name": "text_stats", "arguments": {"text": {"from": "inputs", "pointer": "/算式"}}},
    {
      "name": "calculate",
      "when": {
        "from": 0,
        "expect": [{"pointer": "/non_space", "gt": 0}],
        "otherwise": {"result": "未填"}
      },
      "arguments": {"expression": {"from": "inputs", "pointer": "/算式"}}
    }
  ],
  "outputs": {"字元數": {"from": 0, "pointer": "/characters"}, "答案": {"from": 1, "pointer": "/result"}},
  "profile": true
}
```

將完整 JSON 傳給 `agenticos --local-tool --calculate-flow` 的標準輸入。貼到視窗時，將 `inputs` 的內容放在「輸入 JSON」，其他欄位放在「流程範本」。本機 MCP 透過 `desktop.calculate_flow` 的 `request` 字串使用相同內容。先允許流程工具與這份範本的子工具，再啟動服務。

```sh
agenticos --mcp --allow desktop.calculate_flow,text_stats,calculate
```

- `when.from` 可指向 `"inputs"` 或從 0 起算的先前步驟。批次中 `"inputs"` 代表當筆資料，有設定 `batch.shared` 時也可用 `"shared"` 判斷共用設定。原生對話也不能直接以歷史紀錄當成條件來源。
- `when.expect` 接受 1 至 16 項檢查，合計上限 4 KiB，使用與結果 `expect` 相同的 JSON Pointer、數字比較、相等、存在、長度、型別、包含、規格和逐項檢查。全部成立才求值。缺欄時可用 `exists:false` 明確匹配。超出檢查容量會停止流程。
- 未成立時略過工具、轉換、結果檢查與續頁。該步使用 `otherwise` 的 JSON 常值，省略時為 `null`。常值最多 4 KiB，不再展開引用。後續引用、命名輸出及最終規格仍照常核對。若輸出要選 `/result`，請為替代值也提供該欄。
- 預檢確認所有分支的工具權限、參數欄名和引用方向。需等先前輸出才能判斷的參數留到執行時檢查。呼叫上限包含所有分支和預留頁數。計畫只列條件來源與檢查數，不帶出條件值或替代值。
- 成功時 `completed` 計入已判斷並略過的步驟，`skipped` 列出略過的索引，沒有略過時省略。批次的 `skipped` 位於各成功列。開啟 `profile` 時，略過的呼叫數為 0，仍會記錄判斷與選取輸出所用的時間和替代值大小。

## 一次計算多筆報價

載入「批次報價」，按「新增一筆」或該筆旁的「移除」調整商品數量。調整率填 `-10` 代表九折。每筆先調整原價，再依「共用設定」的稅率計稅，每步保留兩位小數。範例預設 5%。把稅率改為 `8` 再執行，鍵盤的含稅金額就會從 1134.00 變成 1166.40，集線器則從 934.50 變成 961.20。「預檢流程」會先找出重複品名或缺欄的商品。若第 3 筆出錯，可直接修正該筆再執行。

範本以 `batch.pointer` 指向 `/商品` 陣列，用 `batch.shared` 指向獨立的 `/設定` 物件。第二步的 `bindings` 分別從上一步讀取折後金額、從 `"shared"` 讀取 `/稅率（%）`。預檢會先依 `batch.shared_schema` 驗證一次共用設定。若缺少稅率，請先修正「共用設定」。這類錯誤適用整批，因此不會指定某筆商品。詳見[批次共用設定](../../docs/mcp-preflight.md#批次共用設定)。

逐筆表單支援一個頂層陣列及選用的頂層共用物件。每筆和共用設定各可有 1 至 16 個單行文字欄位，各筆欄名須一致。若有其他頂層欄位、重複鍵、數字或更深的巢狀結構，請編輯「輸入 JSON」。保留至少一筆可讓表單沿用原欄名。每批含續頁最多呼叫 16 次，報價範本每筆兩步，因此最多可填 8 筆。

批次結果依輸入順序排列。若輸出適合表格，按「查看 JSON」可切回原文。「複製結果」會保留索引、識別碼及各筆輸出。預設任一筆失敗就停止，不交付部分報價。

若要讓其他商品繼續計價，勾選「單筆出錯時繼續」。執行後可核對成功與失敗筆數。支援表單編輯的資料可以按錯誤列旁的「修正」，回到該筆第一欄。修正後可只重跑失敗列。範本若已有 `continue_on_error`，請直接在「流程範本」修改該值。Mac App 可在「本機工具」的「多步計算」套用批次範例，開啟「單筆出錯時繼續」。

複製逐筆結果會包含成功列的識別碼和報價，失敗列只列出索引、錯誤代碼及選用的階段資訊。複製完整請求仍包含全部輸入。若整批預檢失敗或超出用量限制，不交付部分報價。詳見[批次流程的 CLI 與 MCP 用法](../../docs/mcp-preflight.md#逐筆套用同一份流程)。

## 只列失敗

核對試算表、行程或開發日誌時，可以勾選「只列失敗」。每筆完成運算和輸出檢查後，工作台只保留成功筆數、執行步驟等統計。要看到所有錯誤，請一起勾選「單筆出錯時繼續」。只勾「只列失敗」仍會在第一筆錯誤時停止。

例如載入「試算表調價 · TSV」，將第二筆原價改成「待確認」，勾選兩個選項並執行。成功兩筆、失敗一筆，清單只顯示第 2 筆。按「複製失敗清單」取得失敗列的 JSON。更正後重新核對列號，再勾選重跑。全部通過時清單為空陣列。若要匯出所有調價結果，請關閉「只列失敗」、取消選列後再跑整批。

「複製範本」會保留這兩個選項。範本明訂 `failures_only` 或 `continue_on_error` 時，請在範本內調整該選項。「複製請求」仍包含完整輸入，請勿當成失敗清單分享。詳見[本機流程的輸出與限制](../../docs/mcp-preflight.md#只列失敗)。

## 修正後只重跑失敗列

1. 載入「批次報價」，勾選「單筆出錯時繼續」。把第三筆的原價改成 `x`，按「執行流程」。
2. 在結果表中按「修正」，將第三筆的原價改成 `100`。勾選「只重跑第 3 筆」，按「預檢 1 筆」。上限由八次呼叫降為兩次。
3. 按「執行 1 筆」。第三筆套用折扣後為 85.00，含稅為 89.25。結果保留原始索引 `2`，只顯示本次重跑的資料。取消勾選後即可重跑整批。

修改共用設定或其他列、新增或移除資料、直接改寫「輸入 JSON」或「流程範本」，都會清除介面記住的失敗列。範本若已指定 `row_indices`，請直接修改範本的索引。介面勾選的範圍只會寫入「複製請求」，「複製範本」仍可重用於完整資料。複製請求時，未選取的輸入也會包含在內。

Mac App 的「本機工具」中，開啟「多步計算」的批次表單，取得逐筆錯誤報告後按「選取失敗列並返回預檢」，再修正輸入。索引欄從 0 起算，清空後會處理整批。按原順序保留資料，若有增刪或排序請重新確認索引。詳見[選列預檢與本機 MCP](../../docs/mcp-preflight.md#只重跑指定列)。

## 一次取得全表統計與分頁明細

「跨頁盤點」將每頁的 `/summary` 存為 `collect.metadata` 中的「統計」，每頁都要相同。輸出引用 `/metadata/統計/changed` 等欄位，無須重新執行一次表格比對或逐頁加總。畫面上方顯示實際呼叫次數，統計卡片下方保留可複製的完整 JSON，包含所有異動品號與種類。

若資料較多，在「流程範本」中將 `limit` 從 2 調高，表格比對每頁最多 100 筆。流程仍受頁數和位元組上限約束。若共用欄位缺漏、各頁值不同或頁數不足，工作台會指出停止位置，不會交付部分明細。詳細規則見[本機流程分頁說明](../../docs/mcp-preflight.md#保留各頁共用欄位)。

## 在命令列重用範本

將下面的物件以 UTF-8 存成 `flow.json`。第一步讀取輸入物件的「算式」，第二步取用第一步結果的 `/result`。

```json
{
  "input_schema": {
    "type": "object",
    "required": ["算式"],
    "properties": {"算式": {"type": "string", "minLength": 1}},
    "additionalProperties": false
  },
  "calls": [
    {"name": "calculate", "arguments": {"expression": {"from": "inputs", "pointer": "/算式"}}},
    {"name": "text_stats", "arguments": {"text": {"from": 0, "pointer": "/result"}}}
  ],
  "outputs": {
    "答案": {"from": 0, "pointer": "/result"},
    "字元數": {"from": 1, "pointer": "/characters"}
  },
  "profile": true
}
```

以下兩次使用同一份範本。標準輸入只能提供資料，無法覆寫步驟或權限。

```sh
printf '%s\n' '{"算式":"137*2"}' | agenticos --local-tool --calculate-flow --template flow.json --allow calculate,text_stats
printf '%s\n' '{"算式":"42/2"}' | agenticos --local-tool --calculate-flow --template flow.json --allow calculate,text_stats
```

兩次的 `result` 分別為 `{"答案":"274","字元數":3}` 和 `{"答案":"21","字元數":2}`。若已用「複製請求」取得完整 JSON，將它存成 `request.json` 後直接執行下面的命令。

```sh
agenticos --local-tool --calculate-flow --allow calculate,text_stats < request.json
```

## 本機 Agent 與 MCP

使用 stdio 啟動服務。下例只開放流程入口和計算範例所需的子工具。

```sh
agenticos --mcp --allow desktop.calculate_flow,calculate,text_stats
```

標準 MCP 用戶端可透過 `tools/call` 呼叫 `desktop.calculate_flow`，將完整流程物件序列化一次放進 `arguments.request`。使用 `--defer-tools` 時，透過 `agenticos.call` 傳入同一組名稱和參數。支援擴充的用戶端可用 `agenticos/calculateFlow`，其 `params` 直接接受完整物件。只有 CLI 的 `--template` 能讀取指定的範本檔，MCP 需要傳入內容。

`from` 可選 `"inputs"`、已宣告的批次來源 `"shared"` 或較早步驟的索引，`pointer` 使用 JSON Pointer。空指標選取整份來源。字串、數字及布林值可直接作文字參數，物件、陣列與 null 請加 `"format":"json"`。在 JSON 參數內用 `bindings` 填入既有的 null 位置，可保留原型別。輸出只能取自步驟結果，省略 `outputs` 就取最後一步。詳見[流程引用、投影與分頁](../../docs/mcp-preflight.md#串接本機純計算)。

### Codex 與 LocalAI

以下設定供[逐筆回報範例](../../docs/mcp-preflight.md#單筆出錯時繼續)使用。請將命令換成執行環境中 AgenticOS 的絕對路徑。若使用 Mac App，可指定 App 內的 `Contents/MacOS/AgenticOS`。服務只允許多步計算和算式工具。若只要執行「批次報價」，兩種設定都可將 `--allow` 的值換成 `desktop.calculate_flow,percentage_calc`。共用設定寫在 AgenticOS 的流程請求內，計算本身不需要模型。

[Codex 的 MCP 設定](https://developers.openai.com/codex/mcp/)可在 `config.toml` 限制用戶端只列出流程入口。流程內的子工具仍須由服務授權。

```toml
[mcp_servers.agenticos_flow]
command = "/opt/agenticos/agenticos"
args = ["--mcp", "--allow", "desktop.calculate_flow,calculate"]
enabled_tools = ["desktop.calculate_flow"]
```

在 [LocalAI 模型的 MCP 設定](https://localai.io/docs/features/mcp/)中，將相同命令和參數放入 `mcp.stdio`。若已有其他伺服器，請把項目加入現有的 `mcpServers`。

```yaml
mcp:
  stdio: |
    {
      "mcpServers": {
        "agenticos_flow": {
          "command": "/opt/agenticos/agenticos",
          "args": ["--mcp", "--allow", "desktop.calculate_flow,calculate"]
        }
      }
    }
```

收到 `batch_rows_failed` 後，依失敗列的 `index` 核對原始資料。需要保留成功結果時，請使用預設輸出模式。只有將錯誤列修正後，才適合重新提交。

## 限制與診斷

- 僅可使用本次連線允許的純計算工具。全部步驟先檢查權限，禁止巢狀流程、桌面派送和檔案操作。含續頁共 1 至 16 次計算。
- CLI 分開讀取的範本檔和輸入各限 64 KiB。完整流程的 `inputs` 以緊湊 JSON 計算，上限 64 KiB。禁止重複鍵。超過數值精度的識別碼請用字串。每步結果最多 64 KiB，流程累計最多 256 KiB。
- `input_schema` 和 `output_schema` 可分別核對輸入與最終輸出。輸入不符時會在第一步前回報 `input_schema_mismatch`。失敗時查閱 `error` 和從 0 起算的 `failed_index`，逐筆模式則查閱各失敗列。
- 內建範例開啟 `"profile":true`。成功時 `profile` 依步驟列出耗時 `elapsed_us` 和實際呼叫次數 `calls`，包含續頁。計時從開始解析該步來源到擷取指定欄位為止，排除整體預檢、最終規格檢查與視窗傳輸。各步結果的緊湊 JSON 位元組數記在 `result_bytes`。自訂流程省略 `profile` 即不計時。

## 設定流程時限

在「流程時限（毫秒）」輸入 1 至 600000 的整數，例如 5000 代表整批共用 5 秒。留空會沿用原有工具限制。單按「預檢流程」只檢查設定。按「執行流程」後，整批預檢、選中的資料與續頁共用同一個時限。正在計算的工具會先完成當次呼叫，實際等待時間可能略長。

「複製範本」與「複製請求」都會保留設定。若範本已有 `timeout_ms`，請直接在範本修改。調整時限會清除舊結果，保留已勾選的重跑範圍。Mac App 的「本機工具」也能在「多步計算」設定相同時限。

逾時會停止整批，畫面顯示停止的筆次、步驟及適用時的頁碼。即使勾選單筆出錯時繼續，也不會交付這次的部分結果。可增加時限或分批重試。詳見 [CLI 與 MCP 的時限和錯誤報告](../../docs/mcp-preflight.md#限制整個流程的執行時間)。

## 查出流程停在哪裡

工作台在執行和「複製請求」時預設加入 `"failure_context":true`。若範本明確指定 `false`，會沿用原本的精簡錯誤報告。「複製範本」保留原文。CLI、本機 MCP 工具 `desktop.calculate_flow` 和 `agenticos/calculateFlow` 須在流程物件內主動開啟此選項。

預設遇錯即停時，若流程回傳 `ok: false` 且已開啟診斷，`stopped.completed` 表示完整通過的步驟數，`stopped.stage` 說明失敗階段。分頁期間另附從 1 起算的 `stopped.page`。例如第二步收集到第 2 頁仍有下一頁、但已達頁數上限時，報告如下。

```json
{"ok":false,"dispatched":false,"failed_index":1,"error":"page_limit","stopped":{"stage":"collect","completed":1,"page":2}}
```

| 階段 | 如何處理 |
| --- | --- |
| `preflight` | 核對工具名稱、權限、引用方向及頁數上限。即使錯誤在後段，也還沒執行任何步驟。 |
| `input_schema` | 核對本次輸入的型別與必填欄位。 |
| `condition` | 檢查 `when` 指向的資料與檢查容量。遇到 `condition_limit` 時請簡化規格或縮小陣列。 |
| `resolve` | 展開出錯步驟的「來源」，檢查 JSON Pointer 與參數格式。 |
| `call` | 檢查工具參數、條件、結果大小與適用的頁碼。 |
| `collect` | 檢查分頁欄位、收集範圍與頁數上限。 |
| `select` | 確認指定的輸出欄位存在，且未超過總大小限制。 |
| `output_schema` | 所有步驟均已完成，請核對最終輸出規格。 |

輸入與最終規格檢查屬於整體流程。這兩種情況下 `failed_index` 沿用首步或末步索引，工作台不會將該步標記為失敗。失敗時不提供中間結果、輸出大小或計時資料。格式錯誤等導致請求直接被拒絕時，可能只有請求錯誤訊息。

## 按代號彙總

選擇「按代號彙總」並載入範例。第一步以 `table_mask` 將客戶換成代號，保留金額，移除電話與其他未指定欄位。第二步以 `table_query` 依代號加總。小安的 280 和 120 合為 400，小晴的合計為 450。輸出列出代號、筆數與金額。相同名稱會合併，實際彙總請改用可區分客戶的唯一編號。

「複製結果」只複製指定的輸出，「複製請求」仍包含訂單原文。若要先整理名單再交給 Agent，請使用[欄位遮蔽](../table-mask/README.md)。「查看 JSON」可檢查完整陣列，詳細語法見[讀取字串中的 JSON](../../docs/mcp-preflight.md#讀取字串中的-json)。
