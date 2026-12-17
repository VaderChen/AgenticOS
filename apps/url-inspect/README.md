# 網址檢視器

從應用程式庫的開發分類開啟。貼上完整 HTTP 或 HTTPS 網址後，可檢視來源、路徑、片段和查詢參數。取消勾選可移除單一欄位。按「還原全部」復原，按「複製」取得結果。解析與編輯都在本機進行，不會造訪輸入的網址。

同名欄位分開列出。畫面依表單規則將加號顯示為空格，結果保留未變更欄位的原始編碼與順序。「移除追蹤參數」依解碼後的欄位名比對，忽略英文字母大小寫，包含以 `utm_` 開頭的名稱及 `gclid`、`dclid`、`fbclid`、`msclkid`。移除這些欄位仍可能留下個人資訊。修改簽名網址也可能使連結失效。

## CLI 和 MCP

```sh
agenticos --url-inspect '{"url":"https://example.org/?tag=A&tag=B&utm_source=mail#list","remove":[1],"remove_tracking":true}'
agenticos --local-tool url_inspect '{"request":"{\"url\":\"https://example.org/?a=1\"}"}'
```

第一個範例的 `output` 為 `https://example.org/?tag=B#list`。用 `--url-inspect -` 可從標準輸入讀取 JSON。MCP 工具 `url_inspect` 接受相同的 `request` 字串。網址上限 4095 位元組，最多 128 個欄位。選填的 `remove` 使用從 1 開始的位置，含空欄位。可在表格直接編輯值，或使用 `replace` 指定位置與新值，例如 `[{"index":2,"value":"新值"}]`。同一位置不可重複編輯或同時移除。`remove_fragment` 可移除網址片段。未變更時保留原始網址。結果含參數值，請勿將含有憑證的網址交給 Agent。

## 新增查詢參數

按「＋ 新增參數」輸入名稱和值。名稱必填，值可留空。同名參數會依輸入順序加在原參數之後、網址片段之前。按該列的「×」可刪除新增的參數。「還原全部」會清除新增項目並復原原始網址。編輯時請輸入原文，例如輸入 `A+B` 會得到 `A%2BB`，輸入 `A B` 則得到 `A+B`。

CLI 和 MCP 可用 `append` 傳入依序排列的名稱和值。下例的結果是 `https://example.org/?tag=%2f&tag=A%2BB&note=#list`。

```sh
agenticos --url-inspect '{"url":"https://example.org/?tag=%2f#list","append":[{"key":"tag","value":"A+B"},{"key":"note","value":""}]}'
```

`parameters` 仍列出原始欄位，`remove` 與 `replace` 的位置也以原始欄位為準。新增欄位會出現在 `output`。使用 `remove_tracking` 時，新增的追蹤參數也會被過濾。原始欄位、新增清單及輸出欄位各自最多 128 筆。若原本已滿，可先移除不需要的欄位再新增。

## 解析相對網址

按「基準網址」後，在上方填入完整頁面網址，下方貼上頁面中的連結。若基準網址代表目錄，請保留結尾的斜線。再次按「基準網址」會隱藏並停用這個欄位。「清除」會清空兩個欄位。修改任一網址都會重設參數編輯。

例如基準網址為 `https://example.org/docs/guide/index.html?lang=zh#old` 時，各種寫法的結果如下。

| 連結 | 結果 |
| --- | --- |
| `../api` | `https://example.org/docs/api` |
| `/images/logo.svg` | `https://example.org/images/logo.svg` |
| `?lang=ja` | `https://example.org/docs/guide/index.html?lang=ja` |
| `#help` | `https://example.org/docs/guide/index.html?lang=zh#help` |
| `//cdn.example.org/a` | `https://cdn.example.org/a` |

CLI 與 MCP 的 `request` 可加上 `base`。基準網址和解析結果均須是沒有帳密的 HTTP 或 HTTPS 網址。完整網址會沿用自己的來源。相對路徑會依網址規則正規化，查詢及片段保留原始編碼。若連結以兩條斜線開頭，來源可能改變，請核對畫面上的「來源」。

```sh
agenticos --url-inspect '{"base":"https://example.org/docs/guide/index.html","url":"../api?tag=%2b&tag=2&utm_source=mail#新","remove_tracking":true,"replace":[{"index":2,"value":"x+y"}]}'
```

範例輸出為 `https://example.org/docs/api?tag=%2b&tag=x%2By#新`。移除及編輯使用解析後、尚未篩選的欄位順序。
