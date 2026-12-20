# 推論效能報表

在「開發」開啟 `development.inference-report`。貼上測速 JSON 即可查看各次耗時與統計，按「複製表格」可將數字貼入試算表。範例是模擬資料。此頁只在本機解析貼上的內容。

Linux 站台可由具備模型設定讀取權限的服務帳號執行下列命令。一般桌面帳號可透過已解鎖桌面的本機 MCP 執行測速，不需變更設定檔權限。第一行會使用本機模型生成固定短文，第二行只統計現有紀錄。

```sh
agenticos --local-ai-benchmark --runs 3 --json > runs.json
agenticos --inference-report - < runs.json
```

本機 MCP 的 `local_ai_benchmark` 接受 `{"runs":"3"}`，僅在 Linux 提供，測速會占用本機推論資源。可指定 1 至 5 次。回傳的 `samples` 是各次量測，`summary` 為摘要。將結果序列化為 JSON 字串，傳入 `inference_report` 的 `request` 參數即可離線重算。

```json
{"samples":[{"model":"demo","backend":"cuda","first_text_ms":130,"elapsed_ms":980,"generated_tokens":30,"generation_ms":800}]}
```

單次輸入限制 64 KiB，包含 1 至 128 筆相同模型與後端的資料。請使用相同工作負載。首段文字從發送請求算到收到第一段非空白文字，可能包含排隊時間。總耗時計至串流結束。P50 和 P95 將樣本排序後取排名向上取整的數值，樣本少於 20 筆時 P95 等同最大值。整體生成速度為總生成 token 數除以總生成秒數。首次量測也計入，沒有捨棄暖機時間。

## 比較前後兩次測速

1. 貼上第一份測速 JSON，按「設為基準」。基準保留在目前視窗。
2. 在已選取的輸入區貼入新資料。每組限同一模型與後端，兩組之間可切換後端。藍色長條代表本次，灰色代表基準。各卡片按自己的兩組數值縮放。
3. 按「複製比較表」可將 P50、P95、生成與端到端速度貼到試算表。按「複製 JSON」可將兩組原始測量交給本機工具重算。兩種輸出均略過提示、回覆與程序識別碼。桌面剪貼簿單次上限為 16 KiB。
4. 按「移除基準」保留目前輸入，按「清除」同時清空兩者。也可用「載入範例」→「設為基準」→「載入對照範例」試用模擬資料。

每組各有 1 至 128 筆，合併請求限制 64 KiB。有提供 `workload` 或 `max_output_tokens` 時，另一組也必須提供相同的值。兩欄都能核對才會回報 `workload_verified` 為真。舊資料缺欄時請自行確認提示、輸出長度及快取條件相符。不要將模型名稱不同或負載不相同的結果混在一起。

端到端速度以總生成 token 數除以各次請求總耗時之和，包含收到第一段可見文字前的等待時間。所有耗時均為零時此速度為 null。報表以本次數值減去基準數值得到 `delta`，`change_pct` 為差值除以基準乘 100。基準為零時百分比為 null。耗時降低及速度提高均以正向顏色標示，百分比保留實際正負號。

## 交給 Agent 重算

在同一份 JSON 加入 `baseline`，也可用 jq 合併兩份原始測速紀錄。此命令只讀取已有資料。

```sh
jq -s '.[1] + {baseline: .[0]}' before.json after.json | agenticos --inference-report -
```

本機 MCP 工具 `inference_report` 的 `request` 使用相同的 JSON 字串。回傳包含本次摘要與 `comparison.baseline` 基準摘要。例如 `comparison.first_text_ms.p50.delta` 是首段文字中位數的毫秒差，`comparison.generation_tokens_per_second.change_pct` 是純生成速度的變化百分比。

## 檢查本次測速是否達標

展開「效能門檻」即可設定條件，留空的項目不檢查。複製 JSON 會帶入條件，複製表格維持原格式。若貼上的 JSON 自帶 `limits`，欄位會顯示「由 JSON 設定」，請直接編輯來源 JSON。清除會同時移除基準與門檻。

以下範例讀取既有測速檔，無須啟動模型。

```sh
jq '.limits = {max_first_text_p95_ms:300, max_elapsed_p95_ms:2000, min_generation_tps:40, min_end_to_end_tps:30, min_runs:5}' after.json |
  agenticos --inference-report - --fail-on-limit
```

前兩項分別限制首段文字與總耗時的 P95 毫秒數。兩項速度下限以 token/s 計，端到端速度包含等待時間。樣本數下限為 1 至 128 的整數，其餘門檻接受 0 至 4294967295 的數值。可選任一項或多項，邊界值算達標。判斷採用未四捨五入的數值，若總耗時為零，指定端到端速度下限會判為未達標。

CLI 與本機 MCP 僅檢查本次資料。讀取 `checks.passed` 可取得整體結果，`checks.metrics` 列出各項實測值、門檻及判定。未設定門檻時不回傳 `checks`。指定 `--fail-on-limit` 時必須提供門檻，未達標會先輸出完整報表，再以非零狀態結束。

## 對照基準檢查效能退步

用相同模型、工作負載及輸出上限各測一次。兩次可以使用不同後端。以下範例允許首段文字 P95 增加 10%、總耗時 P95 增加 5%，以及兩種速度各下降 3%。同時要求本次至少五筆樣本。

```sh
jq --slurpfile old before.json '
  .baseline = $old[0] |
  .limits = {
    min_runs: 5,
    max_first_text_p95_rise_pct: 10,
    max_elapsed_p95_rise_pct: 5,
    max_generation_drop_pct: 3,
    max_end_to_end_drop_pct: 3
  }' after.json | agenticos --inference-report --fail-on-limit -
```

延遲增幅以「本次減基準」除以基準，速度降幅以「基準減本次」除以基準，再乘以 100。兩者均以正值表示退步、負值表示改善。設為 0 表示不允許退步。例如生成速度由 40 降至 38 token/s，降幅為 5%，會超出上述 3% 門檻。比較明細 `comparison.*.change_pct` 保留原始變化方向，速度改善在該欄為正值。

若未提供基準、兩邊都缺少工作負載或輸出上限、該項基準為零或速度無法計算，指定的相對門檻會回傳 `actual: null` 與 `passed: false`。兩份資料宣告的模型、工作負載或輸出上限不一致時拒絕比較。檢查只核對宣告的欄位，請確保兩次測速的輸入和執行條件相當。

首段文字代表用戶看到第一段文字的時間。這項量測與 [Codex 的首個 token 遙測](https://github.com/openai/codex/blob/main/codex-rs/otel/src/events/session_telemetry.rs)概念相近，兩者的起訖點可能不同。端到端速度涵蓋等待與生成，與 [LocalAI 的完整請求測速](https://localai.io/docs/models/capabilities/text/index.print.html)相同，需與純生成速度分開判讀。請使用 AgenticOS 的測速格式輸入。
