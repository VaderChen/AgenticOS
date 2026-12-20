# 日曆找空檔

在日曆按「找空檔」，設定日期、每日時段和所需分鐘數。選取結果後，日曆會預填行程時間。輸入標題並按「儲存」才會新增行程。若期間日曆已變更，請重新搜尋，避免使用過期的空檔。

查詢使用本機日期及時間，涵蓋所有分類。只填 `from` 就會搜尋當天 09:00 至 18:00 之間至少 30 分鐘的空檔。可用 `to` 指定最後一天，含首尾最多 31 天。全天行程預設占用整天，可設 `ignore_all_day` 為 `true` 略過。沒有結束時間的定時行程預設占用 30 分鐘，可用 `point_minutes` 調整。

## 找時間改期

開啟有開始時間的行程，按「找時間改期」。日曆會沿用編輯中的日期和時長。未指定結束時間時，使用空檔設定中的預設占用分鐘數。搜尋時只略過這筆行程及其前後緩衝，其他行程、休息時段與時區限制照常計算。

例如將 09:00 至 10:15 的會議改到 09:30，在查詢中把開始時間設為 09:30，所需時長保留 75 分鐘。選取空檔後，編輯畫面會預填 09:30 至 10:45，保留原行程的識別碼和編輯中的標題與分類。按「儲存」才會套用。若日曆已變更，請取消編輯、重新整理後再查詢。

Agent 可先用 `calendar_query` 取得行程識別碼及日曆版本，將下方範例的兩個占位文字換成查詢結果。MCP 的 `calendar_availability` 使用相同參數，移除 `op` 後將 JSON 編碼為 `request` 字串。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","start":"09:30","end":"12:00","minutes":75,"reschedule_id":"行程識別碼","revision":"日曆版本"}' | agenticos --calendar
```

續頁與產生邀約時須保留改期參數。確定後可用 `calendar_update` 更新原行程，帶入相同版本及選定的日期、開始時間與 `suggested_end` 作為結束時間。

## 依所需時間分段

預設每段空檔顯示一次。勾選「依所需時間分段」後，日曆會從最早可用的時間起，依所需分鐘數列出不重疊的候選時段。例如 10:00 至 12:00 有空，所需時間是 30 分鐘，便能選 10:00、10:30、11:00 或 11:30。勾選多筆後，可一併複製成邀約。點選其中一筆可預填單筆行程。

每段的開始時間都會向上對齊指定刻度。例如從 09:05 到 12:00 有空，所需時間為 45 分鐘、對齊刻度為 30 分鐘，就會列出 09:30 至 10:15 和 10:30 至 11:15。剩餘時間不足以從 11:30 開始排滿 45 分鐘，因此不列入。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","start":"09:05","end":"12:00","minutes":45,"align_minutes":30,"fixed_slots":true}' | agenticos --calendar
```

CLI 與 MCP 的 `fixed_slots` 預設關閉。開啟時會先計算各日忙碌時段、緩衝、每日排除時段及跨時區限制。若同時開啟 `common_only`，會先求出各日共同空檔再分段。每筆結果的 `end` 等於 `suggested_end`，`minutes` 等於所需分鐘數。翻頁或產生邀約時，請保留 `fixed_slots` 與其他查詢條件。

## 列出每個可用起點

想讓與會者從多個開始時間中擇一，請先勾選「依所需時間分段」，再勾選「列出每個可用起點」。例如 09:00 到 10:00 有空，會議需 30 分鐘，開始時間對齊 15 分鐘，就會列出 09:00–09:30、09:15–09:45、09:30–10:00。候選時間可以互相重疊，每個選項仍須完整落在空檔內。複製邀約不會建立行程。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","start":"09:00","end":"10:00","minutes":30,"align_minutes":15,"fixed_slots":true,"all_starts":true}' | agenticos --calendar
```

CLI 與本機 MCP 的 `calendar_availability` 接受相同查詢條件。`all_starts` 預設關閉，開啟時須搭配 `fixed_slots:true`。未指定 `align_minutes` 時每分鐘列出一個可用起點。翻頁及產生邀約時請沿用兩項設定、原查詢條件及版本。取消「依所需時間分段」會一併關閉此選項。

## 排除指定日期或時段

可在「找空檔」排除單日休假，取消勾選全天則可填入臨時外出的起迄時間。最多 31 筆，日期須在搜尋範圍內，以日曆時區為準。全天排除會從共同日期移除該日，若全部排除就沒有結果。局部排除只占用當天指定時間，不額外加緩衝。翻頁與邀約沿用這些條件，重新開啟搜尋時清空，不會寫入日曆。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-02","exceptions":[{"date":"2028-02-29"},{"date":"2028-03-01","start":"10:00","end":"11:00"}]}' | agenticos --calendar
```

