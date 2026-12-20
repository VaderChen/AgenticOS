# 本機模型分詞與送出前的文字預算

Linux 上可使用已安裝模型的分詞器，先檢查一段文字需要多少 token，再決定要不要切段。這項操作可能喚醒本機文字模型，不會生成回覆。引擎必須支援 [llama.cpp 的分詞介面](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md#post-tokenize-tokenize-a-given-text)。沒有支援時會回報錯誤，不會把文字轉送至雲端或改用字數估算。

## 終端機

```sh
echo '{"content":"整理本週工作摘要","context_window":8192,"reserve_output":512}' | agenticos --local-ai-tokens
echo '{"content":"整理本週工作摘要","offset":0}' | agenticos --local-ai-tokens
```

第一條指令回傳站台設定的模型別名 `model`、文字長度 `count` 與預算 `context`。第二條加上 `offset` 取得 token ID。分頁時保持文字、分詞選項及模型不變，將 `next_offset` 傳入下一次查詢，直到回傳 null。每頁最多 128 個 ID。後續可指定第一頁回報的 `model`，站台切換到其他別名時會拒絕請求。

用同一個模型還原 ID。以下指令從短文取第一頁再交給分詞器還原。

```sh
echo '{"content":"Once upon a time","offset":0}' | agenticos --local-ai-tokens |
  python3 -c 'import json,sys; p=json.load(sys.stdin); print(json.dumps({"model":p["model"],"tokens":p["tokens"]}))' |
  agenticos --local-ai-tokens
```

還原結果保留模型的空白規則，可能多出前導空格。分頁可能在多位元組文字中間切開，要先合併 ID 再還原。

## Agent 與預算

```sh
agenticos --local-tool local_ai_tokens '{"request":"{\"content\":\"整理摘要\",\"context_window\":8192,\"reserve_output\":512}"}'
agenticos --mcp --allow local_ai_tokens,usage_report
```

MCP 的 `local_ai_tokens` 接收一個 `request` 字串，內容與標準輸入的 JSON 相同。桌面 Agent 也可直接探索這項工具。一般帳號透過已解鎖桌面的背景工作取得結果，金鑰留在服務端。桌面通道上限包含封裝與跳脫後的請求共 4,200 位元組，結果 JSON 最多 8,000 位元組。有權讀取引擎金鑰的本機程序可直接連線，無需開啟對外 API。

| 輸入 | 用途 |
|---|---|
| `content` | UTF-8 文字，最多 32 KiB。預設只回傳數量與模型別名 |
| `tokens` | 1 至 1,024 個由同一模型產生的非負 32 位元有號整數 ID，與 content 二選一 |
| `add_special`、`parse_special` | 預設皆為 false。分別控制是否附加模型特殊符號、是否辨識文字中的特殊符號 |
| `context_window` | 呼叫端指定的正整數視窗大小，不會更改引擎設定 |
| `reserve_output` | 預留輸出 token 數，預設 0，須小於指定視窗 |

`context.required` 等於文字 token 數加上預留輸出。從視窗扣除 required 得到 `remaining`，負數表示超額，此時 `fits` 為 false。計算範圍 `scope=content` 僅含提供的文字，未加入系統提示、歷史訊息、工具定義、對話模板與多媒體。拼接後的分詞邊界也可能改變。送出後可用 `usage_report` 核對實際用量與 [Codex 的上下文資料](https://github.com/openai/codex/blob/main/codex-rs/protocol/src/protocol.rs)。

## 已啟用的相容 API

沿用既有的對外 API 開關、來源檢查與憑證。欄位參考 [LocalAI 的請求與回覆格式](https://github.com/mudler/LocalAI/blob/master/core/schema/tokenize.go)。

- `POST /v1/tokenize` 接收 content 和選用的模型別名，直接回傳完整 tokens、count、model。可使用預算欄位，不接受 offset。
- `POST /v1/detokenize` 接收 tokens 和選用的模型別名，回傳 content 與 model。

請求與上游回覆各限 256 KiB。對外分詞兩個端點共用一個名額，忙碌時回傳 HTTP 429，未計入文字生成統計。引擎連線逾時上限為 30 秒。分詞仍可能與生成競爭同一模型的資源。

## 送出前計算整段文字對話

將預計要送出的訊息依原順序傳給 `--local-ai-tokens`。MCP 和桌面 Agent 的 `local_ai_tokens` 使用相同 JSON，放入 `request` 字串。已開啟的 API 可傳給 `POST /v1/tokenize`。這是 AgenticOS 對既有純文字格式的擴充。

```sh
agenticos --local-ai-tokens <<'JSON'
{
  "messages":[
    {"role":"system","content":"請使用繁體中文。"},
    {"role":"user","content":"現在幾點？"}
  ],
  "tools":[{"type":"function","function":{
    "name":"clock","description":"讀取本機時間",
    "parameters":{"type":"object","properties":{}}
  }}],
  "context_window":"auto",
  "reserve_output":128
}
JSON
```

- `messages`、`content`、`tokens` 三選一。對話可有 1 至 128 則，支援 system、user、assistant、tool 文字訊息。工具回覆需附 tool_call_id。助理可帶 tool_calls，每個函式呼叫需提供 id、type、function.name 與字串形式的 function.arguments。工具宣告與每則助理訊息中的工具呼叫分別最多 64 筆。
- 只計入所提供的訊息和引擎實際套用的格式。工具定義不會被執行。請自行加入系統提示與歷史，部分模板會忽略工具。這項預檢不處理圖片、音訊、模板覆寫或自訂思考設定。換了模型、聊天參數或模板後應重新預檢。
- 系統呼叫 [llama.cpp 的對話模板介面](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md#post-apply-template-apply-chat-template-to-a-conversation)，再對整段結果分詞。自動啟用特殊符號，不能手動傳 add_special 或 parse_special。壓緊後的對話及工具 JSON、套用模板後的文字各限 32 KiB。若引擎不支援模板會回報失敗。
- 對話回傳 `scope=messages`。預算規則與純文字相同，兩種輸入都可用 `context_window="auto"` 讀取目前服務回報的 `default_generation_settings.n_ctx`。不支援時請提供確定的視窗大小。一次工作中的視窗、模板及分詞請求共用 30 秒時限。
- CLI 和本機工具省略 offset 時不回傳 token ID。對外 API 會傳回完整 ID，可能據此還原對話，請勿公開。要核對推論用量時，只需將 count 放入[模型用量報表](../../apps/usage-report/README.md)的 preflight_tokens。
