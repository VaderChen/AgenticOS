# 費用報銷

從 AgenticOS 應用程式庫安裝「費用報銷」，或在 Mac 的「本機工具」選取同名工具。資料留在本機。這項工具協助核對資料，不會送出申請、查驗憑證真偽或轉帳。

## 核對費用

1. 在桌面修改範例，填入申請人、專案、幣別及已領預支款。沒有預支款時填 0。每張報銷單只使用一種幣別。
2. 按「＋ 新增費用」填寫日期、用途、金額與付款人。若公司已付款，選「公司已付」。缺少憑證編號時先留白。
3. 按「待補憑證」跳到下一筆空白編號。按「核對金額」重新計算。編輯期間會清空上次的結果並暫停匯出。
4. 可「複製明細」或「另存報銷單 TSV」。要保留可繼續編輯的資料，請在關閉前「另存草稿」。下次展開「貼入試算表或草稿 JSON」，貼入草稿內容後按「檢查並取代」。匯入成功才會取代目前的單據。

貼入試算表時，請依序提供日期、用途、金額、付款人與選填的憑證編號，不含標題，每欄用 Tab 分隔。付款人請填 personal 或 company。這會沿用現有申請人、專案、幣別與預支款。匯出的 TSV 含本地化的標題及結算結果，請使用 JSON 草稿還原表單。剪貼簿最多 16 KiB，較長的明細請另存檔案。

## 結算方式

- 公司已付的費用會列入費用總額，不列入應補給個人的金額。沒有憑證的公司支出仍列入缺件筆數。
- 個人代墊款有憑證編號才算可核銷，未填編號的部分單獨列為待補代墊款。請依實際單據補齊後再確認差額。
- 可核銷金額減去預支款，若有餘額則列為應補給個人的金額，若不足則列為應繳回公司的金額。金額一律以分加總，不做換匯。
- 範例中車票 650 元有憑證，住宿 1800 元由公司支付，計程車 180 元待補。扣掉預支款 500 元，暫計補給個人 150 元。補上計程車憑證後應補 330 元。

## 命令列與 Agent

~~~sh
agenticos --expense-claim - <<'JSON'
{"claimant":"小林","project":"展場勘查","currency":"TWD","advance":"500","rows":"2028-02-29\t高鐵車票\t650\tpersonal\tA-001\n2028-02-29\t住宿\t1800\tcompany\tH-007\n2028-03-01\t計程車\t180\tpersonal"}
JSON
agenticos --find-tools app:office.expense-claim
agenticos --mcp --allow expense_claim
~~~

也可直接把 JSON 傳給 agenticos --expense-claim。MCP 初始化後可送出以下請求，得到 due 為 150.00。將 arguments 物件傳給 agenticos --local-tool expense_claim 的標準輸入可得到相同結果。

~~~json
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"expense_claim","arguments":{"request":"{\"advance\":\"500\",\"rows\":\"2028-02-29\\t車票\\t650\\tpersonal\\tA-001\"}"}}}
~~~

- request 是至多 64 KiB 的 JSON 字串。rows 必填，最多 128 筆，跳過空白行。日期格式為 YYYY-MM-DD。金額大於零，advance 可省略，預設為零。兩者都使用十進位文字，最多九位整數及兩位小數。
- 用途必填。申請人 claimant、專案 project 與憑證編號可省略。這些欄位各限單行 64 字。憑證編號在整張單內必須唯一，比對時會去除首尾空白並忽略 ASCII 英文字母大小寫。currency 選填三個英文字母。
- total 是費用總額，company 是公司已付，personal 是個人代墊。個人款分為 eligible 可核銷和 pending 待補。流程可讀取 /due 與 /refund 分別取得應補款及應繳回款。missing 是兩類付款人的缺件總筆數。
- groups 為整單筆數，items 保留原始行號 row，從 1 開始。status 為 company、eligible 或 pending。若要列出所有缺件，請檢查 receipt 是否為空字串。
- offset 從 0 起，limit 預設 20，範圍 1 至 50。若明細較長，工具會自動縮小 page_size。將 next_offset 帶入下一次查詢，直到回傳 null。每一頁都提供整張單的摘要。

## 驗證

~~~sh
cargo test --offline --lib reports::claim
cargo build --offline --bin agenticos
python3 -B tests/expense_claim_smoke.py target/debug/agenticos
node tests/expense_claim_webview_smoke.cjs target/debug/agenticos
~~~

瀏覽器測試需要 Playwright、WebKit 和 Chromium。可以用 WEBKIT_BIN 和 CHROMIUM_BIN 指定瀏覽器。Mac App 的隔離測試階段為 expense-claim-a，會從應用程式庫安裝、開啟、補登憑證並另存 TSV 及 JSON。