## 指定星期

在「找空檔」點選星期按鈕即可加入或排除當天，至少保留一天。勾選「只查週一至週五」可快速選取平日，取消勾選可恢復整週。查詢仍會計入前一天跨午夜的行程與緩衝。

CLI 和 MCP 的 `weekdays` 使用週一到週日對應的 1 至 7，數字不可重複。省略時預設查整週。使用自訂星期時請勿同時啟用 `weekdays_only`。以下範例查詢每週二、四下午至少一小時的空檔。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-14","weekdays":[2,4],"start":"13:00","end":"17:00","minutes":60}' | agenticos --calendar
```

## 找出各日共同空檔

若要安排固定時間的例會，可選日期範圍和星期，再勾選「只顯示各日共同空檔」。例如週二上午忙到 10 點、週四從 11 點開始忙，兩天上午都能使用的時段便是 10 點到 11 點。每段時間只顯示一次。先選「預填行程日期」，再點時段，確認後儲存單筆行程。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-09","weekdays":[2,4],"common_only":true,"start":"09:00","end":"12:00","minutes":45}' | agenticos --calendar
```

CLI 與 MCP 的 `common_only` 預設關閉。開啟後，`common_dates` 列出實際納入查詢的日期，`slots` 中的 `date` 為第一天。每個時段在清單內的所有日期都可用。若其中一天有全天行程，預設沒有共同空檔。緩衝、對齊、每日排除時段與分頁規則維持相同。

## 跨時區會議

選擇「新增跨時區工作時段」，輸入城市或 IANA 時區，例如「東京」或 `Asia/Tokyo`，再填對方當地的上班與下班時間。每新增一列就多一個必須同時滿足的條件，最多 12 列。預設排除對方當地的週六和週日，可逐列勾選「含當地週末」。本機的星期篩選仍按日曆日期計算。移除所有列就恢復一般查詢。

結果顯示在日曆的時區，邀約也會附上時區名稱。系統只比對本機日曆與指定的工作時間，不讀取其他人的行程。工作時段須在當地同一天內。跨時區查詢會排除日曆時區因夏令時間跳過或重複的時間，避免預填有歧義的開始或結束時間。

例如，想在倫敦和紐約都上班時開一小時的會，日曆採 UTC，便可執行下列查詢。

```sh
echo '{"op":"calendar_availability","from":"2028-03-13","minutes":60,"meeting":{"calendar_zone":"UTC","participants":[{"zone":"Europe/London","start":"09:00","end":"17:00"},{"zone":"America/New_York","start":"09:00","end":"17:00"}]}}' | agenticos --calendar
```

本機 MCP 工具 `calendar_availability` 的 `request` 傳入相同 JSON 字串並省略 `op`。請將 `calendar_zone` 設為行程原本使用的時區。可在個別參與者加上 `"weekends":true`。若搭配 `common_only`，每個日期會先按當天的實際時差換算再取交集。

## 保留會議間隔

「找空檔」可分別設定既有行程開始前與結束後的緩衝。若上一場 10:15 結束，下一場 12:00 開始，行程前留 15 分鐘、行程後留 5 分鐘，不對齊時可使用 10:20 至 11:45。行程後欄位留白代表沿用行程前的設定，填入 0 則不保留行程後緩衝。變更條件會清除上次選取的時段與邀約預覽。

