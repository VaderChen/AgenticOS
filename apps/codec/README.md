# 編解碼工具

從應用程式庫的「開發工具」開啟「編解碼工具」。選擇輸入和輸出格式，貼上資料後按「轉換」或 Ctrl + Enter。Mac 也可按 ⌘ + Enter。按「交換」會反轉方向，若已有結果便用它做反向轉換。資料只在本機處理，關閉視窗後不保留內容。

## 格式

- `utf8` 使用嚴格的 UTF-8 驗證。若原始資料包含無效位元組，請選擇十六進位查看。
- `base64` 使用標準字母表及必要的等號填補。`base64url` 使用網址安全字母表，省略等號。
- `hex` 每兩個十六進位數字表示一個位元組。十六進位及兩種 Base64 輸入都可含空格、定位字元和換行。
- `url` 轉換單一網址元件，空格編為 `%20`，加號編為 `%2B`。解碼時保留原有加號。
- `form` 依表單網址編碼規則轉換單一欄位名稱或值。空格編為 `+`，加號編為 `%2B`，星號保持原樣。整段查詢字串請先依分隔符號拆成欄位。
- `json-string` 讀寫含雙引號的單一 JSON 字串。可處理引號、反斜線、換行及 Unicode 跳脫字元。解碼時拒絕物件、陣列與不完整的代理對。
- `raw` 僅適用於命令列，可直接處理二進位檔。

## 命令列

依序指定來源格式、目標格式和選用的檔案路徑。省略路徑或使用 `-` 時讀取標準輸入。輸出不附加換行，適合管線和檔案重導向。

```sh
printf '%s' '中文' | agenticos --codec utf8 base64
agenticos --codec raw base64 image.png > image.b64
agenticos --codec base64 raw image.b64 > restored.png
printf '%s' '%E4%B8%AD' | agenticos --codec url utf8
printf '%s' 'A+B%2B' | agenticos --codec form json-string
printf '%s' '"第一行\n第二行"' | agenticos --codec json-string utf8
```

## Agent 呼叫

用 `agenticos --find-tools '解碼 Base64' --json` 尋找 `cli:data_codec`。下列參數會回傳 `{"text":"中文","bytes":6}`。bytes 為結果文字的 UTF-8 位元組數。

```json
{"text":"5Lit5paH","from":"base64","to":"utf8"}
```

在 Agent 的本機轉換流程中使用 `{"op":"codec","from":"form","to":"json-string"}`，可將表單欄位 `A+B%2B` 轉成 `"A B+"`。

桌面和命令列每次輸入最多 1 MiB，Agent 文字參數最多 32 KiB。需要逐位元組保留換行的檔案請走命令列。編碼結果可逆，請勿用來保護密碼或其他機密。
