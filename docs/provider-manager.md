# 查詢供應商與本地模型

在「選擇 AI 供應商」中管理線上帳號、API 金鑰和本地模型。帳號登入由各供應商的應用程式處理。系統透過對應的命令列工具檢查登入狀態。只有圖形介面完成登入時，命令列工具不一定能讀到同一份登入狀態。

## 切回本地對話

在 Linux 桌面開啟「選擇 AI 供應商」，確認「本地對話」已安裝並啟用。再點一次有藍色勾號的線上帳號或金鑰卡片，就會切回本地對話。灰色勾號表示線上設定仍保留。下方「目前已啟用」和桌面 Agent 會顯示實際使用的模型。切換失敗時，原本的供應商保持啟用。

若要修改目前的線上設定，請點視窗左下角的齒輪，或按 F2。網頁對話的 HTTP、HTTPS 開關與圖片生成設定不會隨對話供應商切換。

iPad 使用 Apple App 的模型設定，可選擇已安裝的本地模型或 Responses API。Linux 桌面的帳號卡片需要對應的命令列程式，iPad 的原生設定頁未提供這些卡片。

## CLI 與本機 MCP

以下兩個命令取得同一份公開設定。MCP 可呼叫 `provider_profile`，參數為空物件。回傳內容不含金鑰或模型檔案路徑。

```sh
agenticos --provider-manager profile --json
agenticos --local-tool provider_profile '{}'
```

| 欄位 | 用途 |
|---|---|
| `configured` | 是否已選擇對話供應商。尚未選擇時仍可查圖片模型。 |
| `group`、`provider`、`agent` | 連線類型、供應商識別碼與顯示名稱。連線類型為 account、key 或 local。 |
| `model`、`efforts`、`models` | 目前對話模型、可用思維強度和可切換清單。 |
| `local_chat_installed`、`local_images_installed` | 是否辨識到已安裝的本地對話模型、可用的圖片模型。 |
| `local_chat_enabled`、`local_images_enabled` | 系統是否允許對應功能接受新請求。請一起檢查安裝狀態。 |
| `image_models`、`image_model` | 通過檔案檢查的圖片模型，以及目前的預設模型。 |
| `image_edit_model`、`automatic_edit_model` | 支援編輯的模型識別碼，以及已設定為自動改圖的模型。指定前應確認模型列於 `image_models`。 |

桌面和網頁共用同一套圖片模型檢查。若選單缺少某個模型，先確認對應目錄有安裝完成標記、設定檔、執行檔、權重及編碼器。改圖模型另須有視覺編碼器。模型通過檔案檢查後，啟動時仍需要可用的運算資源。

關閉本地對話後仍可使用線上供應商。關閉圖片生成也會關閉改圖。HTTP 與 HTTPS 各有自己的服務設定，開關與模型選擇互相獨立。

## Agent 桌面視窗

在 Agent 桌面，對話視窗預設固定在應用程式後方。點標題列右側的圖釘即可解除固定，接著可拖曳標題列、拉動邊框、最大化或還原。點選對話或其他視窗可切換前後順序。再次釘選會固定目前的位置與尺寸，讓其他應用程式顯示在上方。各虛擬桌面分別保留視窗狀態。對話視窗沒有最小化按鈕。

## 官方 Agent 與工具

Linux 桌面會在啟動官方 Agent 時接入 `agenticos --mcp --desktop-agent`。此模式只公開指定的唯讀工具。可用 `desktop.find_tools` 查詢工具，並用 `provider_profile` 確認實際啟用的供應商。桌面帳號會透過系統服務查詢供應商與顯示卡資訊，無須直接讀取金鑰檔案。計算和文字統計等工具在本機執行。使用 `agenticos --provider-manager send` 送出對話時，系統依目前選擇的供應商派送。

安裝 Codex 時會一併下載同版本的 `codex-code-mode-host` 並核對兩個檔案的雜湊。移除時只處理由安裝器管理的檔案，保留登入資料。

## 讓程式接收經過驗證的回覆

Linux 桌面可用 `--reply-send` 或 `--provider-manager send` 傳入 `--output-schema`，並指定 `--wait` 等待 1 至 600 秒。下例開啟新對話，要求回覆只包含一個正整數欄位「件數」。

~~~sh
printf '%s\n' '{"type":"object","required":["件數"],"properties":{"件數":{"type":"integer","minimum":1}},"additionalProperties":false}' > count.schema.json
printf '%s' '清單有鉛筆、橡皮擦和尺，請計算件數。' |
  agenticos --reply-send --new --stdin --wait 90 --output-schema count.schema.json
~~~

**兩種模式擇一使用。** 規格會送給目前的供應商，請勿放入金鑰或私密範例。兩者皆可指定既有對話或用 `--fork` 建立分支。規格讀取或驗證失敗時不會送出提問。