CLI 與 MCP 可使用共同預設值，再單獨覆寫其中一邊。下列兩種查詢的緩衝相同。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","buffer_before_minutes":15,"buffer_after_minutes":5}' | agenticos --calendar
agenticos --local-tool calendar_availability '{"request":"{\"from\":\"2028-02-29\",\"buffer_minutes\":15,\"buffer_after_minutes\":5}"}'
```

若上一場會議 10:15 結束，下一場 12:00 開始，前後各留 10 分鐘、開始時間對齊 30 分鐘，會顯示 10:30 至 11:50 共 80 分鐘。若需要 45 分鐘，點入後預填 10:30 至 11:15，按儲存才會寫入。

| 選項 | CLI 與 MCP 參數 | 規則 |
| --- | --- | --- |
| 行程前緩衝 | `buffer_before_minutes` | 既有定時行程開始前保留 0 至 1440 分鐘，省略時沿用 `buffer_minutes`。 |
| 行程後緩衝 | `buffer_after_minutes` | 既有定時行程結束後保留 0 至 1440 分鐘，省略時沿用 `buffer_minutes`。 |
| 共用緩衝 | `buffer_minutes` | 每個定時行程前後各保留 0 至 1440 分鐘，預設為 0。全天行程不另加緩衝。 |
| 開始時間對齊 | `align_minutes` | 向上對齊每小時的 5、10、15、20、30 或 60 分鐘刻度。預設為 1，保留分鐘精度。 |
| 只查週一至週五 | `weekdays_only` | 設為 `true` 排除週六與週日，預設為 `false`。不會自動排除國定假日。 |

跨午夜的占用時間也會列入計算。例如前一天 23:50 有未填結束時間的行程，預設占用至查詢日 00:20。若再設 10 分鐘緩衝，最早可從 00:30 開始。查詢範圍以外的行程也會影響首尾兩天。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-06","minutes":45,"buffer_minutes":10,"align_minutes":30,"weekdays_only":true}' | agenticos --calendar
```

## 按星期排除時段

在「找空檔」按「＋ 排除時段」，預填午休 12:00 至 13:00。每段預設選取整週。點選星期按鈕可取消或重新選取，至少保留一天。可修改時間、再加一段，或按 × 移除。這些時段只影響空檔查詢，不會寫入日曆。

例如要在工作日找一小時開會，避開每天午休與每週二、四下午接送時間，可在 CLI 或 MCP 的 `calendar_availability` 要求中提供 `breaks`。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-06","weekdays_only":true,"minutes":60,"breaks":[{"start":"12:00","end":"13:00"},{"start":"16:00","end":"16:30","weekdays":[2,4]}]}' | agenticos --calendar
```

每次查詢最多設定 8 段。每段的 `weekdays` 採用日曆時區，週一至週日為 1 到 7，不可重複，省略時每天生效。最外層的 `weekdays` 仍決定查詢哪些日期。每段的結束時間須晚於同日開始時間。超出查詢時段的部分會略過，重疊時段會合併。行程緩衝只套用於日曆中的定時行程，排除時段結束後仍會依設定對齊開始時間。

## CLI 和本機 MCP

以下範例搜尋兩天內可安排 45 分鐘會議的時段。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-01","minutes":45}' | agenticos --calendar
```

MCP 工具 `calendar_availability` 的 `request` 參數是 JSON 字串。也可以在終端機直接呼叫同一工具。

```sh
agenticos --local-tool calendar_availability '{"request":"{\"from\":\"2028-02-29\",\"to\":\"2028-03-01\",\"minutes\":45}"}'
```

未開啟分段時，每個 `slots` 項目列出日期、開始時間、整段空檔的終點與長度。若 `time` 為 10:15、`end` 為 12:00，則 `minutes` 為 105。安排 45 分鐘時請用 `suggested_end` 的 11:00 作為行程結束時間。

查詢不回傳行程標題。每頁最多 12 筆。若 `next_offset` 有值，保留原條件與回傳的 `revision`，用該值作為 `offset` 續查。只有在使用者要求新增時才呼叫 `calendar_create`，並帶入相同的 `revision`。若版本已變更，請重新查詢並確認時段。

## 複製會議邀約

在「找空檔」查詢後，勾選結果左側的方框，可跨頁選取最多 12 個候選時段。按「複製邀約文字」後，可將文字貼到郵件或對話。點選時段本身仍會預填行程。查詢共同空檔時，所有勾選項目使用「預填行程日期」目前選取的日期。

邀約只列出勾選的日期、開始與建議結束時間，以自己的當地時間表示。例如 10 時到 12 時有空、會議需要 30 分鐘，邀約只列 10:00–10:30。複製前會再次核對日曆版本。如果日曆已變更，請重新搜尋。複製不會寄信，也不會保留時段。

### CLI 與本機 MCP

先查詢 `calendar_availability`。保留原條件和回傳的 `revision`，移除 `offset`，再加入 `proposal`。下例假設查詢結果中有 09:00 開始的空檔。請將版本字串及時間換成實際查詢值。

```json
{
  "op": "calendar_availability",
  "from": "2028-02-29",
  "minutes": 30,
  "revision": "前一次查詢回傳的版本",
  "proposal": {
    "locale": "zh-TW",
    "times": [{"date": "2028-02-29", "time": "09:00", "end": "09:30"}]
  }
}
```

