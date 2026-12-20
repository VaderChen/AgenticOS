# 結構化輸出檢查

在應用程式庫開啟「結構化輸出檢查」`development.output-check`。上方貼入 JSON 輸出，下方貼入 JSON Schema，按「檢查輸出」或 Ctrl／Command + Enter。載入範例可看到訂單編號空白、數量為零和漏填數量三個問題。支援複製診斷 JSON 或試算表可貼上的表格。

## 依參考樣本檢查

切到「參考樣本」後按「載入範例」，即可看到兩筆訂單共同要求的欄位，以及待檢查輸出中的兩個問題。編號應為整數，數量漏填。只有一筆樣本有備註，因此備註可省略。

1. 在上方貼入本次待檢查的 JSON。
2. 在下方每行貼一份可信的正確輸出。每一行都是獨立的 JSON 值，空白行會略過。若輸出本身是陣列，請將整個陣列放在同一行。
3. 按「檢查輸出」，展開「查看推導規格」核對型別及必填欄位。按「複製規格」可單獨取出草稿。草稿文字超過 16 KiB 時請手動選取。
4. 需要進一步限制數量下限、字串長度或額外欄位時，切回「指定規格」，貼上草稿再編輯。

切換模式會保留各自的輸入。「清除」會清空待驗值及兩種模式的內容。推導時只讀取參考樣本，待驗值不會影響規格。樣本中的值不會填入規格，欄名會保留，分享前請先核對動態鍵。規格只描述觀察到的結構，無法保證內容正確。

### 命令列與 MCP

```sh
agenticos --output-check - <<'JSON'
{"examples_jsonl":"{\"id\":1,\"note\":\"ok\"}\n{\"id\":2}","value":{"id":"A3"}}
JSON
```

`value` 須搭配 `schema` 或 `examples_jsonl` 其中之一。回應會指出 `/id` 的 `type` 不符，並附上 `example_count` 和 `inferred_schema`。可以在 Agent 流程工作台用 `/inferred_schema` 取出草稿，經確認後用作 `output_schema`。

本機 MCP 的 `tools/call` 可使用以下參數。工作範本 `output-review` 接受同一份 `arguments`。

```json
{"name":"output_check","arguments":{"request":"{\"examples_jsonl\":\"{\\\"id\\\":1}\\n{\\\"id\\\":2}\",\"value\":{\"id\":3}}"}}
```

整體請求上限 64 KiB，推導規格以緊湊 JSON 計算，上限 32 KiB。規格最多 20 層，從根規格算第 1 層。樣本若有重複鍵、無效 JSON 或超出限制，請修正後重試。

## 終端機與本機 Agent

```sh
agenticos --output-check <<'JSON'
{"schema":{"type":"object","required":["件數"],"properties":{"件數":{"type":"integer","minimum":1}}},"value":{"件數":0}}
JSON
```

這筆回傳 `{"valid":false,"count":1,"truncated":false,"issues":[{"pointer":"/件數","keyword":"minimum"}]}`。規格合法就會輸出報告。自動化程式應讀取 `valid` 判定是否通過。格式錯誤、規格不支援或超出限制會以非零狀態結束。

MCP 用戶端透過 `tools/call` 呼叫 `output_check`。唯一參數 `request` 是含 `schema` 與 `value` 的 JSON 字串。可使用同名本機工具或唯讀範本 `output-review`。

```sh
agenticos --local-tool output_check '{"request":"{\"schema\":{\"type\":\"integer\"},\"value\":5}"}'
agenticos --local-tool --run-prompt output-review '{"request":"{\"schema\":{\"type\":\"integer\"},\"value\":5}"}'
```

要在不合規時停止後續計算，請使用 [MCP 預檢與流程](../../docs/mcp-preflight.md) 中的 `expect[].schema` 或 `output_schema`。這兩項條件直接接受規格物件或布林值。

## 支援的規格與限制

本機在收到資料後核對 JSON Schema 2020-12 的常用子集。檢查不會呼叫模型、讀取檔案或連線下載規格。

- `true` 一律通過，`false` 一律不通過。可指定 `type` 或型別陣列。只設 `required` 不會限制非物件資料，若必須是物件，請一併指定 `"type":"object"`。
- 物件支援 `properties`、`required`、`additionalProperties`、`minProperties`、`maxProperties`。陣列支援 `items`、`minItems`、`maxItems`。字串的 `minLength` 與 `maxLength` 按 Unicode 純量值計算。數量和長度界限請使用非負整數。
- 數值支援 `minimum`、`maximum`、`exclusiveMinimum`、`exclusiveMaximum`。支援 `enum`、`const`、`anyOf`、`allOf`、`oneOf`、`not`。可填 `title`、`description` 及根層 `$schema`，版本為 `https://json-schema.org/draft/2020-12/schema`。未知關鍵字、`$ref` 和 `pattern` 會被拒絕，即使位於未使用的分支。
- 原始請求上限 64 KiB，規格含根層最多 20 層。另有工作量上限，遇到過大的組合請分批處理。原始 JSON 若含同名鍵、整數超出 64 位元有號或無號表示範圍，或數值轉換後再序列化會改變數值，工具會拒絕檢查。小數採雙精度浮點，精確編號建議用字串。
- `count` 是違反規則的次數。最多列出 32 筆，超出時 `truncated` 為真。JSON Pointer 的空字串代表根節點，陣列從 0 起算，`~0` 表示 `~`、`~1` 表示 `/`。路徑超過 256 位元組時為 `null`。額外欄位只標示所在物件一次，組合條件只報該規則。報告會包含規格指定的欄名，省略實際值。
