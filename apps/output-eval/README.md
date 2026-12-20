# Agent 回歸測試

在「應用程式庫」的「開發」分類開啟「Agent 回歸測試」，按「載入範例」。內建客服分類範例有六個案例，本次通過四個，基準通過三個。按「退步」可找到這次判錯的「重設密碼」，按「修復」可看到兩個原先未通過的案例。

若已有多份模型或工具回覆，先在「測試集」填入案例和條件，將各筆結果整理成以案例 ID 為鍵的 JSON 物件，貼到「本次輸出」。按「執行測試」或 Ctrl／Command + Enter。若輸出齊全，可按「設為基準」保留本次結果，接著貼上下一版的輸出。要改用其他基準，先清空或改寫基準欄位。

所有檢查均在本機進行。這項工具不執行模型推論，也不會自行呼叫待測工具。通過代表符合指定條件。若要核對單一 JSON 的欄位和結構，可用[結構化輸出檢查](../output-check/README.md)。

## 終端機

以下範例兩次都是一半通過，A 退步、B 修復。基準鍵的排列與本次不同，工具仍按案例 ID 配對。

```sh
agenticos --output-eval - <<'JSON'
{
  "suite": {
    "expect": [{"pointer":"/件數","gte":1}],
    "cases": [{"id":"A"},{"id":"B","expect":[{"pointer":"/件數","equals":2}]}]
  },
  "outputs": {"A":{"件數":0},"B":{"件數":2}},
  "baseline": {"B":{"件數":3},"A":{"件數":1}}
}
JSON
```

將上述三個物件的內容分別另存為檔案，可在自動化流程中反覆使用同一份測試集。

```sh
agenticos --output-eval --suite suite.json --outputs current.json --baseline baseline.json --fail-on regression
```

- 預設輸出一份 JSON 報告。資料格式或條件錯誤時以非零狀態結束。
- 加上 `--fail-on regression` 時，任一原先通過的案例變成未通過就會在輸出報告後以非零狀態結束。需要完整基準。
- 改用 `--fail-on failure` 時，本次任一案例未通過就會在輸出報告後以非零狀態結束，可省略基準。篩選與分頁不影響這兩種判定。

模型可先透過[回覆輸出檔](../../docs/provider-manager.md)產生 JSON。若使用 `--output-schema` 搭配 `-o`，請把每份回覆的 JSON 值放在對應的案例 ID 下。輸出逾時而未建立檔案時，省略該 ID 即可得到缺漏報告。請勿直接放入檔案路徑。

## 依失敗原因排查

執行測試後，按原因旁的筆數即可查看相關案例。再按同一個原因會取消選取。翻頁會保留選取，切換狀態則會清除。以內建範例來說，選「持續未通過」再選「缺少欄位」，會看到兩版都未通過的「變更姓名」。若選「修復」，原因會改成這些案例在基準版本失敗的原因。

使用分檔模式時，可以直接從命令列指定狀態、原因與分頁。

```sh
agenticos --output-eval --suite suite.json --outputs current.json --baseline baseline.json \
  --filter persistent --reason missing --offset 0 --limit 10 --fail-on regression
```

若從標準輸入或 MCP 傳入 JSON，請將 `filter`、`reason`、`offset` 和 `limit` 放在與 `suite` 同一層。Agent 可以先讀取 `reason_counts`，再用其中的代碼指定 `reason`。例如缺少整筆輸出為 `missing_output`，缺少某個欄位為 `missing`，值不符為 `value_mismatch`。已知原因在本輪未出現時會得到零筆，未知代碼會被拒絕。

`reason_counts` 只統計指定狀態下每個案例的第一個失敗原因，在套用原因與分頁之前計算。除了 `fixed` 使用基準之外，其他狀態一律統計本次失敗。通過的案例不計入本次失敗原因。全套通過率、退步數和 `--fail-on` 判定不受篩選影響。即使範例指令只列出持續未通過的案例，其他案例有新退步時依然會回傳非零結束狀態。

## 本機 MCP 與工作範本

`tools/call` 的工具名稱為 `output_eval`，唯一參數 `request` 是前述完整請求的 JSON 字串。也可選用唯讀範本 `output-regression`。兩者都不接受讀取檔案的指示。

```sh
agenticos --local-tool output_eval '{"request":"{\"suite\":{\"cases\":[{\"id\":\"A\",\"expect\":[{\"pointer\":\"\",\"type\":\"number\"}]}]},\"outputs\":{\"A\":2}}"}'
```

`suite.expect` 是共用條件，`suite.cases[].expect` 是個別條件。每個案例至少要有一個適用條件。兩者沿用 [MCP 預檢](../../docs/mcp-preflight.md) 的 `equals`、`exists`、`type`、`length`、`contains`、`lt`、`lte`、`gt`、`gte`、`schema` 和 `each`。先核對共用，再核對個別條件。例如 `{"pointer":"/品項","each":"/數量","gt":0}` 要求品項為非空陣列，且每項數量皆大於零。

- `suite.cases` 依指定順序列出 1 到 256 個案例。ID 為不重複的字串，長度 1 至 96 個 UTF-8 位元組，不能有控制字元或首尾空白。每組 `expect` 限 1 至 16 項，緊湊 JSON 最多 4096 位元組。整份請求最多 64 KiB。共用與個別條件、本次與基準一起計算結構核對的工作量，超出上限請分批。
- `outputs` 少一個鍵就算一筆失敗，原因為 `missing_output`。值為 `null` 代表有收到結果，照常檢查。提供 `baseline` 時須涵蓋所有案例，兩份輸出均不得包含未定義的 ID。會拒絕重複鍵及無法保留數值精度的輸入。
- `valid` 表示本次全部通過，`summary` 和 `comparison` 涵蓋整套案例。通過率各自四捨五入至基點後相減，100 基點為一個百分點。沒有基準時 `comparison` 為 `null`。Agent 可用 `/comparison/regressions` 判斷是否出現退步。
- `filter` 可用 `all`、`failed`、`regressed`、`persistent` 或 `fixed`。`failed` 包含退步。`persistent` 表示基準和本次都失敗，即使原因不同也會列入。後三項須有基準。`matched` 為篩選後筆數。`offset` 預設 0，`limit` 預設 16，可指定 1 至 32。使用 `next_offset` 接續查詢，直到值為 `null`。
- `items` 只列當頁。每筆的 `issue` 和 `baseline_issue` 各列出第一項失敗原因。若是條件不符，`scope` 指出共用或個別條件，`index` 與逐項檢查的 `item_index` 從 0 起算。桌面為方便閱讀從 1 起算。可複製本頁 JSON 或貼入試算表的表格，剪貼簿上限為 16 KiB。
- 報告包含案例 ID，請使用可分享的代號。報告省略實際值、預期值和條件路徑。若輸入來自敏感資料，請先去識別化並以標準輸入傳遞，避免把內容留在命令歷程。