用 `agenticos --calendar` 從標準輸入讀取以上 JSON。MCP 使用相同工具，將除去 `op` 的 JSON 字串放進 `request`。每筆 `end` 填原結果的 `suggested_end`。共同空檔可選 `common_dates` 內的日期。語言可用 `zh-TW`、`en`、`ja`、`ko`。回傳的 `draft` 包含空白收件者、主旨及純文字正文，另附 `uri` 郵件連結和 `revision`。日曆版本不符時回傳 `calendar_changed`。

## 將已排定的行程整理成郵件

在日曆下方按「行程摘要」，選擇當日或當月。清單沿用搜尋、分類與重疊篩選，預設不勾選。選取 1 至 12 筆後按「預覽」，確認後按「複製內文」即可貼到郵件或對話。切換日期範圍會清空選取。複製前若日曆有變更，請關閉摘要、重新整理再選取。

摘要按日期和時間排列，全天行程排在同日最前面。時間沿用日曆的當地時間，未指定結束時間的行程只列開始時間。預覽和複製都不會寄信。

### CLI 與本機 MCP

先透過 `agenticos --calendar` 查詢 `{"op":"calendar_query","from":"2028-02-01","to":"2028-02-29"}`，保留回傳的 `revision` 和要列出的行程 `id`。將以下範例的版本與識別碼換成查詢值後，再從標準輸入傳給同一指令。

```json
{
  "op": "calendar_query",
  "from": "2028-02-01",
  "to": "2028-02-29",
  "revision": "日曆版本",
  "summary": {"locale": "zh-TW", "ids": ["第一筆識別碼", "第二筆識別碼"]}
}
```

MCP 使用 `calendar_query`，將移除 `op` 的 JSON 編碼成 `request` 字串。可跨頁選取同一查詢結果中的行程，整理時移除 `offset`。支援 `zh-TW`、`en`、`ja`、`ko`。回傳 `draft` 的收件者為空，另有主旨與完整內文。編碼後超過 4095 位元組時 `uri` 為 `null`。版本過期會回傳 `calendar_changed`，不會產生草稿。

## 重複新增行程

按「新增行程」或「複製行程」，在「重複」選擇每天、每週、每兩週或每月，再填寫包含首次在內的總次數（2 至 52）。預設不重複。各筆保留相同的本地時間、結束時間、分類與全天設定。每月從原始日期計算，例如 2028 年 1 月 31 日開始的三次行程依序落在 1 月 31 日、2 月 29 日和 3 月 31 日。

按「儲存」後，每筆都有獨立識別碼。修改或刪除其中一筆不會影響其他日期。重疊的行程仍會排入，可用「只看重疊」檢查。若日曆已更新、日期超出範圍或新增後超過 2,048 筆，整批都不會寫入。

先用 `calendar_query` 取得最新 `revision`，再以 `calendar_create` 建立行程。例如每兩週一次，共四次。

```sh
echo '{"op":"calendar_create","revision":"日曆版本","event":{"title":"進度會議","date":"2028-01-31","time":"09:00","end":"09:30","category":2},"repeat":{"frequency":"biweekly","count":4}}' | agenticos --calendar
```

本機 MCP 的 `calendar_create` 使用相同參數，移除 `op` 後編碼為 `request` 字串。`frequency` 可填 `daily`、`weekly`、`biweekly` 或 `monthly`。`repeat` 也可與 `copy_from` 搭配。成功時 `event` 是首筆，`created` 按日期列出每筆的 `id` 和 `date`，`revision` 是整批寫入後的版本。

## 複製行程

開啟行程後按「複製行程」，日曆會把目前表單內容帶到一週後的同一天，保留分類、全天設定或起訖時間。可以再改日期或標題。按「儲存」才會新增一筆獨立行程，按「取消」則放棄副本。原行程不會變更。若日曆已更新，請取消、重新整理，再從最新行程複製。

CLI 與 MCP 可用 `calendar_query` 取得來源行程的 `id` 及日曆的 `revision`，再用 `calendar_create` 指定目標日期。將以下範例中的版本和識別碼換成實際查詢值。

```sh
echo '{"op":"calendar_create","revision":"日曆版本","copy_from":{"id":"來源行程識別碼","date":"2028-03-07"}}' | agenticos --calendar
```

