# 測試報告

在「應用程式庫」的開發工具中開啟「測試報告」 `development.junit-report`，或在 Mac App 的「本機工具」選取同名表單。將 JUnit XML 貼入本次報告，按「分析報告」或 Command／Ctrl + Enter。若有前一次的 XML，可貼入基準欄比較。這個工具只分析既有結果，不會執行測試程式。

範例中 checkout 從通過變成失敗，cart 修復，search 多花 240 毫秒。點選「新失敗」可以篩出 checkout。點案例名稱會選取本次 XML 對應的 testcase，若本次缺少該案例，則選取基準 XML。對調會交換兩份資料。可搜尋套件、類別或名稱，並將目前這一頁複製為 JSON。

## 終端機與持續整合

```sh
agenticos --junit-report --current results.xml
agenticos --junit-report --baseline before.xml --current after.xml --fail-on regression
agenticos --junit-report --baseline before.xml --current after.xml --filter slower --slow-ms 250
agenticos --junit-report --current - --query Store --limit 10 < results.xml
```

Mac 也可直接執行 App 內的 `Contents/MacOS/AgenticOS --junit-report`，參數相同。檔案模式每份可讀 8 MiB，可將其中一個檔名換成 `-` 從標準輸入讀取。JSON 模式的參數與 MCP 一致，命令後接 JSON 字串或以 `-` 讀取 JSON。

| 退出條件 | 觸發情況 |
| --- | --- |
| `--fail-on failure` | 本次有任何 failure 或 error，包括新加入的案例 |
| `--fail-on regression` | 基準通過，本次失敗或出錯 |
| `--fail-on missing` | 基準存在，本次找不到相同案例 |
| `--fail-on slower` | 兩次皆通過且有耗時，本次增加至少指定的毫秒數 |

後三項需要基準報告。命中條件仍會先輸出 JSON，再以非零狀態退出。篩選只影響明細，退出條件和摘要一律使用完整資料。XML 或參數無效時會回報錯誤，請勿視為全部通過。

## 本機 MCP 與 Agent

以 `junit_report` 呼叫工具，參數 `request` 是 JSON 字串。以下為 MCP 初始化後的單次請求。

```json
{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"junit_report","arguments":{"request":"{\"current\":\"<testsuite><testcase name='cart'><failure/></testcase></testsuite>\",\"baseline\":\"<testsuite><testcase name='cart'/></testsuite>\"}"}}}
```

使用工作範本 `junit-review`、桌面 Agent 或 `agenticos --local-tool junit_report` 時可傳入同一份 arguments。流程可取用 `/summary/regressed`、`/summary/missing` 和 `/summary/slower` 作為獨立判斷條件。不要累加各頁重複的 summary。

- `current` 必填，`baseline` 選填，兩者都傳 XML 文字。JSON 請求最多 64 KiB。只有 CLI 檔案模式會讀取指定路徑。
- `filter` 可用 all、failed、skipped、regressed、fixed、missing、added 或 slower。`query` 為不分大小寫的子字串。`slow_ms` 預設 100。
- `limit` 為 1 至 30，預設 12。回覆有大小限制，請使用 `next_offset` 續查至 null。行號從 1 起算，`source_bytes` 是原文中 testcase 的 UTF-8 位元組範圍，含起點不含終點，缺少時指向基準。
- `details` 預設關閉。開啟後會提供本次失敗、錯誤或略過的簡短訊息，最多取前 240 個字元並標示截斷。測試名稱與訊息可能含敏感文字。工具不輸出 system-out 與 system-err。

## 判讀原則

接受 testsuite、testsuites 及巢狀 testsuite，不允許 DTD。每份最多 30,000 個案例、250,000 個 XML 節點，套件最多 16 層。每筆的套件名稱、類別與案例名稱合計最多 1,536 個 UTF-8 位元組。統計以 testcase 為準，忽略外層宣告的計數。錯誤優先於失敗，失敗優先於略過。failed 已含 errors。沒有基準時只呈現本次結果。

配對依據為各層 testsuite 的名稱、classname、name 及同名案例在該報告內的出現順序。若重複案例在兩次執行間換序，建議讓測試框架為參數化案例提供不同名稱。缺少可能來自拆分或選擇性執行，不能直接推論刪除。略過或缺少都不算修復。time 按秒讀取，四捨五入到毫秒後比較。沒有耗時的案例不參與速度比較。
