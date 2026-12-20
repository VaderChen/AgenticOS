# 報價單

在 AgenticOS 應用程式庫安裝「報價單」，或從 Mac App 的「本機工具」選擇報價單。桌面、命令列和本機 MCP 都使用相同的離線試算。這個工具不會送出報價或建立訂單。

## 編輯和匯出

1. 桌面版先顯示範例。可以直接修改客戶、編號、幣別和各項單價，按「＋ 新增品項」增加一列。數量支援三位小數，可用來計算工時。每個品項可以有不同折扣。減價 10% 表示打九折。
2. 在「貼入試算表或草稿 JSON」貼上資料，按「檢查並取代」。試算表不含標題，每行為品項、數量、單價及選填的減價百分比，以 Tab 分隔。貼上試算表會沿用目前的客戶和計價設定，貼上草稿會一併載入設定。如果驗證失敗，原報價會保留。
3. 按「更新報價」核對折後金額和含稅總價。修改後舊金額會清空，同時暫停複製與另存，直到重新試算成功。
4. 「複製報價」和「另存報價 TSV」都包含客戶資料、含稅設定、明細及整張報價合計。文字欄位若以公式符號或前導零開頭，會加上單引號。剪貼簿最多 16 KiB，較長的報價請另存。
5. 關閉前按「另存草稿」保存 JSON。下次把檔案內容貼到匯入區即可接續編輯。草稿和命令列使用相同格式。匯出的報價 TSV 包含標題和合計，請用草稿還原編輯內容。

## 計算方式

整張報價使用同一幣別和稅率。幣別只作標示，金額固定顯示兩位小數。請自行設定適用的稅率，未指定為零。範例的 5% 用於示範。

- 每行數量乘以單價，四捨五入到分，得到原價 base。再用該行原價乘以減價百分比，四捨五入到分，得到折扣金額 discount。折後金額 amount 等於兩者之差。
- 所有行的原價和折扣金額分別加總為 subtotal 和 discount。整單折後額等於 subtotal 減 discount。稅額 tax 在全單加總後才四捨五入到分。
- 單價未稅時，未稅額 net 等於整單折後額，稅額等於未稅額乘稅率。含稅總價 total 等於未稅額加稅額。
- 單價已含稅時，含稅總價等於整單折後額。以 5% 為例，稅額等於含稅總價乘 5 再除以 105，未稅額等於含稅總價減稅額。

範例原價 2720.00，折扣 200.00。若單價未稅，稅額 126.00，含稅總價 2646.00。勾選單價已含稅後重新算，同一組單價的含稅總價為 2520.00，其中稅額 120.00。

## 命令列與 Agent

在提供本工具的系統上可直接傳入 JSON，或用減號讀取標準輸入。

~~~sh
agenticos --sales-quote - <<'JSON'
{"customer":"杉林工作室","reference":"Q-001","currency":"TWD","tax_rate":"5","inclusive":false,"rows":"排版設計\t2.5\t800\t10\n手冊印刷\t100\t3\n裝訂\t1\t420"}
JSON
agenticos --find-tools app:office.sales-quote
agenticos --mcp --allow sales_quote
~~~

完成 MCP 初始化後，以下請求會回傳含稅總價 2100.00、未稅額 2000.00。相同的 arguments 物件可以用標準輸入傳給 agenticos --local-tool sales_quote。計算流程可用 /total 取得含稅總價。

~~~json
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sales_quote","arguments":{"request":"{\"rows\":\"設計\\t2.5\\t800\\t10\\n印刷\\t100\\t3\",\"tax_rate\":\"5\",\"inclusive\":true}"}}}
~~~

- request 為 JSON 字串，最多 64 KiB。rows 必填，最多 128 筆。品名限 1 至 64 字，customer 與 reference 選填，各限單行 64 字。currency 選填三個英文字母。
- 數量大於零，單價非負，整數部分各限九位。數量最多三位小數，單價、減價百分比和 tax_rate 最多兩位小數。百分比範圍為 0 至 100。稅率用十進位字串，inclusive 是布林值，預設為 false。
- groups 是全部有效品項數。items 每筆的 row 是原始行號，從 1 開始，略過空白行。offset 從 0 開始，limit 預設 20，範圍為 1 至 50。品名較長時會縮小 page_size 以配合 Apple 通道。將回覆的 next_offset 當作下次的 offset，直到 null。每頁摘要都代表整張報價。

## 驗證

~~~sh
cargo test --offline --lib reports::quote
cargo build --offline --bin agenticos
python3 -B tests/sales_quote_smoke.py target/debug/agenticos
node tests/sales_quote_webview_smoke.cjs target/debug/agenticos
~~~

介面測試使用 Playwright、WebKit 和 Chromium，可用 WEBKIT_BIN 與 CHROMIUM_BIN 指定執行檔。Mac 桌面測試階段為 sales-quote-a，會在隔離環境驗證單價含稅切換與兩種匯出檔案。
