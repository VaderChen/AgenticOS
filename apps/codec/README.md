# 編解碼工具

從應用程式庫的「開發工具」開啟「編解碼工具」。選擇輸入和輸出格式，貼上資料後按「轉換」或 Ctrl + Enter。Mac 也可按 ⌘ + Enter。按「交換」會反轉方向，若已有結果便用它做反向轉換。資料只在本機處理，關閉視窗後不保留內容。

## 格式

- `utf8` 使用嚴格的 UTF-8 驗證。若原始資料包含無效位元組，請選擇十六進位查看。
- `utf16le-hex` 和 `utf16be-hex` 將文字轉成小端或大端 UTF-16 十六進位，也能反向解碼。例如「A中」分別得到 `41002D4E` 和 `00414E2D`。可輸入空格、定位字元或換行。缺少半個字元或代理對不完整時會顯示錯誤。
- `base64` 使用標準字母表及必要的等號填補。`base64url` 使用網址安全字母表，省略等號。
- `base58` 使用 Bitcoin 字母表，區分大小寫，保留前置零。每筆上限為 4096 個原始位元組，請勿輸入空白、0、O、I 或 l。格式不含 Multibase 前綴或 Base58Check 校驗碼。
- `ascii85` 採用 Adobe 字母表，四個零位元組縮寫成 `z`。可讀取帶有 `<~` 和 `~>` 的資料及分行文字，輸出省略外框。展開後上限為 1 MiB。
- `base85` 使用 Git 的 Base85 字母表，保留大小寫，輸入不可含空白。兩種格式都不填補尾組。透過 CLI 可執行 `agenticos --codec ascii85 base85` 轉換，MCP 的 `data_codec` 和 `data_checksums` 也接受相同格式名稱。
- `z85` 使用 [ZeroMQ Z85](https://rfc.zeromq.org/spec/32/) 字母表。每 4 個位元組轉為 5 個字元，不自動補齊，解碼時不接受空白。選擇十六進位輸入 `864FD26FB559F75B`，轉成 Z85 會得到 `HelloWorld`。命令列可用 `printf %s HelloWorld | agenticos --codec z85 hex`。校驗碼工具和 MCP 的 `data_checksums` 可選 `z85`，計算解碼後位元組的 SHA-256 與 CRC-32。
- `base32` 使用 A 到 Z 和 2 到 7。`base32hex` 使用 0 到 9 和 A 到 V。兩者都接受大小寫、空格、定位字元及換行，輸出使用大寫。輸入須保留結尾的 `=`，長度、填補位置或尾端未使用的位元有誤時會拒絕轉換。
- `hex` 每兩個十六進位數字表示一個位元組。十六進位及兩種 Base64 輸入都可含空格、定位字元和換行。
- `url` 轉換單一網址元件，空格編為 `%20`，加號編為 `%2B`。解碼時保留原有加號。
- `form` 依表單網址編碼規則轉換單一欄位名稱或值。空格編為 `+`，加號編為 `%2B`，星號保持原樣。整段查詢字串請先依分隔符號拆成欄位。
- `json-string` 讀寫含雙引號的單一 JSON 字串。可處理引號、反斜線、換行及 Unicode 跳脫字元。解碼時拒絕物件、陣列與不完整的代理對。
- `raw` 僅適用於命令列，可直接處理二進位檔。

## 解讀郵件主旨

選擇「MIME · 郵件主旨」作為輸入、UTF-8 作為輸出。只貼上主旨值，省略欄名 `Subject:`。例如下列指令會輸出「Re: 你 好」。

```sh
printf '%s' 'Re: =?UTF-8?Q?=E4=BD=A0_?= =?UTF-8?B?5aW9?=' | agenticos --codec mime-subject utf8
agenticos --local-tool data_codec '{"from":"utf8","to":"mime-subject","text":"週四會議 🧩"}'
```

本機工具、MCP 與轉換管線的 `codec` 步驟均使用 `mime-subject`。讀取時接受一般 ASCII 文字和以空白隔開的 UTF-8、US-ASCII 編碼詞，支援 B 和 Q。相鄰編碼詞之間的分隔空白會略過，Q 編碼內的底線代表空格。可讀取以空格或定位字元起頭的折行。每個編碼詞須獨立完整，最長 75 個 ASCII 字元。

反向轉換時請輸入單行文字。輸出採 UTF-8 B 編碼，長主旨按完整字元分段，以 CRLF 和空格連接。工具拒絕內嵌換行及定位字元以外的控制字元。不處理完整郵件、地址清單或附件檔名。格式參考 [RFC 2047](https://www.rfc-editor.org/rfc/rfc2047.html)。

## 解讀郵件本文

郵件原始碼中若有 `Content-Transfer-Encoding: quoted-printable`，可在輸入格式選擇「Quoted-Printable · 郵件本文」，貼上該段本文。若字元集為 UTF-8，輸出選「UTF-8」。請略過郵件標頭和 MIME 分隔線。主旨的編碼方式不同，這個選項會保留底線。

```sh
printf '%s' '=E4=BD=A0=E5=A5=BD=21' | agenticos --codec quoted-printable utf8
```

結果為「你好!」。本機工具 `data_codec` 和轉換管線的 `codec` 步驟也接受 `quoted-printable`。

編碼時將空格、定位字元、換行、等號和非 ASCII 位元組寫為 `=HH`，以等號和 CRLF 折行，每行最多 76 字元。解碼時會接回等號結尾的折行，接受 CRLF 與 LF，移除行尾未跳脫的空格和定位字元。若需保留原始換行位元組，請使用 CLI 直接讀檔。詳見 [RFC 2045 第 6.7 節](https://www.rfc-editor.org/rfc/rfc2045#section-6.7)。

## 十六進位傾印

在輸出選擇「十六進位傾印」可對照每列的位移、16 個位元組和 ASCII 預覽。無法顯示的位元組以句點表示。窄視窗會上下排列輸入與輸出，長列可左右捲動。按「交換」可將傾印還原。

可貼入從零開始的完整 `hexdump -Cv` 輸出。請保留小寫十六進位、空格、預覽和末行總長。缺列、使用 `*` 省略重複列或預覽不符時會拒絕轉換。這是格式檢查，無法驗證檔案來源或偵測所有內容變動。

```sh
agenticos --codec raw hexdump sample.bin
hexdump -Cv sample.bin | agenticos --codec hexdump base64
```

MCP 呼叫 `data_codec` 時，可傳入 `{"text":"41007CFF","from":"hex","to":"hexdump"}`。在 Agent 的轉換流程中也可使用相同的格式名稱。傾印通常比原始資料大，反向轉換仍受輸入大小限制。

## 換行格式

選擇「UTF-8 · LF」、「UTF-8 · CRLF」或「UTF-8 · CR」可統一混合換行，保留空行、BOM 和檔尾有無換行的狀態。選在輸入端會先統一換行再編碼，選在輸出端則先解碼再統一換行。純 UTF-8 輸出可在狀態列查閱三種換行的數量。

文字框與剪貼簿可能自動改變換行。要檢查原始檔，可使用十六進位輸入或直接透過命令列讀檔。以下將檔案轉成 Windows 換行，另存新檔。

```sh
agenticos --codec utf8 utf8-crlf notes.txt > notes-windows.txt
```

MCP 工具 `data_codec` 的 `from`、`to` 和資料轉換流程的 `codec` 步驟均接受 `utf8-lf`、`utf8-crlf`、`utf8-cr`。`text_stats` 會在 `line_endings` 回傳 `lf`、`crlf` 和 `cr` 的個別數量。

## XML 文字

將「UTF-8」轉成「XML 文字」可產生適合放入 XML 1.0 文字節點或引號內屬性值的內容。輸入 `A&B <例>` 會得到 `A&amp;B &lt;例&gt;`。工具也會跳脫單引號、雙引號，並用數字參照保留 Tab、換行與歸位字元。

反向轉換時可輸入 `&amp;`、`&lt;`、`&gt;`、`&quot;`、`&apos;`，也支援十進位與十六進位字元參照。例如 `&#20013;&#x1F9E9;` 會得到 `中🧩`。每次只解碼一層，`&amp;lt;` 會還原成 `&lt;`。

請只輸入文字內容。解碼時若有未跳脫的 `<`、`]]>`、缺少分號的參照、XML 1.0 禁用字元或其他具名實體，例如 HTML 的 `&nbsp;`，工具會回報格式錯誤。要表示不換行空格，可改用 `&#160;`。

```sh
printf '%s' 'A&B <例>' | agenticos --codec utf8 xml-text
printf '%s' '&#20013;&#x1F9E9;' | agenticos --transform '[{"op":"codec","from":"xml-text","to":"utf8"}]'
```

本機 Agent 和 MCP 可呼叫 `data_codec`，將 `from` 或 `to` 設為 `xml-text`。

```json
{"name":"data_codec","arguments":{"from":"xml-text","to":"utf8","text":"A&amp;B"}}
```

## 程式碼中的位元組

選擇「JSON 位元組陣列」或「十六進位陣列」，貼上含括號的資料即可轉換。以下五列都表示相同的三個位元組。

| 格式 | 範例 | 輸入規則 |
| --- | --- | --- |
| `binary` | `00000000 01000001 11111111` | 每個位元組固定八位，可連寫 |
| `octal` | `000 101 377` | 每個位元組固定三位，最大為 377，可連寫 |
| `json-bytes` | `[0,65,255]` | 十進位整數 0 到 255，不接受前導零、負號、小數、指數或尾逗號 |
| `hex-array` | `{0x00, 0x41, 0xFF}` | 大括號內以逗號分隔，每項為 0x 或 0X 加兩位十六進位數字，可保留尾逗號 |
| `hex-escape` | `\x00\x41\xFF` | 連續的位元組跳脫碼，不含引號 |

二進位和八進位可在完整位元組間插入空格、Tab 或換行。若要從程式碼複製 C 風格陣列，只取大括號及其內容。遇到無法表示為 UTF-8 的資料，可轉成 `hex` 查看原始值。

```sh
printf '%s' '{0xE4, 0xB8, 0xAD,}' | agenticos --codec hex-array utf8
printf '%s' '[0,65,255]' | agenticos --codec json-bytes hex-escape
```

第一行輸出「中」。第二行輸出 `\x00\x41\xFF`。Agent 可用 `data_codec` 傳入 `{"from":"hex-array","to":"json-bytes","text":"{0x00, 0x41, 0xFF}"}`，取得 `[0,65,255]` 的文字表示。這些格式也可用於 `--transform` 的 `codec` 步驟。

## 查看 Unicode 碼位與跳脫碼

要檢查一段文字的實際組成，輸入格式選 UTF-8，輸出選「Unicode 碼位」。例如 `中🧩` 會變成 `U+4E2D U+1F9E9`。選「Unicode 跳脫」則會得到 `\u4E2D\uD83E\uDDE9`。拼圖是一個碼位，對應兩個 UTF-16 碼元。按「交換」可還原原文。

- `codepoints` 的每個碼位以 `U+` 或 `u+` 開頭，後接四至六個十六進位數字。用半形空格、Tab 或換行分隔。超過 `U+10FFFF` 或介於 `U+D800` 和 `U+DFFF` 的值會被拒絕。
- `unicode-escape` 使用連續的 `\uXXXX`，每組固定四個十六進位數字，整段前後可有半形空格、Tab 或換行。不可混入一般文字或單獨使用代理碼元。若要解析含雙引號、一般文字與跳脫碼的 JSON 字串，請選 `json-string`。

兩種格式都保留組合字元的原始順序。例如 `e` 加上組合音標會保留為 `U+0065 U+0301`，不會自動合併為 `U+00E9`。

## 命令列

依序指定來源格式、目標格式和選用的檔案路徑。省略路徑或使用 `-` 時讀取標準輸入。輸出不附加換行，適合管線和檔案重導向。

```sh
printf '%s' '中🧩' | agenticos --codec utf8 codepoints
printf '%s' 'U+4E2D U+1F9E9' | agenticos --codec codepoints unicode-escape
printf '%s' '中文' | agenticos --codec utf8 base64
agenticos --codec raw base64 image.png > image.b64
agenticos --codec base64 raw image.b64 > restored.png
printf '%s' '%E4%B8%AD' | agenticos --codec url utf8
printf '%s' 'A+B%2B' | agenticos --codec form json-string
printf '%s' '"第一行\n第二行"' | agenticos --codec json-string utf8
```

例如以下指令會先將 `foobar` 編為 `MZXW6YTBOI======`，再由校驗碼工具解碼，計算原本六個位元組的 SHA-256 和 CRC-32。

```sh
printf '%s' 'foobar' | agenticos --codec utf8 base32 | agenticos --checksums --from base32 --json
```

## Agent 呼叫

呼叫本機 MCP 的 `data_codec` 時，傳入 `{"text":"U+4E2D U+1F9E9","from":"codepoints","to":"utf8"}` 會得到 `{"text":"中🧩","bytes":7}`。Agent 轉換流程的 `codec` 步驟使用相同的 `from` 與 `to`。

用 `agenticos --find-tools '解碼 Base64' --json` 尋找 `cli:data_codec`。下列參數會回傳 `{"text":"中文","bytes":6}`。bytes 為結果文字的 UTF-8 位元組數。

```json
{"text":"5Lit5paH","from":"base64","to":"utf8"}
```

在 Agent 的本機轉換流程中使用 `{"op":"codec","from":"form","to":"json-string"}`，可將表單欄位 `A+B%2B` 轉成 `"A B+"`。

MCP 的 `data_codec` 和 `data_checksums` 也支援兩種 Base32 格式。將 `{"text":"MZXW6YTBOI======","from":"base32","to":"base32hex"}` 傳給 `data_codec`，會得到 `{"text":"CPNMUOJ1E8======","bytes":16}`。若要校驗解碼後的資料，呼叫 `data_checksums` 並傳入 `{"text":"CPNMUOJ1E8======","from":"base32hex","expected":""}`。

桌面和命令列每次輸入最多 1 MiB，Agent 文字參數最多 32 KiB。需要逐位元組保留換行的檔案請走命令列。編碼結果可逆，請勿用來保護密碼或其他機密。

## 轉換和核對 Base58

在編解碼工具選擇十六進位輸入和 Base58 輸出。輸入 `000001` 會得到 `112`，按「交換」可還原。校驗碼工具選擇 Base58 時，會對解碼後的位元組計算 SHA-256 及 CRC-32。

```sh
printf %s 000001 | agenticos --codec hex base58
printf %s 112 | agenticos --checksums --from base58 --json
agenticos --local-tool data_codec '{"text":"112","from":"base58","to":"hex"}'
```

MCP 使用 `data_codec` 轉換、`data_checksums` 校驗。管線的 `codec` 步驟也接受 `base58`。


## 轉換 UTF-16 檔案

使用 `agenticos --codec utf16le utf8 報表.txt > 報表-UTF8.txt` 讀取小端檔案。反向可用 `agenticos --codec utf8 utf16le 報表-UTF8.txt > 副本.txt`。處理大端檔案時將 `utf16le` 改為 `utf16be`。請先確認位元組順序，輸出另存新檔。轉換會保留原有的 BOM 字元和換行，不自動猜測順序或加入 BOM。

桌面、MCP 的 `data_codec` 和 `--transform` 管線使用可貼上的十六進位格式。例如 `agenticos --local-tool data_codec '{"from":"utf16le-hex","to":"utf8","text":"4100 2D4E"}'` 可還原「A中」。原始二進位格式 `utf16le` 和 `utf16be` 限命令列 `--codec` 使用。