MCP 使用同名工具，將移除 `op` 的 JSON 編碼成 `request` 字串。使用 `copy_from` 時不另傳頂層 `id` 或 `event`。版本過期會回傳 `calendar_changed`，不會新增行程。

## 匯出 iCalendar 行程檔

開啟「行程摘要」，選擇當日或當月，勾選 1 至 12 筆行程，按「匯出 .ics」。在系統存檔視窗選擇目錄和新檔名。日曆只匯出勾選的行程，保留原有資料，不會寄出邀請。取消後可以繼續調整勾選內容。如果檔名已存在，請另取新名稱。若日曆版本變動，重新整理後再勾選。

日曆以本地日期和時間保存行程。匯出預設採用 [RFC 5545 的浮動時間](https://www.rfc-editor.org/rfc/rfc5545.html#section-3.3.5)。例如台北 09:00 的會議，收件人在東京匯入時同樣看到 09:00。跨時區約定同一時刻時，可在匯出時指定行程的原始時區。選擇 `Asia/Taipei` 後，台北 09:00 的會議會轉成 UTC，東京的收件人會看到 10:00。夏令時間結束若出現兩個相同的時間，請選擇第一次或第二次出現。全天行程使用日期，只有開始時間的行程不會自動加上預設時長。檔案保留標題、日期、時間和穩定的行程識別碼，略過本機顏色分類。

先讀取本機日曆，從結果取得 `revision` 及所選行程的 `id`。

```sh
printf '%s' '{"op":"calendar_query","from":"2028-02-29","to":"2028-03-01"}' | agenticos --calendar
```

以查詢結果替換範例中的版本和識別碼。保留原查詢篩選，移除分頁欄位，加入 `icalendar.ids`。下列指令建立新檔，成功時回傳 `saved` 和 `count`。省略檔名時，標準輸出直接提供 UTF-8 的 iCalendar 內容。

```sh
printf '%s' '{"from":"2028-02-29","to":"2028-03-01","revision":"版本","icalendar":{"ids":["識別碼"]}}' | agenticos --calendar-ics "$PWD/Calendar.ics"
```

若要固定時刻，在 `icalendar` 物件加入 `"calendar_zone":"Asia/Taipei"`。時間重複時，加入 `"fold":"earlier"` 或 `"fold":"later"` 指定第一次或第二次。當地跳過的時間無法匯出，請先調整行程。

Agent 可透過本機 MCP 的 `calendar_query` 呼叫相同功能，把上述 JSON 編碼為 `request` 字串。回覆的 `icalendar` 欄位為完整日曆文字，另附 `count` 和 `revision`。MCP 查詢不寫入檔案。重複識別碼、超出篩選範圍的行程、同時指定 `summary` 或分頁續查均會被拒絕。

## 匯入 iCalendar

按「匯入 .ics」選取本機檔案或貼上日曆文字。設定顯示時區與分類後，先預覽再勾選要匯入的行程。重複項目不可勾選，時間重疊的行程預設不勾選。只新增行程，不會發送邀請或覆蓋舊資料。

支援 [RFC 5545](https://www.rfc-editor.org/rfc/rfc5545) 的單日全天行程、浮動時間、UTC 和具時區的日期時間。每次最多 64 KiB、128 筆。跨日、循環、已取消、指定 DURATION、非零秒數、夏令時間歧義或無法辨識的時區等情況，請查看預覽中的略過原因。

以下指令從本機檔案取得預覽。只要讀取原文可把 `preview` 改成 `read`，不必傳入 JSON。

```sh
printf '%s' '{"calendar_zone":"Asia/Taipei","category":2}' | agenticos --calendar-import preview "$PWD/Calendar.ics"
```

寫入時使用相同檔案和選項，加上預覽回傳的 `revision`、`preview`，以及要匯入的 `rows[].index` 清單。索引從 1 起算，只能指定狀態為 `ready` 的項目。來源、選項或日曆有變動時請重新預覽。

```sh
printf '%s' '{"calendar_zone":"Asia/Taipei","category":2,"revision":"日曆版本","preview":"預覽識別碼","indices":[1]}' | agenticos --calendar-import apply "$PWD/Calendar.ics"
```

Agent 可呼叫本機 MCP 的 `calendar_import_preview` 和 `calendar_import`。將相同參數加上存放 UTF-8 日曆原文的 `icalendar` 欄位，整個 JSON 物件編碼成 `request` 字串。寫入前先確認預覽結果及選取範圍。
