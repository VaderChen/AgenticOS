# 測試穩定度

在「應用程式庫」的「開發」開啟「測試穩定度」。用同一套測試的多份 JUnit XML 看哪些案例通過後又失敗、哪些已連續失敗，或哪些這次沒有執行。工具只讀取報告。請先確認各輪的版本、參數與環境是否相同，再判斷變化的原因。

## 桌面操作

1. 首次開啟顯示六輪測試。按「反覆變化」會看到 sync 與 checkout。點選 checkout 第二輪的叉號，可回到該輪的 XML。按 Esc 或「取消」會放棄編輯，保留原有分析。
2. 按「連續失敗」查看 refund。它的最後三輪依序是失敗、錯誤、失敗。這三輪都計為失敗，失敗與錯誤之間不算結果切換。
3. 按「編輯報告」與「清空重填」，由舊到新逐輪貼入 XML 或按「開啟 XML」選檔。用「新增一輪」增加欄位，按「往前移」或「往後移」調整順序。按「分析」或 ⌘ / Ctrl + Enter 才會套用。報告只留在目前的視窗。
4. 可依套件、類別和案例名稱搜尋，按「複製本頁 JSON」帶走本頁明細與整體統計。分享前請核對案例名稱是否含有敏感資料。

Mac App 的原生「本機工具」也有「測試穩定度」表單。按 ⇧⌘K 開啟，以 JSON 字串陣列依序填入各輪 XML。要看兩份報告的診斷訊息、耗時變化或新增案例，可使用[測試報告](../junit-report/README.md)。

## 計算方式

- 依各層套件名稱、類別與案例名稱配對。完全同名時按當輪出現次序區分。若測試順序會改變，請為參數化測試提供可辨識的名稱。每輪以 testcase 實際內容為準，failure 和 error 都計為失敗，error 另列數量。
- 每列的失敗率是失敗輪數除以實測輪數。實測只含通過、失敗和錯誤。沒有實測時顯示「—」。回傳欄位 `failure_rate_bps` 以萬分之一為單位，四捨五入至整數，沒有分母時為 null。
- `switches` 是按順序略去缺測與略過後，通過、失敗之間切換的次數。兩次以上列入 `unstable`。只有一次由通過轉為失敗，或由失敗恢復通過，都不足以歸入反覆變化。
- `streak` 從最新一輪回數連續失敗的輪數，略過與缺測都會中斷。摘要的 `streak` 統計目前連敗至少兩輪的案例數。`regressed`、`recovered` 僅比對最後兩輪，兩輪都要有實測結果。
- `summary.total` 是全部輪次的案例聯集。`passed`、`failed`、`errors`、`missing`、`skipped` 指最新一輪。`insufficient` 表示實測少於兩輪。各分類可能重疊。`by_run` 依序統計每一輪，缺測以聯集計算，可能來自後來才新增的測試。

## CLI 與持續整合

```sh
agenticos --test-stability --run first.xml --run second.xml --run latest.xml
agenticos --test-stability --run first.xml --run second.xml --run - --filter unstable < latest.xml
agenticos --test-stability --run first.xml --run latest.xml --query checkout --fail-on regression
```

Mac 可直接呼叫 App 的 `Contents/MacOS/AgenticOS`，參數相同。檔案模式支援 2 至 16 輪，每份最多 8 MiB，合計 16 MiB。只能指定一次標準輸入。JSON 模式用 `--test-stability -` 讀取下方的請求物件。

`--fail-on` 可用 `failure`、`streak`、`unstable`、`regression`、`missing`。條件命中會先輸出 JSON 再以非零狀態結束。篩選、搜尋與翻頁均不影響退出條件。格式錯誤或超限時不會交付部分結果。

## 本機 Agent 與 MCP

應用程式識別碼為 `development.test-stability`。本機 MCP 工具 `test_stability` 的 `request` 參數是下列 JSON 的序列化字串。工作範本 `test-stability` 也接受同一引數。

```json
{"runs":["<testsuite><testcase name='cart'/></testsuite>","<testsuite><testcase name='cart'><error/></testcase></testsuite>","<testsuite><testcase name='cart'/></testsuite>"],"filter":"unstable"}
```

此例的 cart 在三輪間切換兩次，失敗率為 33.33%，本次恢復通過。純計算流程可以只取 `/summary/unstable` 或 `/summary/streak`。工具不接受檔案路徑，不回傳失敗訊息、標準輸出或原始 XML。將原文交給對話中的 Agent 時，仍應先移除敏感資料。

- `filter` 預設為 `all`，也可指定 `unstable`、`streak`、`failed`、`regressed`、`recovered`、`missing`、`skipped` 或 `insufficient`。`query` 依名稱搜尋。
- `limit` 預設為 12，範圍 1 至 30。每頁有容量上限。請由 `offset` 0 開始，依 `next_offset` 續查至 null，不要將摘要逐頁相加。明細的 `history`、`lines`、`duration_ms` 按同一輪次排列。行號從 1 起，缺測處為 null。沒有耗時資料時毫秒數為 null。
- 視窗與 JSON 請求上限為 64 KiB，含跳脫字元。較大的資料請用 CLI 檔案模式。每份最多 30,000 筆案例，合計最多 120,000 筆，展開套件與案例名稱的總量限 32 MiB。沿用測試報告的 XML 層級、節點數和 DTD 限制。

### 只提供測試穩定度給本機用戶端

若 `agenticos` 可從用戶端所在的系統直接啟動，可用下列標準輸入輸出設定。Mac 版請把執行檔改成該 App 內 `Contents/MacOS/AgenticOS` 的絕對路徑。服務只允許 `test_stability`。MCP 的[工具註記](https://modelcontextprotocol.io/specification/2025-11-25/schema#toolannotations)用來說明唯讀行為，實際限制由服務端的 `--allow` 實施。

[Codex 的 MCP 設定](https://developers.openai.com/codex/mcp/)可在用戶端設定檔加入下列區段。也可使用[開源 CLI 的 mcp add 命令](https://github.com/openai/codex/blob/main/codex-rs/cli/src/mcp_cmd.rs)註冊同一入口。

```toml
[mcp_servers.stability]
command = "agenticos"
args = ["--mcp", "--allow", "test_stability"]
```

[LocalAI 的 MCP 說明](https://localai.io/docs/features/mcp/)提供模型設定的 `mcp.stdio` 格式。若使用容器，請確認執行檔可在容器內直接運作。這份範例不需要把報告目錄掛載到服務中。

```yaml
mcp:
  stdio: |
    {"mcpServers":{"stability":{"command":"agenticos","args":["--mcp","--allow","test_stability"]}}}
```

需要檢查 Codex 的本機連線時，在專案根目錄執行 `python3 tests/mcp_codex_interop_smoke.py /絕對路徑/agenticos`。測試使用獨立設定和暫時工作階段，透過 App Server 驗證工具目錄與實際呼叫，並逐欄核對 CLI 結果。需要支援 `mcpServer/tool/call` 的 Codex CLI。
