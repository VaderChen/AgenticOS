# 測試覆蓋率

在 AgenticOS 應用程式庫開啟「開發工具」中的「測試覆蓋率」 `development.coverage-report`。Mac App 的「本機工具」也提供同名表單。兩邊都使用內建的 `coverage_report` 計算。安裝獨立 .aosapp 時，系統須包含這個工具。

## 從檔案看到程式碼行

1. 將 LCOV 文字貼入「本次報告」。有前一版時可一併貼入「基準報告」。輸入最低行覆蓋率，按「分析報告」或 Command／Ctrl + Enter。若修改輸入，畫面會清除上次計算結果。
2. 先看整體比例和門檻，再選「失去覆蓋」或「新增未覆蓋」。例如內建範例中，本次測到 7 行，共 10 行。點「失去覆蓋」只會列出 `src/cart.ts`。選該檔案會看到第 8 行從執行 3 次變成 0 次。
3. 點行號可定位報告中第一筆對應的 DA 紀錄。若這次缺少該行，會定位到基準報告。同一行可能還有其他測試區段，畫面顯示合計次數。
4. 按「所有檔案」返回檔案清單。「逐行」可跨檔案搜尋。對調報告會重新分析，複製本頁 JSON 則保留全表摘要和這一頁的明細。路徑可能含使用者名稱或內部專案資訊，分享前請先核對。

## 命令列與持續整合

~~~sh
agenticos --coverage-report --current coverage.info --minimum 85 --fail-on below
agenticos --coverage-report --baseline before.info --current after.info --view lines --filter regressed --fail-on regression
agenticos --coverage-report --current - --file src/cart.ts --view lines --filter uncovered < coverage.info
agenticos --coverage-report - <<'JSON'
{"current":"SF:src/cart.ts\nDA:8,0\nDA:9,3\nend_of_record","baseline":"SF:src/cart.ts\nDA:8,3\nDA:9,1\nend_of_record","view":"lines","filter":"regressed"}
JSON
~~~

最後一例會列出 `src/cart.ts` 第 8 行。整體由 100% 降到 50%。Mac App 的 `Contents/MacOS/AgenticOS` 支援同樣的命令。檔案模式每份報告最多 8 MiB，可將其中一份路徑換成 `-` 使用標準輸入。JSON 模式接收參數字串，或用 `-` 從標準輸入讀取。

`--fail-on` 可指定一項退出條件。命中時先輸出完整摘要和當頁明細，再以非零狀態結束。若輸入無效，命令會報錯且不輸出成功報告。搜尋、檔案範圍、篩選和分頁均不會改變摘要或退出判斷。

| 退出條件 | 何時觸發 |
| --- | --- |
| `below` | 本次實際覆蓋率低於最低要求。預設 80%，等於門檻即可通過。比較使用整數行數，畫面百分比四捨五入至小數點後兩位。 |
| `regression` | 任何可比對的行由有執行變成零次，即使整體覆蓋率提高也會觸發。 |
| `new-uncovered` | 本次新增的行有任何一行未執行。 |
| `missing` | 基準中有行在本次資料裡找不到。 |

後三項需要基準報告。不指定退出條件時，成功產生報告就會正常結束。

## 本機 MCP 與 Agent

~~~sh
agenticos --find-tools app:development.coverage-report
agenticos --mcp --allow coverage_report
~~~

MCP 初始化後可送出下列請求。直接使用 `agenticos --local-tool coverage_report` 時，將 `arguments` 物件送到標準輸入。也可使用 `coverage-review` 工作範本，或在本機流程讀取 `/summary/below`、`/summary/regressed` 和 `/summary/new_uncovered`。工具只讀取請求中的文字，不會開啟報告列出的來源檔或執行測試。

~~~json
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"coverage_report","arguments":{"request":"{\"current\":\"SF:src/cart.ts\\nDA:8,0\\nDA:9,3\\nend_of_record\",\"baseline\":\"SF:src/cart.ts\\nDA:8,3\\nDA:9,1\\nend_of_record\",\"view\":\"lines\",\"filter\":\"regressed\"}"}}}
~~~

- `request` 為 JSON 字串，最多 64 KiB。工作範本每個參數另有 32 KiB 上限。`current` 必填，`baseline` 選填。`minimum` 為 0 到 100 的整數。
- `view` 預設 `files`，可改 `lines`。檔案檢視會列出含符合條件行的檔案，欄位仍統計整個檔案。`file` 精確比對來源路徑，`query` 依不分大小寫的子字串篩選。
- `filter` 預設 `all`。`uncovered` 列出本次未執行的行。有基準時可選 `regressed`、`gained`、`new_uncovered`、`changed` 或 `missing`。
- `offset` 從 0 起，`limit` 預設 12，可設 1 到 30。長路徑會縮減當頁筆數，請用 `next_offset` 續查至 null，勿重複累加摘要。`hits` 與 `before_hits` 是十進位字串，缺少紀錄時為 null。`line` 是來源行號，`record_line` 和 `before_record_line` 是報告中的行號，均從 1 起算。

## 比對範圍

依 [LCOV tracefile 格式](https://manpages.debian.org/unstable/lcov/geninfo.1.en.html#TRACEFILE_FORMAT) 的 SF 與 DA 紀錄計算行覆蓋率。多次測試的相同路徑與行號會合併並加總次數，每行只計一次。使用實際覆蓋行數除以總行數，檔案大小不同時也能反映各行的權重。若有 LF 和 LH，就與該區段的 DA 紀錄核對。忽略函式、分支和條件覆蓋資料。每份報告至少一筆且最多 250,000 筆 DA，兩份合計最多 20,000 個不同來源路徑，每條路徑不超過 1,536 個 UTF-8 位元組。

兩份報告依原始路徑與行號比對。若兩側都有行校驗碼且內容不同，歸為 `changed`，不列入失去或恢復覆蓋。缺少校驗碼時只能按位置比對。路徑前綴改變、插入行或搬動程式碼都可能影響結果。缺少行可能來自測試範圍不同，無法據此推論程式碼已刪除。

## 驗證

~~~sh
python3 -B tests/coverage_report_smoke.py target/debug/agenticos
node tests/coverage_report_webview_smoke.cjs target/debug/agenticos
~~~

第一項在安裝 Xcode 的 Mac 會另外以 Clang 和 llvm-cov 產生兩份實測報告。第二項需要 Playwright Core、WebKit 及 Chromium。原生桌面測試使用隔離環境與 `coverage-report-a` 階段。