- `--output-schema` 將精簡後的規格和格式指示附在提問後面，一併存入對話。三者合計上限為 2,048 個 UTF-8 位元組。
- `--native-output-schema` 適用於支援 Responses 結構化輸出的模型。用戶端會透過 `text.format` 傳送 `json_schema` 和 `strict: true`，對話只記錄原始提問和實際回覆。提問和精簡後的規格各限 2,048 個 UTF-8 位元組，含識別碼的完整命令最多 4,200 個位元組。規格最外層須為 JSON 物件，供應商可能另有限制。

~~~sh
printf '%s' '清單有鉛筆、橡皮擦和尺，請計算件數。' |
  agenticos --provider-manager send --new --stdin --wait 90 \
    --native-output-schema count.schema.json --json
~~~

原生規格只套用到當次執行，包括工具往返。背景工作、下一次提問和中斷後重新執行的回覆都不會沿用。非 Responses 介面、計畫查詢與生圖請求會在保存提問前拒絕原生模式。相容服務可能拒絕或忽略格式欄位。服務拒絕時不會自動改用一般提問，回覆完成時一律執行本機驗證。桌面仍可顯示模型的原始回覆，驗證限制適用於 CLI 輸出和另存檔案。

程式會先讀取一次規格，只驗證這次執行已完成的完整回覆。請使用[結構化輸出檢查支援的規則](../apps/output-check/README.md)。規格檔須為 UTF-8 一般檔案，規格與回答各限 64 KiB。回答須為單一 JSON 值，含 Markdown 程式碼框、重複鍵或額外說明都會被拒絕。驗證失敗不會自動重送，也不改變工具權限。

- 一般模式將進度寫到標準錯誤，標準輸出只有通過驗證的 JSON，例如 `{"件數":3}`。若回覆中斷、逾時或驗證失敗，指令以非零狀態結束。
- 加上 `--json` 會逐行輸出 JSON 事件。送出成功後可從 `reply.accepted` 取得 `thread_id` 與 `run_id`。只取 `reply.finished` 中 `state` 為 `completed` 的 `output` 欄位，保留 JSON 原本的型別。內容不符規格時會發出 `reply.invalid_output`，事件不含預覽或驗證失敗的原文。

若等待逾時，可用原本的執行與對話識別碼接續追蹤。下例假設已把識別碼存入 `run_id` 和 `thread_id`。`--reply-follow` 預設等待 300 秒，可用 `--timeout` 指定 1 至 600 秒。這時只在本機驗證，無須再次提問，亦可加上 `--data-dir` 指定本機對話目錄。

~~~sh
agenticos --reply-follow "$run_id" --thread "$thread_id" --timeout 120 \
  --output-schema count.schema.json --json
~~~

原生格式參考 [Codex 輸出規格測試](https://github.com/openai/codex/blob/main/codex-rs/exec/tests/suite/output_schema.rs)。[LocalAI 的文法限制](https://localai.io/docs/models/capabilities/text/constrained_grammars/)使用另一種介面，這個選項不會把 JSON Schema 轉換成文法。

`tests/structured_reply_smoke.py` 在隔離的 Linux 測試帳號以模擬桌面通道驗證實際 CLI 的兩種規格、分支、追蹤與錯誤處理。Rust 工作階段測試另用本機 HTTP 服務檢查原生格式、一般回覆與對話記錄。

## 另存最終回覆

`--output-last-message` 或 `-o` 可將最終回覆存到指定的新檔案，同時保留原有的標準輸出。參數名稱和分開保存最終訊息的用法參考 [Codex 非互動模式](https://developers.openai.com/codex/noninteractive/)。

~~~sh
printf '%s' '清單有鉛筆、橡皮擦和尺，請計算件數。' |
  agenticos --reply-send --new --stdin --wait 90 --json \
    --output-schema count.schema.json --output-last-message count.json
~~~

範例沿用前一節的規格檔，標準輸出仍是逐行事件，`count.json` 只含通過驗證的 JSON 值。省略規格時，檔案保存原始回覆文字，包含原有換行。輸出路徑只交給本機 CLI 處理。使用 `--reply-send` 或 `--provider-manager send` 時要搭配 `--wait`。

請選擇既有目錄下尚未使用的檔名。若目的位置已存在，即使是失效的符號連結也會拒絕。CLI 在送出前開啟目的目錄，收到有效的完成事件後才建立私有暫存檔。寫入並同步後以不可覆蓋的方式改名。若途中有其他程式建立同名檔案，原檔保留，指令以非零狀態結束。逾時、中斷及驗證失敗都不產生結果檔。

若另存失敗，可指定新的檔名，從已提交的同一筆回覆重試。要保存驗證後的 JSON，重試時也需指定相同規格。

~~~sh
agenticos --reply-follow "$run_id" --thread "$thread_id" \
  --output-schema count.schema.json -o count-recovered.json
~~~

## 管理已安裝的模型

選用已安裝且檔案完整的模型會沿用現有檔案。要移除目前使用中的對話模型，請先切換至其他供應商或模型，再按該列的「移除」並確認。移除圖片模型時會保留其他模型仍需使用的共用檔案。
