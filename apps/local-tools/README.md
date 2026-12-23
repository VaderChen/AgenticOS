# 本機工具與全系統 MCP

[環境設定比對](../env-compare/README.md) 提供 `--env-compare` 與本機 MCP 工具 `env_compare`，檢查兩份 `.env` 的差異、重複名稱和目標空值。報表只列出名稱、行號、狀態及統計。

[預算執行分析](../budget/README.md) 提供命令列 `--budget-report`、本機 MCP 工具 `budget_report` 與工作範本 `budget-review`，可合併同名項目並篩選超支明細。

「開發」中的 [Agent 流程工作台](../flow-studio/README.md) 可將表格比對、雙表對帳、模型用量和計算範例改成可重用的純計算流程。用 `--local-tool --calculate-flow --template flow.json` 分開傳入資料，或將完整請求交給 MCP 工具 `desktop.calculate_flow`。加上 `"profile":true` 可查看每步耗時及含續頁的呼叫次數。使用 [`when` 條件執行](../flow-studio/README.md#依條件執行步驟) 可依輸入或先前結果決定是否呼叫工具。成功報告或各成功列的 `skipped` 會列出略過的步驟索引。

「開發」分類的 [Agent 工作範本](../agent-workflows/README.md) 可搜尋本機範本、檢查參數、預覽提示與執行唯讀工具。可用 `agenticos --local-tool --prompts` 取得同一份清單，每項的 `_meta["agenticos/tools"]` 列出依序使用的工具，包含重複步驟。

在應用程式庫的「生產力」開啟文字統計，在「開發」開啟文字比對、正規表示式測試、時間戳轉換、UUID 工具和校驗碼工具，在「工具程式」開啟單位換算。這些工具都在本機運算。

時間戳轉換可輸入 Unix 秒、毫秒、微秒、奈秒、含時區的 RFC 3339、ISO 週日期或年序日。週日期的最後一位從星期一的 1 算到星期日的 7。年序日從 001 起算。兩者都以 UTC 午夜換算。舉例來說，2021 年 1 月 1 日是星期五，仍屬於 2020 年最後一週，因此 `2020-W53-5` 與 `2021-001` 表示同一天。含時區的時間會先換成 UTC 再計算日期。

選擇系統時區或世界時鐘的城市，可並列 UTC 和當地時間。當地時間會顯示該日期的 UTC 時差，ISO 週日期與年序日仍以 UTC 計算。Agent 可用 `timestamp_zoned` 傳入城市名稱或 IANA 時區。例如紐約進入夏令時間後，以下指令的 `local` 欄位為 `2024-03-10T03:00:00.000-04:00`。

```sh
agenticos --local-tool timestamp_zoned '{"text":"2024-03-10T07:00:00Z","from":"rfc3339","zone":"America/New_York"}'
```

用 `timestamp_convert` 檢查日誌時，將整數時間戳以字串傳入。微秒用 `us`，奈秒用 `ns`。下例的結果是 `1969-12-31T23:59:59.999999999Z`。

```sh
agenticos --local-tool timestamp_convert '{"from":"ns","text":"-1"}'
```

輸入微秒、奈秒或含非零毫秒以下數值的 RFC 3339 時，工具會以十進位字串傳回 `seconds`、`milliseconds`、`microseconds`、`nanoseconds`。其他格式沿用秒、毫秒的數值欄位。桌面「現在」讀取的時間精度為毫秒，顯示為微秒或奈秒時以零補足。

## Agent Harness 模式

在「AI 供應商」頂部選擇「標準模式」或「自由發揮」。此偏好由所有供應商共用，下次提問時生效。標準模式沿用既有提示、工具推薦及檢查流程。

自由發揮只提供運作環境、語系、上下文上限及工具目錄。模型可直接回答，或以 `desktop.list_tools` 瀏覽、以 `desktop.find_tools` 查詢工具及參數。此模式不自動加入全域記憶或依問題預選工具。每次請求的環境描述、對話、工具結果及工具定義合計上限為 512 KB（524,288 位元組，以 Harness 的 UTF-8 JSON 計算）。模型本身的容量、系統權限、操作確認與執行資源限制仍適用。

在安裝站台以管理員身分執行下列指令可查詢或切換模式。一般使用者及 MCP 可透過 `provider_profile` 讀取 `harness` 欄位。

```sh
agenticos --provider-setup harness installed
agenticos --provider-setup harness installed free-hand
agenticos --provider-setup harness installed standard
```

## 單價比較與混搭採買

開啟「單價比較」，輸入同類商品的售價、容量、組內件數與折扣。填入需求量後，「最佳購買組合」會列出每種包裝要買幾組、總價、相對於只買一種包裝省下的金額和多買的量。商品編號對應上方輸入順序。複製表格也會包含採買明細。

例如需要 2 公斤，500 克小包裝每包 55 元，1.5 公斤家庭號原價 140 元、打九折。各買一包共 181 元，比買四包小包裝省 39 元。

```sh
agenticos --unit-price '{"target":"2000","items":[{"name":"小包裝","price":"55","quantity":"500","unit":"g"},{"name":"家庭號","price":"140","quantity":"1.5","unit":"kg","discount":"10"}]}'
```

MCP `compare_unit_prices` 的 `request` 接受相同 JSON 字串。需求量以 g、ml、m 或 pcs 輸入。每種商品可重複購買整組，每組折後金額四捨五入到分。同價時依次選剩餘量較少、總組數較少的方案。

未填需求量時只比較單價。填入後，`order.best` 表示只買一種包裝的最低價，`basket.status` 為 `optimal` 時，`basket.items` 列出採買明細。為控制記憶體與計算時間，試算以小於需求量的各包裝總量之最大公因數為一步，需求超過 20,000 步時回傳 `basket.status` 為 `limit`，仍保留每種包裝獨立購買的結果。

## 清單核對

在「生產力」開啟「清單核對」，將兩份試算表貼入 A、B。若 A 的前兩欄是訂單號、品號，B 的順序相反，欄號分別填 `1,2` 和 `2,1`。勾選有標題的清單，可用「數量不同」找出缺漏或重複的組合。複製結果會保留各欄。

```sh
agenticos --compare-lists --files 訂單.tsv 出貨.tsv '{"left_columns":[1,2],"right_columns":[2,1],"left_header":true,"right_header":true,"filter":"different"}'
```

MCP `compare_lists` 的 `request` 是 JSON 字串，將兩份文字放入 `left`、`right`，其餘選項同上。兩側各指定 1 到 8 個不重複的欄號，數目須相同。每組合計上限為 1024 位元組，包含分欄 Tab。任一指定欄為空白時略過該列，缺欄時回報錯誤。多欄結果的 `parts` 依指定順序列出各欄原值，`counts` 與 `lines` 分別顯示兩側筆數和前八個來源列號。

## 用途搜尋

桌面工具目錄、Agent 和 `--find-tools` 共用排序。查詢可同時寫出動作和對象，兩者之間可以穿插其他文字。搜尋只會列出工具，不會執行操作。

```sh
agenticos --find-tools '移除照片檔名的前綴' --limit 3
agenticos --find-tools 'Git 歷史排除合併' --limit 3
agenticos --find-tools '東京和倫敦什麼時候能開會' --limit 3
agenticos --find-tools '預覽簡報物件交換位置' --limit 3
agenticos --find-tools '找出兩份訂單裡重複的品號' --limit 1
agenticos --find-tools '重開剛才關閉的檔案管理員分頁' --limit 1
agenticos --find-tools '把終端機第三個分頁移到第一個' --limit 1
agenticos --find-tools '幫我核對下載的 ISO 跟 SHA256SUMS' --limit 1
```

清單核對工具接收貼上的文字。Linux 桌面另提供分頁操作和檔案校驗工具。查詢分頁時請指明檔案管理員或終端機。重開檔案管理員分頁需要先前關閉時取得的 `closed_tab_id`。終端機的 `terminal_reopen_status` 只查詢可還原的分頁數與剩餘空間。

批次改名先找 `host_rename_preview`。簡報排列可加「預覽」、「另存」或「寫回」指定操作。要查一個確定的工具，使用完整識別碼，例如 `cli.host_rename_preview`。若它不存在或無法使用，精確查詢會回傳空清單。

### 重複搜尋的記憶體與效能

桌面 Agent 與持續執行的 MCP 可以重用同一個工具目錄。第一次自然語言查詢時，搜尋器同步記錄各工具的多語別名前綴。後續查詢會同時檢查保留空白與合併空白的文字，只有確定沒有共同前綴時，才略過該工具的別名比對。前綴相同仍要核對完整詞彙。索引不保存使用者查詢或工具搜尋結果，名稱、描述、用途、參數和權限仍按當次請求判斷。重新啟動 CLI 行程會重新建立索引。

在 macOS ARM64 以本機目錄的 133 個 CLI 工具和 34 個桌面工具測試搜尋函式。使用相同的 40 個中、英、日、韓查詢，最多取 32 筆，交替執行新舊版各十輪。首次搜尋每次使用新建的工具集合，重複搜尋則在同一集合預熱後循環 20 次。表列各輪每筆平均耗時的中位數。

| 搜尋階段 | 修改前 | 修改後 |
| --- | ---: | ---: |
| 首次搜尋 | 535.15 微秒 | 537.31 微秒 |
| 重複搜尋 | 294.29 微秒 | 206.29 微秒 |

每個工具的前綴表為 256 位元，連同初始化狀態和對齊，在這次量測的 64 位元環境每個工具多用 40 位元組，167 個工具共增加 6,680 位元組。這是搜尋函式的量測，不包含程式啟動、MCP 傳輸、外部能力探測或模型回覆。

## 排版與角度換算

「長度」可換算印刷點數 `pt`、派卡 `pc` 與 CSS 像素 `csspx`。1 英吋等於 72 點、6 派卡或 96 CSS 像素。CSS 像素是版面單位，實際螢幕像素數取決於顯示縮放。

「角度」可在度 `deg`、弧度 `rad`、圈 `turn`、百分度 `grad`、角分 `arcmin` 和角秒 `arcsec` 之間換算，保留正負號與完整圈數。

執行 `agenticos --calculate 'convert(12,pt,csspx)'` 可得 16。MCP 呼叫 `calculate` 並傳入 `{"expression":"convert(pi/2,rad,deg)"}` 可得 90。

## 食譜量具換算

在「單位換算」選「體積」，依量具的標示選擇容量。茶匙 `tsp5` 為 5 mL，大匙 `tbsp15` 為 15 mL。量米杯 `cup180` 為 180 mL，另有 `cup200`、`cup240` 和 `cup250`。美制杯 `cupUS` 是 8 美制液量盎司 `flozUS`。換算體積時請勿把重量盎司 `oz` 當成液量盎司。

例如 1.5 量米杯等於 270 mL。CLI 可執行 `agenticos --calculate 'convert(1.5,cup180,mL)'`。Agent 或 MCP 可呼叫 `calculate` 並傳入 `{"expression":"convert(1.5,cup180,mL)"}`。

## 比較程序的時間與缺頁

在桌面按 Ctrl + Shift + Esc，開啟「活動監視器」的本機程序列表。若已進入程序詳情或正在編輯來源，快捷鍵會保留目前的操作。回到列表後，按底部的「資源」、「時間」、「缺頁」或用 Shift + F6 輪切。每組欄位各自記住排序，點欄名可以改變排序方向。切換時保留篩選、已選程序與 F6 切換的程序樹。

「時間」同時列出累計 CPU 時間和啟動後經過的時間。後者包含等待及系統休眠。例如在搜尋欄輸入 `age<=5m time>=2s`，可以找出最近五分鐘啟動且已用至少兩秒 CPU 的程序。要比較當下負載，請看「資源」的 CPU 使用率。「缺頁」顯示程序自身累計的次要和主要缺頁次數。執行環境未提供計數時，欄位顯示「—」。

| Linux 指令 | 本機與 MCP 工具 | 排序 |
| --- | --- | --- |
| `agenticos-monitor processes --cpu-time --json` | `top_cpu_time_processes` | 累計 CPU 時間由多至少 |
| `agenticos-monitor processes --oldest --json` | `oldest_processes` | 最早啟動優先 |
| `agenticos-monitor processes --newest --json` | `newest_processes` | 最近啟動優先 |

```sh
agenticos --local-tool newest_processes '{}'
agenticos --mcp --allow top_cpu_time_processes,oldest_processes,newest_processes
```

三個唯讀工具都使用空參數 `{}`。例如 MCP 的 `tools/call` 可傳入 `{"name":"oldest_processes","arguments":{}}`，將回覆中的 `structuredContent.stdout` 解析為 JSON 陣列。每次查詢只讀取當時仍在程序表中且可讀取的程序，略過取樣器本身及啟動時間晚於取樣基準者。最多回傳十筆，數值相同時按 PID 遞增。跨次比對請在同一次開機期間同時核對 `pid` 與 `start_ticks`。

每筆含程序名稱 `name`、啟動刻度 `start_ticks`、累計 CPU 刻度 `cpu_ticks`、每秒刻度 `ticks_per_second`、經過秒數 `age_seconds` 和累計 CPU 秒數 `cpu_seconds`。CPU 時間合計程序本身在使用者與核心模式的用量，排除子程序。桌面按整秒比較 CPU 時間，命令列和 MCP 按原始刻度排序，顯示同秒的程序順序可能不同。

## 查看程序的記憶體增減

在 Linux 的「活動監視器」開啟「程序列表」，將列表加寬至至少 888 像素。按「記憶體增減」先看增加最多的程序，再按一次看減少最多的程序。程序概覽的記憶體卡片在寬度足夠時也會顯示增減。桌面比較相鄰的兩次完整更新，更新間隔會隨視窗狀態改變。

正值表示常駐記憶體（RSS）增加，負值表示減少。0 表示兩次讀數一致。「—」表示缺少可比資料，例如剛啟動、無法讀取或 PID 已重新分配。RSS 包含共享頁，將多個 Chrome 或 WebView 程序的變化相加可能重複計算。若要查共享頁分攤量，可進一步用 `process_tree_memory` 查看 PSS。

```sh
agenticos-monitor processes --memory-change
agenticos-monitor processes --memory-change --json
agenticos --local-tool top_memory_changes '{}'
agenticos --mcp --allow top_memory_changes
```

命令列會掃描兩次，中間等待一秒，略過取樣器本身。只有兩次都能讀到 RSS，且 `pid` 和 `start_ticks` 都相同的程序才納入比較。標準 MCP 用戶端在 `tools/call` 的 `params` 傳入 `{"name":"top_memory_changes","arguments":{}}`，將工具回覆的 `structuredContent.stdout` 解析為 JSON。

| 欄位 | 讀法 |
| --- | --- |
| `elapsed_ms` | 兩輪掃描開始時間相隔的毫秒數 |
| `first_readable`、`second_readable`、`compared` | 兩輪各自可讀取的程序數，以及可比對的程序數 |
| `increased`、`decreased` | RSS 增加和減少的程序總數，包含未進入前十名者 |
| `largest_increases`、`largest_decreases` | 各方向按增減幅度列出最多十筆，同值按 PID 遞增。每筆含名稱、PID、啟動時脈、`before_kib`、`rss_kib` 和帶正負號的 `delta_kib` |

## 查看程序的缺頁排行

| Linux 指令 | MCP 工具 | 累計次數 |
| --- | --- | --- |
| `agenticos-monitor processes --major-faults --json` | `top_major_fault_processes` | `majflt` 需要 I/O 的缺頁 |
| `agenticos-monitor processes --minor-faults --json` | `top_minor_fault_processes` | `minflt` 無需 I/O 的缺頁 |

兩個工具均傳入 `{}`。結果按程序啟動後的累計次數由多至少列出前十個可讀取的程序，同分時按 PID 遞增。計數不含已回收子程序的缺頁。若要判斷最近的活動，請在兩次取樣中比對相同 `pid` 和 `start_ticks` 的差值。程序掉出前十名時，不能將缺少的讀值視為零。

## 查看程序的虛擬記憶體排行

在「活動監視器」將程序列表加寬到至少 784 像素，按「虛擬記憶體」由大到小排列，再按一次反向排序。虛擬位址空間包含保留但尚未使用的範圍。查實際常駐的頁面請看「記憶體」欄或使用 `top_memory_processes`。

Linux 終端機執行 `agenticos-monitor processes --virtual --json`，或透過 MCP 呼叫 `top_virtual_processes`，參數為 `{}`。結果含最多十個可讀取的程序，以 `virtual_kib` 由大到小、相同時按 PID 由小到大排列。可搭配 `start_ticks` 辨識重複使用的 PID。

## 找出執行緒最多的程序

在「活動監視器」開啟程序列表，將列表加寬至至少 656 像素，按「執行緒」欄可由多至少排序，再按一次可反向排序。同數量時按 PID 由小到大排列。窄視窗可在個別程序的概覽查看數量。

Linux 終端機可執行 `agenticos-monitor processes --threads`，加上 `--json` 可取得 `pid`、`name`、`threads` 與 `start_ticks`。Agent 可用 `agenticos --local-tool top_thread_processes '{}'` 或下列 MCP 呼叫。

```json
{"name":"top_thread_processes","arguments":{}}
```

排行只列出可讀取的前十個程序，包含睡眠中的執行緒。數量多不代表 CPU 使用率高。要進一步查詢負載，可執行 `agenticos-monitor threads PID live --json`，將 PID 換成實際編號。

## 略過下一次鬧鐘

在「時鐘」的鬧鐘清單，點選重複鬧鐘開關旁的向右箭頭，或用方向鍵選取後按 S。該列會顯示新的響鈴日期與時間。原訂時間前可點向左箭頭或按 Shift + S 復原。略過一次後，鬧鐘仍按原本的星期與時間提醒。編輯排程或停用鬧鐘會清除略過狀態。

先用 `agenticos --alarm list --json` 取得編號，再用 `agenticos --alarm skip 5 --json` 略過編號 5 的下一次響鈴。復原用 `agenticos --alarm unskip 5 --json`。

本機 MCP 可用 `desktop_alarms` 查詢，再呼叫 `desktop_control_alarm`。以下範例中的編號需換成實際的鬧鐘 ID。

```json
{"name":"desktop_control_alarm","arguments":{"action":"skip","id":"5"}}
```

略過期間，`skipped_unix_seconds` 表示原訂響鈴時間，`next_unix_seconds` 表示實際下次響鈴時間，兩者都是 Unix 秒。將 `action` 改為 `unskip` 可復原。一次性、停用、響鈴中及稍後提醒中的鬧鐘無法略過。已略過時再次要求略過會被拒絕。若操作結果不明，請先查詢排程。

## 整理文字清單

在「文字統計」的類別選單選擇逐行操作。上方保留原文，下方預覽完整結果。按「複製」只複製結果，按「套用結果」才會替換原文，可接著執行下一步。

| 操作 | `text_lines` 的 `mode` | 規則 |
| --- | --- | --- |
| 自然排序 ↑ 或 ↓ | `asc`、`desc` | 以 Unicode 碼位比較，連續半形數字按整數大小比較，同值保留原始順序 |
| 移除重複行 | `unique` | 每行只保留第一次出現的位置 |
| 只列重複行 | `duplicates` | 出現至少兩次的行各列一次，依首次出現排序 |
| 反轉行序 | `reverse` | 保留行內文字 |
| 移除行首尾空白 | `trim` | 保留行內空白 |
| 移除空白行 | `nonblank` | 略過空行與整行空白 |

去重比對完整行，區分大小寫和空白，`02` 和 `2` 視為不同文字。CRLF、CR、LF 統一輸出 LF。保留末尾換行，最後一行為空行時用換行符號保留該行。

CLI、MCP 和 Agent 可用 `text_lines`，從回傳的 `text` 取得結果。以下範例先單獨找出重複行，再示範用轉換管線整理清單。

```sh
agenticos --local-tool text_lines '{"text":"台北\n台中\n台北","mode":"duplicates"}'
printf ' 圖10\n圖2\n\n圖2\n' | agenticos --transform '[{"op":"text_lines","mode":"trim"},{"op":"text_lines","mode":"nonblank"},{"op":"text_lines","mode":"unique"},{"op":"text_lines","mode":"asc"}]'
```

## 文字統計與排行

在「文字統計」貼上資料，從「摘要」切換到字元頻率、詞頻或整行頻率。長條以最常出現的項目為基準。複製會帶出目前模式、總數、相異項目數和排行。若要找出重複的清單項目，請選整行頻率，查看次數大於 1 的項目。

本機工具 `text_frequency` 使用 `text` 與 `mode`。輸入文字最多 32 KiB，Apple App 原生通道另受 16 KiB 訊息大小限制。

| 模式 | 統計方式 |
| --- | --- |
| `characters` | 逐一計算非空白 Unicode 碼位，可用於沒有空格的中文 |
| `words` | 以空白分詞，保留標點並區分大小寫 |
| `lines` | 接受 LF、CRLF 或 CR，移除每行首尾空白並忽略空行 |

回傳 `total`、`distinct` 和前十名 `items`。次數相同時，先出現者在前。每項包含預覽文字 `text`、次數 `count` 和是否截短的 `truncated`。預覽最多 80 個碼位，計數時使用完整內容。

## 終端機與 Agent

```sh
agenticos --local-tool --list
agenticos --text-diff --context 3 original.txt modified.txt
agenticos --local-tool text_diff '{"left":"甲\n乙\n","right":"甲\n丙\n","context":"3"}'
agenticos --local-tool text_frequency '{"text":"台北\n台中\n台北","mode":"lines"}'
agenticos --local-tool text_stats '{"text":"春天來了\n\nHello world"}'
agenticos --local-tool convert_world_time '{"local":"2026-11-01T01:30","from":"America/New_York","to":"台北,東京"}'
agenticos --world-clock convert 2026-11-01T01:30 America/New_York 台北 東京 --json
agenticos --local-tool timestamp_convert '{"from":"iso_week","text":"2020-W53-5"}'
agenticos --local-tool timestamp_convert '{"from":"ordinal","text":"2024-366"}'
agenticos --local-tool timestamp_convert '{"from":"rfc3339","text":"2026-12-13T08:00:00+08:00"}'
agenticos --local-tool calculate '{"expression":"convert(2,GiB,MiB)"}'
agenticos --local-tool desktop.list_apps '{}'
agenticos --local-tool system.uname '{}'
```

文字統計以 Unicode 碼位計數，詞以空白分隔，空白行分隔段落。時間來源 `from` 支援 `s`、`ms`、`rfc3339`、`iso_week`、`ordinal`，精度到毫秒。

## 傳輸估算

開啟「單位換算」，從類別選擇「傳輸估算」。先選擇要推算的項目，再輸入另外兩項。更換輸出單位可查看相同結果的其他表示方式。例如 1 GB 的檔案，標稱速率 100 Mbps，可用頻寬比例為 80% 時，每秒可傳 10 MB，預估需 100 秒。畫面另顯示時、分、秒，未滿一秒的尾數進位。

估算假設傳輸速率固定，不會連網測速。若填入的是實測速率，比例請用 100，避免重複扣除損耗。容量可用 GB 或 GiB 等單位，速率區分 Mbps、MB/s 與 MiB/s，時間可用 ms、s、min、h 或 d。數值必須大於零。

```sh
agenticos --calculate --transfer 1 GB 100 Mbps 80
agenticos --calculate --transfer 1 GiB 2 min
agenticos --calculate --transfer 16 MiB/s 2 min 50
```

三行依序推算時間、所需標稱速率和能傳送的容量。CLI 省略最後的百分比時採用 100。MCP 及本機工具使用 `estimate_transfer`，五個欄位都填字串，例如 `{"a":"1","unit_a":"GB","b":"100","unit_b":"Mbps","percent":"80"}`。結果的 `solved` 標示推算項目，`bytes` 和 `seconds` 是容量與時間，`rate_bps` 與 `effective_bps` 分別為標稱及可用位元速率。

## 單位換算

選「油耗」可換算每公升公里數、每百公里用量、美制及英制每加侖英里數。選「電耗」可換算每度電公里數、每百公里度數、每公里瓦時和每度電英里數。里程與用量互換時，請輸入大於零的數值。

```sh
agenticos --calculate 'convert(600/30,km/L,L/100km)'
agenticos --calculate 'convert(5,km/kWh,Wh/km)'
```

第一個範例用 30 公升行駛 600 公里，換算為每百公里 5 公升。第二個範例每度電可行駛 5 公里，相當於每公里 200 瓦時。Agent 可將相同算式放入本機 MCP 工具 `calculate` 的 `expression` 欄位。

桌面「單位換算」支援長度、質量、體積、時間、資料大小、面積、速度、溫度、傳輸速率、頻率、功率、能量、壓力、角度、油耗和電耗。選好類別和兩個單位後，按「⇄」可對調來源和目標。原生計算機的換算頁可用左右箭頭或 Page Up、Page Down 切換常用組合。

單位區分大小寫。網路速率的 Mbps 表示每秒百萬位元，MB/s 表示每秒百萬位元組，MiB/s 則以每秒 1,048,576 位元組為單位。1000 Mbps 的理論值為 125 MB/s，實際傳檔還會受協定開銷等因素影響。

| 類別 | 支援單位 | 算式 | 結果 |
| --- | --- | --- | --- |
| 油耗 | km/L、L/100km、mpgUS、mpgUK | `convert(20,km/L,L/100km)` | 5 L/100km |
| 電耗 | km/kWh、kWh/100km、Wh/km、mi/kWh | `convert(200,Wh/km,kWh/100km)` | 20 kWh/100km |
| 傳輸速率 | bps、kbps、Mbps、Gbps、Tbps、B/s、KB/s、MB/s、GB/s、KiB/s、MiB/s、GiB/s | `convert(8,MiB/s,Mbps)` | 67.108864 Mbps |
| 頻率 | Hz、kHz、MHz、GHz、THz | `convert(2.4,GHz,MHz)` | 2400 MHz |
| 功率 | mW、W、kW、MW、GW | `convert(1250,W,kW)` | 1.25 kW |
| 能量 | J、kJ、MJ、Wh、kWh、MWh | `convert(1,kWh,MJ)` | 3.6 MJ |
| 壓力 | Pa、hPa、kPa、MPa、mbar、bar、atm | `convert(1,atm,hPa)` | 1013.25 hPa |

終端機可直接執行下列算式。Agent 透過 MCP 呼叫 `calculate` 時，使用第二行相同的 JSON 參數。

```sh
agenticos --calculate 'convert(1000,Mbps,MB/s)'
agenticos --local-tool calculate '{"expression":"convert(1000,Mbps,MB/s)"}'
```

## 找共同上班時段

世界時鐘加入至少兩個城市後，用底部的「−」「+」或鍵盤減號、加號鍵調整會議長度。預設 30 分鐘，每次增減 15 分鐘，範圍為 15 至 540 分鐘。點分鐘數可重設為 30 分鐘。

按「找共同時段」或 F3，從目前時間或預覽時間開始，往後七天尋找第一段足夠長的共同上班時間。找到後，所有城市會顯示會議開始時間。按「下一時段」或再次按 F3，會從該會議結束時間起找下一段。調整長度後再搜尋會從畫面上的時間重新計算。按「現在」返回。只比對清單中的城市，本機時區也需要加入才會列入計算。

各地採週一至週五 09:00 至 18:00，以當日的時區規則換算。起點有不足一分鐘的零頭時，往後取到整分鐘。這項查詢不讀取行事曆或國定假日，也不建立活動。

```sh
agenticos --world-clock meeting 2026-03-07T08:00:00Z 30 Europe/London America/New_York --json
```

CLI 省略城市時沿用桌面清單。MCP 和本機工具 `find_meeting_time` 接受 `{"at":"2026-03-07T08:00:00Z","minutes":"30","cities":"Europe/London,America/New_York"}`，可指定 1 至 540 分鐘及 1 至 12 個城市。回覆的 `slot` 含 UTC 起訖時間及各地日期、時間和偏移，沒有共同時段時為 `null`。

## 跨時區換算

`convert_world_time` 用來源城市的當地日期與時間換算最多 12 個目的地，保留輸入順序，不更動桌面常用城市。城市可用完整名稱或 IANA 時區。CLI 的目的地以空格分隔，含空格的城市名稱請加引號。MCP 的 `to` 用半形逗號分隔。

一般時間回傳 `unique`。當地時鐘往回撥造成同一時間出現兩次時，回傳 `ambiguous`，`matches` 依 UTC 先後列出兩筆。例如上方紐約時間對應台北當日 13:30 和 14:30。若時鐘往前撥跳過指定時間，回傳 `nonexistent` 和空陣列，請另選時間。

## 校驗碼工具

在「開發」開啟「校驗碼工具」，選取格式後貼上資料。按「計算」或在輸入區按 Ctrl／⌘ + Enter，可查看 SHA-256、CRC-32 和解碼後的位元組數。要比對結果，可在「預期校驗碼」貼上 64 位 SHA-256 或 8 位 CRC-32 十六進位數字，大小寫皆可。桌面應用程式 ID 為 `development.checksums`。

核對下載的 ISO 或壓縮檔時，在格式選單選「檔案」，選取檔案後按「計算」。工具每次讀取 256 KiB，計算中可按「取消」。直接讀檔會保留原始換行和所有二進位資料。

桌面「預期校驗碼」、CLI 的 `--check` 與 MCP 的 `expected` 都接受單行 `SHA256SUMS`（摘要後接兩個空格，或空格加星號，再接檔名），也接受 `SHA256 (檔名) = 摘要`。單行只比對內容，請自行確認檔名與版本。

桌面「檔案」模式還可貼入多行清單。工具會以每列路徑最後一段比對所選檔名，區分大小寫。找不到、同名多筆或格式錯誤時會提示，清單中的路徑不會被開啟。修改預期值時會立即比對既有結果，計算中則會在完成時使用最新的預期值。若磁碟上的檔案已變更，請重新選檔並計算。

```sh
printf '%s' '123456789' | agenticos --checksums --check CBF43926 --json
agenticos --checksums ./archive.zip
agenticos --local-tool data_checksums '{"text":"MTIzNDU2Nzg5","from":"base64","expected":"cbf43926"}'
```

第一與第三個範例都會得到 9 個位元組、`crc32` 為 `cbf43926`、`matches` 為 `true`。CLI 預設直接串流讀取原始檔案或標準輸入，保留換行及二進位資料。使用 `--check` 時，校驗碼不符會回傳非零結束狀態，搭配 `--json` 仍會輸出實際計算結果。

- MCP 使用 `data_checksums`，參數與第三個範例相同。只計算時傳 `"expected":""`，`matches` 會是 `null`。比對不符時 `matches` 為 `false`。本機工具與 MCP 的 `text` 最多 32 KiB。
- CLI 的 `--from` 和 MCP 的 `from` 支援 `utf8`、`hex`、`base64`、`base64url`、`base32`、`base32hex`。Base64URL 不加填補字元。兩種 Base32 格式均接受大小寫，請保留結尾的 `=`。校驗碼以解碼後的位元組計算。桌面輸入與 CLI 指定文字編碼時，解碼前上限均為 1 MiB。桌面文字框使用 LF 換行，核對原始檔案請選「檔案」或使用 CLI。

## 郵件草稿

可將草稿整理成 `mailto:` 連結，也可以在 AgenticOS 桌面預填郵件，交由使用者檢查並自行寄送。這三個工具都不會寄信、讀取信箱或加入附件。

```sh
agenticos --find-tools app:office.mail --json
agenticos --mcp --allow mail_draft_link,mail_draft_parse
agenticos --local-tool mail_draft_parse '{"uri":"mailto:team@example.test?subject=Review"}'
```

- `mail_draft_link` 接受 JSON 字串 `request`，其中可填入 `to`、`subject` 和 `body`，回傳 `uri`。連結包含可還原的草稿全文，請勿公開分享敏感內容。
- `mail_draft_parse` 接受 `uri`，回傳收件者、主旨及正文。正文換行統一為 LF。含非空副本、密件副本或重複收件者欄位的連結會被拒絕。
- `desktop_mail_compose` 需另外授權，接受與 `mail_draft_link` 相同的 `request`。此工具僅在 Linux 桌面環境提供。桌面接收要求後可能仍需解鎖郵件、設定帳號或選擇是否捨棄現有草稿。

在已解鎖的 AgenticOS 桌面也能從終端機開啟草稿。下例從標準輸入讀取 JSON，讓郵件內容不必放在程式參數中。

```sh
printf '%s' '{"to":"one@example.test,two@example.test","subject":"會議","body":"請確認時間。"}' | agenticos --mail --compose
```

收件者最多 20 位，用逗號分隔，整個欄位最多 2048 位元組。主旨最多 240 個 UTF-16 碼元。連結編碼後總長上限 4095 位元組。較長內容可先開啟草稿，再於郵件視窗補齊。

`desktop_acknowledged` 表示桌面已接受開啟要求。若收到 `outcome_unknown`，請先核對郵件視窗，避免重複開啟。草稿不會自動儲存到郵件伺服器。

## 正規表示式測試

在「開發」開啟正規表示式測試，輸入文字和模式後按 Ctrl 或 Command 搭配 Enter。展開比對結果可查看捕獲群組並定位原文。取代只產生預覽，確認後可複製結果。

```sh
printf '%s\n' 'files=18' 'pages=64' | agenticos --regex '(?P<name>[a-z]+)=(\d+)' --replace '${name}: $2'
agenticos --find-tools app:development.regex --json
agenticos --local-tool regex_test '{"request":"{\"text\":\"files=18\",\"pattern\":\"([0-9]+)\",\"replacement\":\"[$1]\"}"}'
agenticos --mcp --allow regex_test
```

省略模式及選項時，`agenticos --regex` 從標準輸入讀取 JSON。MCP 和本機 Agent 呼叫 `regex_test` 時，把同一份 JSON 編碼為 `request` 字串。必填欄位為 `text` 和 `pattern`，可選欄位為 `flags`、`replacement` 和 `offset`。`i` 忽略大小寫，`m` 啟用多行錨點，`s` 允許點號匹配換行。模式採用 Rust regex 語法，不支援環視及反向參照。

每頁最多 40 筆，將 `next_offset` 傳給下一次的 `offset` 或 `--offset`，直到回傳 `null`。`spans[0]` 是完整比對，其他項目依序對應 `groups`，未命中的群組為 `null`。位置從 0 開始，以 Unicode 純量值計數，包含起點、不含終點。`preview` 涵蓋全文，未提供取代範本時為 `null`。

文字上限為 32 KiB，模式為 1 至 1024 位元組，取代範本最多 512 位元組。最多支援 32 個捕獲群組、2048 筆比對及 64 KiB 取代預覽。

## 小畫家與圖片匯出

小畫家的「調整圖片」可指定裁切起點與寬高、順時針旋轉、水平或垂直鏡射，並縮小至原裁切尺寸的 1% 至 100%。可選灰階、復古棕或負片，調整強度並檢視縮圖。確認結果尺寸後按「套用」，可用復原及重做切換編輯前後的畫布。

在「裁切比例」選擇 1:1、4:3、3:2、16:9 或對應直向比例，即可取得畫布內符合比例的最大整數尺寸。選擇九個「對齊位置」之一，或在左側縮圖拖曳移動裁切框。右側縮圖顯示套用旋轉、鏡射和濾鏡後的結果。切回「自訂」即可直接輸入寬高。圖片過小時，無法精確裁切的比例會停用。

小畫家開啟圖片時會校正 EXIF 方向。畫布長邊上限 1024 像素、短邊上限 768 像素，透明處填白。若要按原始解析度處理或保留透明度，請用 AgenticOS 的 Linux 檔案工具。這些操作讀取磁碟上的圖片，不含畫布上未儲存的筆畫。

```sh
agenticos --find-tools app:studio.paint --json
agenticos --files image-info /home/agenticos/photo.jpg
agenticos --files image-transform /home/agenticos/photo.jpg /home/agenticos/detail.png '{"crop":[20,10,640,480],"rotate":90,"fit":[320,320]}'
agenticos --files image-transform /home/agenticos/photo.jpg /home/agenticos/banner.png '{"aspect":[16,9],"anchor":[50,0]}'
agenticos --mcp --allow host_image_info,host_image_export
```

只需查詢時可單獨授權 `host_image_info`，傳入絕對路徑 `path`。查詢結果包含顯示尺寸、儲存尺寸、EXIF 方向和透明通道資訊。

`host_image_export` 使用桌面帳號，接受來源絕對路徑 `path`、新檔絕對路徑 `output` 和 JSON 字串 `request`。傳入 `{}` 可直接轉檔。下列選項可以組合，處理順序固定。

1. `crop` 填入 `[左起點,上起點,寬度,高度]`。校正 EXIF 後左上角為 `[0,0]`，範圍須在顯示尺寸內。也可改用 `aspect` 指定正整數比例 `[寬,高]`，例如 `[16,9]`。兩種裁切設定只能擇一。`aspect` 可加 `anchor` 指定水平及垂直偏移，預設 `[50,50]` 居中。每個值為 0 至 100 的整數，乘以該方向剩餘的像素數後向下取整。例如 `[50,0]` 為上方置中，`[100,100]` 為右下角。
2. `rotate` 填入順時針角度 0、90、180 或 270。
3. `flip` 可指定 `horizontal` 或 `vertical`。
4. `fit` 填入 `[最大寬,最大高]`，等比例縮小，不放大。
5. 小畫家的「調整圖片」中可展開「明暗與色彩」，拖曳滑桿預覽，按「重設明暗與色彩」只還原這三個參數。CLI 與 MCP 可傳入 `contrast`（對比）、`brightness`（亮度）、`saturation`（飽和度），皆為 -100 至 100 的整數，預設 0。先以 128 為中心調整對比，加入亮度偏移後限制色頻範圍，再調整飽和度。例如 `{"contrast":15,"brightness":8,"saturation":-20}`。
6. `filter` 可指定 `grayscale`（灰階）、`sepia`（復古棕）或 `invert`（負片）。選用濾鏡後可以 `strength` 指定 0 至 100 的整數百分比，預設 100。0 保留原色。濾鏡以每色頻 8 位元計算，保留透明度。例如 `{"filter":"sepia","strength":60}`。

輸入支援 PNG、JPEG、GIF、BMP 和 WebP，最大 64 MiB、單邊 8192 像素、總計 2400 萬像素。輸出依副檔名選擇 PNG、JPEG 或 WebP，僅輸出單張，不覆蓋既有檔案。JPEG 透明處填白。成功時回傳格式和輸出寬高。

## 文件編輯器

在 AgenticOS 的 Linux 環境，Agent 可用桌面帳號讀寫已存檔的 UTF-8 純文字、Markdown 和程式碼。文件上限為 512 KiB。工具讀取磁碟版本，無法看到編輯器尚未儲存的草稿。授權範圍涵蓋桌面帳號可存取的路徑，建議按用途分開授權。

```sh
agenticos --find-tools app:studio.document-editor --json
agenticos --local-tool document_read '{"path":"/home/agenticos/notes.md","request":"{}"}'
agenticos --mcp --allow document_read
```

三個工具都接受絕對路徑 `path` 和 JSON 字串 `request`。

- `document_read` 首頁傳 `{}`，每頁最多 4096 位元組。若 `next_offset` 有值，下一次傳入 `{"offset":4095,"revision":"讀取時取得的版本"}`，將範例數字換成實際的 `next_offset`。分頁會避開多位元組字元的中間位置。
- `document_create` 傳入 `{"text":"筆記\n","bom":false,"crlf":false}` 建立新檔，不覆蓋同名檔。後兩個欄位可以省略，預設不加 BOM，使用 LF 換行。
- `document_update` 傳入 `{"revision":"讀取時取得的版本","start":0,"end":6,"text":"摘要"}`，把上例的「筆記」換成「摘要」。位置以去除 BOM、統一為 LF 後的 UTF-8 位元組計算，從 0 起算，包含起點、不含終點。起訖相同可插入文字，替換文字留空可刪除該段。

輸入文字請使用 LF 換行。儲存時會保留原檔的 BOM 和換行格式。若版本已變更，請重新讀取並核對修改範圍。若回傳 `saved: true` 且 `synced: false`，代表檔案已寫入，但未確認目錄同步完成，請先核對檔案再決定後續操作。

## 採買清單

`agenticos --shopping` 管理目前帳號的清單與預算。`shopping_query` 顯示預估、實付、缺價與預計總額。`shopping_list_create`、`shopping_list_update`、`shopping_list_delete` 管理清單。`shopping_add`、`shopping_update`、`shopping_mark`、`shopping_delete` 管理品項與已買件數。金額傳十進位字串，空字串表示未知。寫入需附查詢版本。可用 `agenticos --find-tools 'app:採買清單' --limit 12 --json` 查看規格。[操作說明與 CLI 範例](../shopping/README.md)

## 行李清單

`agenticos --packing` 管理目前帳號的旅程和裝箱進度。`packing_query` 可讀取物品與備註，篩選時仍保留整趟旅程的件數及各袋限重。`packing_trip_create` 可用 `copy_from` 複製舊清單，`packing_mark` 可批次調整已裝件數。另有 `packing_trip_update`、`packing_trip_delete`、`packing_add`、`packing_update` 及 `packing_delete`。每次寫入都要傳入查詢取得的版本。刪除整趟旅程時會一併移除所有物品。[參數與操作範例](../packing/README.md)

## 紀念日與倒數

`agenticos --occasions` 以 JSON 管理單次倒數、生日與週年紀念。Agent 可使用 `occasion_query`、`occasion_create`、`occasion_update` 和 `occasion_delete`。查詢工具可讀取目前帳號的全部紀念日及備註。勾選分享後，`daybook_query` 的 `source=occasions` 會列出期間內的名稱和當次日期。詳見[日期與權限說明](../occasions/README.md)。

## 本機日曆

桌面、CLI 和 MCP 共用本機行程。只需要查詢時，可以單獨授權 `calendar_query`。

```sh
agenticos --find-tools app:office.calendar --json
agenticos --local-tool calendar_query '{"request":"{\"from\":\"2028-02-01\",\"to\":\"2028-02-29\"}"}'
agenticos --mcp --allow calendar_query
```

各工具的 `request` 都是 JSON 字串。查詢可用 `{}`，或指定起訖日期（含當日）、分類 `category` 和標題關鍵字 `text`。每頁最多 12 筆。若 `next_offset` 有值，保留原查詢條件，把該值填入 `offset`，並帶回同一份 `revision`。

新增、修改和刪除可分開授權。每次寫入都要帶入最新的 `revision`。

- `calendar_create` 接受完整的 `event`，例如 `{"date":"2028-02-29","time":"09:00","title":"專案會議","category":2}`。時間留空字串表示全天，分類 0 至 3 依序為個人、專案、會議、節日。
- `calendar_update` 另帶行程 `id`，以完整的 `event` 更新，保留未修改欄位。將 `id` 放在與 `event` 同一層。
- `calendar_delete` 只需要 `id` 和 `revision`。

收到 `calendar_changed` 時，請從第一頁重新查詢，核對最新內容後再操作。桌面可按「重新整理」讀取變更。若編輯時發生衝突，先複製要保留的草稿，再取消編輯並重新整理。

## UUID 工具

在「產生」選擇 v4 或 v7、數量和輸出格式。每批最多 100 筆。切換顯示格式會沿用當批識別碼，可逐筆複製或按「全部複製」取得每行一筆的文字。點選識別碼可切到「檢查」，回到「產生」仍保留原批次。也可直接貼上標準、無連字號、大括號或 URN 格式檢查。

「檢查」也支援下列兩種可直接複製再貼回的表示方式。CLI 與 MCP 的 `uuid_inspect` 回傳相同欄位。以下範例都表示 `017f22e2-79b0-7cc3-98c4-dc0c0c07398f`。

| 欄位 | 可貼入的內容 | 格式 |
| --- | --- | --- |
| `guid_le` | `guid-le:e2227f01b079c37c98c4dc0c0c07398f` | Windows GUID 記憶體排列，前三欄各自採小端序。須保留前綴，以區別一般無連字號 UUID |
| `base64url` | `AX8i4nmwfMOYxNwMDAc5jw` | 標準 UUID 的 16 個位元組，編為 22 字元，區分大小寫且不加等號 |

```sh
agenticos --uuid
agenticos --uuid v7 5 standard --json
agenticos --uuid inspect guid-le:e2227f01b079c37c98c4dc0c0c07398f --json
agenticos --uuid inspect AX8i4nmwfMOYxNwMDAc5jw --json
agenticos --uuid inspect c232ab00-9414-11ec-b3c8-9f6bdeced846 --json
agenticos --uuid inspect 017F22E2-79B0-7CC3-98C4-DC0C0C07398F --json
agenticos --local-tool uuid_generate '{"version":"v4","count":"3","format":"compact"}'
agenticos --local-tool uuid_inspect '{"text":"017F22E2-79B0-7CC3-98C4-DC0C0C07398F"}'
```

MCP 使用 `uuid_generate` 和 `uuid_inspect`，參數與上例相同。`format` 可選 `standard`、`compact`、`upper` 或 `urn`。產生結果放在 `values` 陣列。若要開啟已解鎖桌面的應用程式，使用 `desktop.open_app`，傳入 `{"id":"development.uuid"}`。

「檢查」可讀出 v1、v6、v7 內嵌的 UTC 時間和 Unix 毫秒。v1 和 v6 使用相同的 100 奈秒時間單位。點選「→ v6」或「→ v1」可查看轉換後的識別碼，保留原本的時間、時鐘序號與節點。轉換會改變 UUID 本身，既有資料庫鍵值不會自動更新。

CLI 的 JSON 與 `uuid_inspect` 會回傳 `utc` 和 `milliseconds`，不足一毫秒的部分向下取整。v1 和 v6 的 `gregorian_100ns` 以十進位字串保存自 1582 年 10 月 15 日 UTC 起算的完整計數，並分別提供 `converted_v6` 或 `converted_v1`。例如 [RFC 9562 的 v1 範例](https://www.rfc-editor.org/rfc/rfc9562.html#appendix-A.1) 重排後為 `1ec9414c-232a-6b00-b3c8-9f6bdeced846`。

v4 使用隨機資料。v7 以 Unix 毫秒時間開頭，同批共用時間並按隨機尾碼排序。不同批次若落在同一毫秒，排序無法判斷先後。檢查 v7 時會顯示 `milliseconds` 與 `utc`。上例來自 [RFC 9562 附錄 A.6](https://www.rfc-editor.org/rfc/rfc9562.html#appendix-A.6)，時間為 `2022-02-22T19:22:22.000Z`。識別碼中的時間可以由建立者指定，無法單獨證明事件發生時間。

## 文字比對

把兩份文字貼到「原文」和「新版」，按 Ctrl 或 ⌘ 加 Enter。可調整前後保留行數、對調版本、逐段瀏覽，或複製包含所有區塊的統一格式差異檔。桌面文字框會將換行統一為 LF。差異檔超過系統剪貼簿的 16 KiB 限制時會顯示全文供分段選取。

要保留 CRLF 或輸出大型差異檔，可用 `agenticos --text-diff 舊檔 新檔 > changes.patch`。其中一側可用 `-` 讀取標準輸入。桌面和 CLI 每側限 256 KiB，MCP 的 `text_diff` 直接接收文字，每側限 32 KiB，`context` 用字串指定 0 到 20。所有入口每側限 16,384 行，不接受 NUL。差異檔使用固定路徑 `a/text` 和 `b/text`。

CLI 加上 `--json` 可取得與 MCP 相同的 `equal`、`added`、`removed`、`hunks`、`text` 和 `coarse`。若變更超過搜尋上限，工具會保留相同的首尾，將中段整段列為替換，並標示 `coarse`。此時增刪行數可能較多，但輸出仍包含所有變更。

### 套用差異檔

把原始內容貼到「原文」，按「套用差異檔」，貼入統一格式差異後按「預覽」。確認結果後按「取代新版內容」，即可逐段檢查變更。取消或驗證失敗時，原文與新版都會保留。桌面會把換行轉為 LF，若要保留 CRLF 請使用 CLI。

```sh
agenticos --text-diff original.txt modified.txt > changes.patch
agenticos --text-patch original.txt changes.patch
```

第二行將新版送到標準輸出，原文或差異檔其中一個可用 `-` 從標準輸入讀取。桌面和 CLI 的原文與結果各限 256 KiB、16,384 行，差異檔限 2 MiB。MCP 或本機工具 `text_patch` 接收兩個字串 `text` 和 `patch`，各限 32 KiB，成功時回傳新版 `text`、變更區塊數 `hunks`、新增行數 `added` 和刪除行數 `removed`。

```sh
agenticos --local-tool text_patch '{"text":"old\n","patch":"--- a/text\n+++ b/text\n@@ -1 +1 @@\n-old\n+new\n"}'
```

可直接使用 `text_diff` 回傳的 `text` 當作 `patch`。空差異會保留原文。非空差異須從單一檔案的 `---`、`+++` 檔頭開始，接續 `@@` 區塊。工具會核對位置、行數、刪除行和上下文，不會依檔頭讀寫任何路徑，也不會自動尋找附近的相似內容。未列入區塊的原文會原樣保留。

## 暫停剪貼簿記錄

`desktop_clipboard_history_status` 可在已解鎖的 Linux 桌面查詢記錄狀態與剩餘秒數。依使用者要求用 `desktop_pause_clipboard_history` 指定 `duration` 為 `manual`、`5m`、`15m` 或 `60m`，用 `desktop_resume_clipboard_history` 恢復。這些工具不讀取剪貼簿內容。暫停期間仍可貼上，主機同步維持原設定。[鍵盤操作、狀態欄位與授權範例](../docs/clipboard-merge.md#暫停新增記錄)

## 桌面 Widget 與螢幕鍵盤

在已解鎖的 AgenticOS Linux 桌面，以目前的桌面帳號執行。以下指令和 MCP 使用相同的桌面操作通道。

| 操作 | CLI | MCP 工具與參數 |
| --- | --- | --- |
| 列出桌面配置 | `agenticos --widgets --json` | `desktop_widgets`，無參數 |
| 加入天氣卡片 | `agenticos --widgets show weather` | `desktop_set_widget`，`{"action":"show","id":"weather"}` |
| 移動並縮放天氣卡片 | `agenticos --widgets place weather 2 1 4 2` | `desktop_place_widget`，`{"id":"weather","col":"2","row":"1","cols":"4","rows":"2"}` |
| 隱藏天氣卡片 | `agenticos --widgets hide weather` | `desktop_set_widget`，`{"action":"hide","id":"weather"}` |
| 查詢目前及可用的輸入法 | `agenticos --language-settings --json` | `desktop_language_settings`，無參數 |
| 切換智慧注音並確認結果 | `agenticos --language-settings set-input smart-zhuyin --json` | `desktop_set_input_method`，`{"method":"smart-zhuyin"}` |
| 查詢螢幕鍵盤 | `agenticos --on-screen-keyboard status --json` | `desktop_onscreen_keyboard`，無參數 |
| 顯示螢幕鍵盤 | `agenticos --on-screen-keyboard show` | `desktop_set_onscreen_keyboard`，`{"action":"show"}` |
| 隱藏螢幕鍵盤 | `agenticos --on-screen-keyboard hide` | `desktop_set_onscreen_keyboard`，`{"action":"hide"}` |

先查詢 `desktop_widgets` 取得本機支援的 ID 與排列順序。`desktop_mode` 表示目前是否使用桌面模式，`enabled` 表示是否啟用，`pending` 表示設定仍在儲存。`slot` 是格位的像素範圍，包含卡片四周的操作間距。未排入時為 `null`，已啟用但空間不足的卡片也可能沒有格位。新增會檢查是否能放下完整預設尺寸，放不下時回報 `widget_no_room`。隱藏只改變顯示設定，保留原有內容。

移動前先查詢 `grid` 的原點與可用欄列數，以及各卡片的 `placement`。欄、列從格線左上角的 0 開始，寬、高以整格計算。上例將已啟用的天氣卡片移到第三欄、第二列，寬四格、高兩格。每格像素數由 `cell_px` 提供。若只要移動，沿用原有的 `cols` 和 `rows`。重疊、越界或尺寸不足會回報 `widget_slot_conflict`，儲存失敗會回報 `widget_save_failed` 並復原版面。

螢幕鍵盤查詢回傳 `shown`、`frame` 與 `input_method`。隱藏時 `frame` 為 `null`。格位與鍵盤座標以狀態列下方的工作區左上角為原點。查詢不回傳輸入文字、卡片內容或剪貼簿資料。操作逾時或中斷後，先重新查詢狀態。若只需要讀取版面，可使用 `agenticos --mcp --allow desktop_widgets,desktop_onscreen_keyboard`。

## 比較兩個資料夾

在 Mac「檔案容量分布」按「比較資料夾」，可核對交付資料夾和備份。Mac 與 Linux 的 `--storage-report --compare-folders` 會依相對路徑比對檔案內容，`--summary` 可只看件數。Linux 的 MCP 工具 `host_directory_compare_page` 可依分類翻頁。詳見[操作與查詢範例](../../docs/directory-storage.md#比較兩個資料夾的內容)。

## 找出各類型或期間的大型檔案

檔案管理員的資料夾用量排行可切換「檔案類型」或「修改時間」。點選有箭頭的列或按 Enter 可查看該組前八筆，按 Esc 返回。點選檔案所在位置或複製路徑時，不需要重新掃描目錄。

```sh
agenticos-monitor disk-usage "$HOME" 3 --types --files --json
agenticos --mcp --allow directory_file_rankings
```

檔案管理員的資料夾資訊完成掃描後，選「佔用大小」可查看一般檔案的分布，點選級距可查看檔案排行。CLI 執行 `agenticos-monitor disk-usage /home/agenticos 5 --sizes --files --json`，省略 `--files` 只看統計。依磁碟配置空間分成 0 B、未滿 1 MiB 的非零值、1 至 10 MiB、10 至 100 MiB、100 MiB 至 1 GiB、至少 1 GiB。各級距包含下限、不含上限，略過沒有檔案的級距。稀疏檔案可能只有少許配置空間，0 B 不代表沒有內容。

Agent 呼叫 `directory_file_rankings` 時，傳入目錄絕對路徑及以下參數。將範例路徑換成要查詢的目錄。

```json
{"path":"/home/agenticos","group_by":"type","limit":"3"}
```

`limit` 為每組 1 至 8 筆。用 `type` 讀取 `categories`，用 `age` 讀取 `ages.buckets`，或用 `size` 讀取 `sizes.buckets`。各組的 `largest_files` 依實際配置位元組排序，檔名使用相對路徑。硬連結只計一次，符號連結不會展開。若只需要摘要，可使用 `directory_file_types` 或 `directory_file_ages`。

## 執行緒 CPU 排名

在 Linux「活動監視器」選取程序，開啟「執行緒」。按「CPU %」查看目前最忙碌的 32 條執行緒，按「CPU 前 32」查看累計時間最長的 32 條。按 F5 重新取樣，再按一次已選取的按鈕可回到一般清單。點選一列可查看該執行緒的排程與限制。

```sh
agenticos-monitor threads "$$" live --json
agenticos --local-tool process_threads "{\"pid\":\"$$\",\"cursor\":\"live\"}"
agenticos-monitor threads "$$" cpu --json
agenticos --local-tool process_threads "{\"pid\":\"$$\",\"cursor\":\"cpu\"}"
```

使用 `"live"` 時，每次查詢間隔一秒讀取兩次，只納入兩次都出現且啟動時間相同的執行緒。`sample_seconds` 是每條執行緒的實際取樣間隔，`cpu_percent` 為這段期間的平均 CPU 使用率，100 代表用滿一個邏輯核心。取樣結束後不會在背景持續監測。

MCP 工具 `process_threads` 的 `cursor` 設為 `"cpu"` 時會掃描整個程序，以執行緒啟動以來的使用者與核心 CPU 秒數總和遞減排序，同分時較小的 TID 在前。這是累計時間，無法代表當下負載。結果最多 32 筆，`next_cursor` 為 `null`。需要逐頁列出所有執行緒時，從 `"0"` 開始。

## 執行緒排程統計

在 Linux 桌面開啟「活動監視器」，選取程序後進入「排程與限制」查看主執行緒。要查看其他執行緒，先進入「執行緒」，再選取目標列。按 F5 重新讀取。

```sh
agenticos-monitor scheduling "$$"
agenticos-monitor scheduling "$$" --json
agenticos --local-tool task_scheduling "{\"pid\":\"$$\"}"
```

`$$` 是目前 Shell 的 PID。可改用特定執行緒的 TID。MCP 工具 `task_scheduling` 接收字串參數 `pid`，從回傳的 `stdout` 讀取 JSON。每次查詢只涵蓋指定的執行緒。比較兩次讀值時先核對 `tid` 與 `start_ticks`，避免將重用的編號誤認為同一個執行緒。

- `schedstat.runtime_ns` 和 `schedstat.runqueue_wait_ns` 分別是累計使用 CPU 及在可執行佇列等待的奈秒數。桌面和文字輸出以毫秒顯示。`schedstat.timeslices` 是累計時間片數。[Linux 排程統計](https://docs.kernel.org/scheduler/sched-stats.html)
- `voluntary_switches` 和 `involuntary_switches` 分別是自願和非自願切換次數。[Linux 程序狀態欄位](https://man7.org/linux/man-pages/man5/proc_pid_status.5.html)

無法取得的統計在 JSON 顯示為 `null`，桌面和文字輸出顯示「—」。若核心回報 0，工具會照原值顯示。

## 比對順序不同的 JSON 清單

用 `json_compare_records` 比對兩份 JSON 文字，每份最多 32 KiB。例如以下兩份庫存清單的排列不同，實際只有 A 的數量變動。

```sh
agenticos --local-tool json_compare_records '{"before":"[{\"id\":\"A\",\"qty\":2},{\"id\":\"B\",\"qty\":4}]","after":"[{\"id\":\"B\",\"qty\":4},{\"id\":\"A\",\"qty\":3}]","pointer":"","key":"/id","offset":"0"}'
```

MCP 使用同名工具和相同參數。`pointer` 指向待比對的陣列，空字串代表整份文件。`key` 指向每筆資料的唯一字串或整數，數字 `1` 和字串 `"1"` 視為不同識別值。缺少識別欄位、值重複或型別不符時會拒絕比對。每頁最多四項差異，將 `next_offset` 轉成字串作為下一次的 `offset`，直到值為 `null`。若兩次結果已存在解鎖桌面的同一對話中，可改用 `desktop.compare_tool_records` 傳入兩筆參照和 `source`，免去重傳資料。

### 用多個欄位辨識同一筆資料

若單一欄位會重複，可將 2 至 4 個不同的 JSON Pointer 組成陣列，再以 JSON 文字傳給 `key`。例如比對同一台主機、同一次開機期間的程序清單，使用 PID 和啟動時間可避免把重用 PID 的新程序誤認為舊程序。

```sh
agenticos --tool-log --result "$NEW_REF" --compare "$OLD_REF" --source stdout --key '["/pid","/start_ticks"]' --json
```

將兩個變數設為同一對話中前後兩次工具結果的參照。上例假設兩筆 `stdout` 都是 JSON 陣列。若陣列位於物件的 `items` 欄位，再加上 `--pointer /items`。桌面 Agent 的 `desktop.compare_tool_records` 與本機 MCP 的 `json_compare_records` 也接受同樣的 `key` 字串。

組合後的識別值必須唯一，`row.key` 會依指定順序列出各欄位值。路徑陣列文字最多 256 位元組，識別值序列化後最多 128 位元組。前後都是整數時，`integer_delta` 以十進位字串表示後值減前值，保留 64 位元計數器的精度。新增、移除、浮點數和字串不計差額。若比較的是排行榜，新增或移除只代表進出清單，無法單憑這點確認程序啟停。

## 文字編輯器的行操作

- `Ctrl+J` 合併目前行與下一行。選取多行時，只合併選取範圍內的行。接縫的空格和定位字元會縮成一個空格，空白行不會增加分隔空格。
- `Ctrl+Shift+K` 刪除游標所在行或選取的整行。若選取終點剛好落在下一行開頭，會保留下一行。游標盡量維持原來的字元欄位。
- 兩項操作都保留剪貼簿。按 `Ctrl+Z` 一次復原整批，按 `Ctrl+Shift+Z` 重做。搜尋和取代輸入框有焦點時，不會變更文件。

在「鍵盤」的快捷鍵設定搜尋「合併行」或「刪除整行」。桌面解鎖後，終端機與 Agent 也能查詢快捷鍵。

```sh
agenticos --shortcuts search document-join-lines --json
agenticos --local-tool find_keyboard_shortcuts '{"query":"document-delete-lines"}'
```

MCP 的 `find_keyboard_shortcuts` 提供按鍵說明，`desktop_text_position` 可核對游標行列和選取範圍。兩者都不會編輯文件。

### 由 Agent 操作前景草稿

先呼叫 `desktop_text_position`，核對 `path`、`line`、`column`、`anchor_line` 與 `anchor_column`。未命名草稿的路徑為空值。編輯器必須在前景且可輸入，搜尋欄、輸入法組字、拖曳選取、檔案讀寫或確認對話框進行中時，無法取得可用的 `edit_token`。

取得使用者授權後，將 `edit_token` 與 `action` 交給 `desktop_text_lines`。命令列使用相同的代碼。

```sh
agenticos --editor-position --json
agenticos --editor-lines join "$edit_token"
```

| action | 草稿操作 |
| --- | --- |
| `insert-above`、`insert-below` | 在選取範圍上方或下方插入新行，快捷鍵為 Ctrl+Shift+Enter、Ctrl+Enter |
| `indent`、`outdent` | 增加或減少整行縮排，快捷鍵為 Ctrl+]、Ctrl+[ |
| `toggle-comment` | Ctrl+/ 切換行註解。依檔名選用 `//`、`#` 或 `--`，未命名草稿使用 `//`，無對應規則時保留原文 |
| `natural-asc`、`natural-desc` | Ctrl+Shift+1 自然升冪、Ctrl+Shift+2 自然降冪。半形數字依數值比較，檔案2 排在檔案10 前，等值保留原順序 |
| `sort-asc`、`sort-desc` | Ctrl+Shift+U 升冪、Ctrl+Shift+D 降冪排列選取行 |
| `reverse` | Ctrl+Shift+R 反轉選取行順序 |
| `unique` | Ctrl+Shift+B 移除重複行，依原順序保留各行第一次出現的位置 |
| `trim-end` | Ctrl+Shift+J 移除行尾半形空格與 Tab，保留換行 |
| `join`、`delete` | 合併行、刪除整行 |
| `move-up`、`move-down` | 向上、向下移動整行 |
| `copy-up`、`copy-down` | 在上方、下方複製整行 |
| `undo`、`redo` | 復原、重做最近一次編輯，包含使用者手動編輯 |

排序、反轉與移除重複行需要選取至少兩行。除自然排序中的數字段外，以 UTF-8 位元組順序比較，區分大小寫、縮排和行尾空白，換行符號不參與比較。操作後維持整行選取，可繼續處理。若結果與原文相同，編輯器不建立復原紀錄，CLI 與 MCP 會回報未執行。

其他操作未選取文字時以游標所在行為準。若選取剛好結束在下一行行首，該行不列入範圍。向上插行沿用首行縮排，向下插行沿用末行縮排，游標停在新行的縮排後。原文和剪貼簿維持不變。取代面板開啟時，Ctrl+Enter、Ctrl+Shift+Enter 仍執行取代。增加縮排會在非空行開頭插入一個 Tab，減少縮排會移除一個 Tab 或最多四個前導空格。每次操作可一次復原。

註解與行尾清理只處理游標行或選取涵蓋的整行。選取結束在下一行行首時，該行維持原狀。切換註解時會略過空白行和檔首的 `#!` 直譯器宣告。若所有有效行都有註解，移除一層，否則每行都加一層。可用一次 `undo` 還原。行尾空格可能影響 Markdown 換行，請先確認範圍。

成功時回傳新的位置、選取統計與編輯代碼，不會儲存檔案或回傳內文。文件、游標或選取範圍改變後，請重新核對位置。若回覆中斷，不要直接重送操作。舊版桌面仍可查詢位置，沒有編輯代碼時無法執行行操作。

## 篩選 Git 歷史

在 Git 工作樹視窗開啟「提交紀錄」，點選篩選按鈕，或按 Tab 與 Shift+Tab 切換。這些查詢從目前的 HEAD 往回追蹤，只讀取本機紀錄。

| 篩選 | 適用情境 |
| --- | --- |
| `first-parent` | 沿第一個父提交查看主線，保留主線上的合併紀錄。 |
| `merges` | 只看有兩個以上父提交的合併紀錄。 |
| `no-merges` | 排除合併紀錄，保留已合併分支的個別提交。 |
| `roots` | 找出沒有父提交的歷史起點。合併獨立歷史後可能有多個起點，淺層複製則可能只看到本機歷史的邊界。 |

```sh
agenticos --git-history "$PWD" --filter no-merges
agenticos --git-history "$PWD" --filter roots
```

MCP 呼叫 `host_git_history_filter` 時，將工作樹內的絕對目錄填入 `path`，將 `{"filter":"no-merges"}` 作為 JSON 字串填入 `request`。每頁最多 16 筆。若 `next_start` 有值，下一次在 `request` 中保留原本的 `filter`，帶入第一頁的 `anchor`，並以 `next_start` 作為 `start`。這樣翻頁期間即使分支有新提交，也能接續原本的歷史。

### 依作者與提交訊息搜尋

在檔案管理員對專案資料夾按右鍵，選「更多操作 → Git 狀態」。按 Ctrl+F 或 ⌘F 開啟提交搜尋，也可在「提交紀錄」按放大鏡。左欄輸入提交訊息，右欄輸入作者姓名或信箱。按 Tab 換欄，Enter 或右側放大鏡套用。輸入過程不會逐字啟動 Git。搜尋後可按方向鍵選取提交，按 Enter 看變更檔案，Esc 返回原搜尋結果。編輯時按 Esc 可撤銷尚未套用的變更。工具列的關閉按鈕會清除兩項條件。

搜尋需要目前執行 AgenticOS 的 Linux 環境已安裝 Git。若顯示「找不到可執行的 Git」，請檢查該環境的安裝狀態。Mac App 的 Linux 環境與 macOS 各自使用自己的執行檔。

```sh
agenticos --git-history "$PWD" --message '[UI]' --author '小明'
agenticos --git-history "$PWD" --filter first-parent --author 'dev@example.invalid'
```

兩個條件可分開使用，並用時須同時符合。訊息會比對主旨及內文，結果只顯示主旨。採用固定字串，英文字母不分大小寫。每項限單行非空白文字，UTF-8 最多 2,048 位元組。查詢不會修改索引、切換分支或連線到遠端。

可搭配 `all`、`first-parent`、`merges`、`no-merges`、`roots`、`ahead` 或 `behind`。切到分支、標籤或擱置清單會關閉搜尋。單檔模式需要沿更名紀錄追蹤，不可與提交搜尋合併使用。在這些清單按搜尋快捷鍵會回到整個專案的提交紀錄。

本機 MCP 沿用 `host_git_history_filter`。將下列物件編成 JSON 字串放入 `request`，並以 `path` 指定工作樹內的絕對目錄。

```json
{"filter":"all","message":"[UI]","author":"小明"}
```

CLI 每頁 32 筆，MCP 每頁 16 筆。續讀時保留相同查詢條件，使用回傳的 `next_start` 和 `anchor`。CLI 將兩者依序接在指令末尾。MCP 在 `request` 裡加入 `start` 和 `anchor`。若 `next_start` 為 null 就停止。變更條件時從第一頁重新查詢。將選中的提交 `id` 傳給 `host_git_commit_changes` 可繼續列出變更檔案。

## 批次更名預覽

在 Linux 上，Agent 可用 `host_rename_preview` 檢查同一資料夾的 1 至 64 個檔名。傳入絕對目錄 `path` 和 JSON 字串 `request`，內容與下列 CLI 的標準輸入相同，上限為 32 KiB。

```sh
echo '{"mode":"number","text":"旅行","start":"001","position":"after","names":["山.jpg","海.jpg"]}' | agenticos --files rename-preview-json "$HOME/Pictures"
```

範例依清單順序產生「旅行-001.jpg」和「旅行-002.jpg」。`before` 會把編號放在前面。其他模式包括 `prefix` 加前綴、`suffix` 加後綴和 `replace` 將 `text` 換成 `replacement`。檔案保留最後一段副檔名，資料夾使用完整名稱。

在檔案管理員多選項目後按 F2，選「移除前綴」或「移除後綴」。輸入要移除的文字，先預覽再套用。對應的 `strip_prefix` 和 `strip_suffix` 只移除一次完全相符的文字，區分大小寫。檔名中間的文字保留，資料夾比對完整名稱。若移除後主檔名為空，整批暫停套用。

例如下列預覽會將「報告-副本.pdf」改為「報告.pdf」，保留「報告-副本-定稿.pdf」。

```sh
echo '{"mode":"strip_suffix","text":"-副本","names":["報告-副本.pdf","報告-副本-定稿.pdf"]}' | agenticos --files rename-preview-json "$HOME/Documents"
```

`rows` 逐項列出 `old`、`new` 和 `state`。有名稱衝突、無效名稱、來源缺失或全部維持原名時，`token` 為空值。預覽不會寫入檔案。

### 套用、復原與重做

1. 確認預覽後，將相同的 `path`、`request` 和預覽傳回的 `token` 交給 `host_rename_apply`。來源或目標狀態改變時，請重新預覽。套用不覆寫既有檔案。
2. 檢查 `renamed`、`unchanged` 和 `failures`。每筆失敗的 `index` 從 0 開始，對應原始清單。若 `recorded` 少於 `renamed`，只有成功記錄的部分能透過工具復原。
3. 取得復原授權後，將 `path` 和這次的 `undo_id` 傳給 `host_rename_undo`。每個資料夾只保留最近一批紀錄。若 `undo_id` 為空值，請勿套用其他批次的識別碼。
4. 桌面與 Agent 共用紀錄。可用 `host_rename_undo_status` 查詢最近一批的 `id`、可復原數、原名占用數及變動數。復原前若有衝突，整批會停止。執行中發生錯誤時，檢查 `restored`、`remaining` 與 `error`，再查詢剩餘紀錄。
5. 復原後用 `host_rename_redo_status` 查詢同一個 `path`。確認 `ready` 大於零且 `occupied` 和 `changed` 都是零。使用者授權重做後，將這次的 `id` 作為 `redo_id`，連同 `path` 交給 `host_rename_redo`。核對 `redone`、`remaining` 及 `error`。重做完成後，若要復原，請重新取得復原識別碼。

在終端機可將相同的 JSON 送入 `agenticos --files rename-apply-json 目錄 預覽代碼`，復原時執行 `agenticos --files rename-undo-json 目錄 復原識別碼`，重做時執行 `agenticos --files rename-redo-json 目錄 重做識別碼`。僅需查詢時，MCP 連線可用 `--allow host_rename_preview,host_rename_undo_status,host_rename_redo_status`。詳見[復原與重做更名](../../docs/file-rename-redo.md)。

## 依檔案類別搜尋

在檔案管理器的條件或內容搜尋中，點選檔案圖示即可複選圖片、文件、音訊或影片。再點一次可取消該類別。分類沿用磁碟用量的副檔名規則，不讀取檔頭，只比對一般檔案。

可輸入 `type:images`、`type:documents`、`type:audio`、`type:video`、`type:archives`、`type:packages`、`type:disk-images`、`type:models`、`type:code`、`type:other`。多個類別符合任一即可，其他條件則須同時符合。例如要搜尋文件與程式碼中的文字，並排除日誌，可執行

```sh
agenticos --files search-content-json "$HOME" '年度報告' --filter 'type:documents type:code -ext:log'
```

MCP 的 `host_filtered_search` 將條件放在 `query`。使用 `host_filtered_text_search` 時，將條件放在 `filter`，搜尋文字放在 `query`。

## 接入 MCP

在支援標準輸入輸出的 MCP 用戶端登錄下列伺服器。請使用一般桌面帳號，只連接受信任的用戶端。工具會以目前帳號的權限執行，可以變更檔案、應用程式和系統狀態，請在用戶端設定操作確認。

```json
{"mcpServers":{"agenticos":{"command":"agenticos","args":["--mcp"]}}}
```

服務透過標準輸入輸出逐行交換 JSON-RPC，不開啟網路埠。每行最多 256 KiB，一般模式的工具參數都是字串。先完成 initialize 與 notifications/initialized，再用 tools/list 取得當前可用工具及參數，以 tools/call 呼叫。CLI 工具保留原名，例如 table_query 和 json_tools。已解鎖的 Linux 桌面會提供 desktop.* 與核心公告的 system.*。桌面及核心請求沿用桌面控制通道，序列化後上限為 4196 位元組，超時未確認時請先查閱工具紀錄，避免重複操作。工作階段限定的互動提問由桌面助理處理。

若桌面或核心工具的已保存結果超過 8,000 個 UTF-8 位元組，回覆會包含 `read_with`、`call_id`、`total_bytes` 和 `offset`。保持同一個桌面對話，將整個 `call_id` 和字串 `offset` 交給 `desktop.read_tool_result`。依序串接各頁 `chunk`，將 `next_offset` 原樣交給下一次要求，直到它是空值，再解析完整 JSON。這個參照限於原對話，不授權讀取其他對話或憑證內容。若使用允許清單，請確認已授權續讀工具。只需瀏覽應用程式時可使用 `desktop.search_apps`，以空白查詢及 `scope=all` 搜尋，從 `offset=0` 開始翻頁。

### 依參數找工具

手上有幾個欄位時，可用 `inputs:` 找出只需要其中部分或全部欄位的工具。加上 `brief:` 就能先看工具名稱與參數，避免把整份說明放入對話。

```sh
agenticos --find-tools 'brief:cli:inputs:text,pointer,mode=sort app:development.json'
```

這個例子可找到 `json_tools(mode, text)`、`json_pointer(pointer, text)` 和 `json_keys(pointer, text)`。若選擇排序，只傳 `mode` 和 `text`。若要進一步要求工具一定用到路徑，可加 `param:pointer`。需要完整參數集合恰好相符時，改用 `args:text,pointer`。無參數工具另用 `args:()` 查詢。

`inputs:` 最多接受 64 個不同欄位。只填欄位名稱與列舉選項，不要在搜尋時填入實際文件或密碼。欄位符合後，執行時仍會檢查值與權限。

當 Agent 知道需要哪個選項時，可以在查詢開頭加上 `param:參數名稱` 或 `param:參數名稱=選項`。只知道選項時可用 `param:*=選項` 搜尋任一參數。星號只能代替完整參數名稱，選項仍須完整相符。指定命名空間時要放在最前面。所有條件都必須符合，名稱和值區分大小寫。只有工具明列的選項才能用等號搜尋，任意文字欄位只能按名稱搜尋。

```sh
agenticos --find-tools 'cli:param:mode=regex param:filter'
agenticos --find-tools 'param:*=sort app:development.json' --json
```

第一個查詢會找出同時支援正規表示式與檔案篩選的工具。第二個查詢限定 JSON 應用程式內支援排序的工具。桌面工具目錄、內建 Agent、`desktop.find_tools`、`desktop.list_tools` 和按需 MCP 都能使用相同語法。以下為按需模式的呼叫參數。

```json
{"name":"agenticos.search","arguments":{"query":"cli:param:mode=sort param:text"}}
```

依照回傳的 `inputSchema` 填寫參數，並使用 `agenticos.call` 執行。查下一頁時保留查詢，將 `next_offset` 傳入 `offset`。篩選不會擴大連線權限。

## MCP 進度通知

依 [MCP 進度規格](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/progress)，在 `tools/list` 或 `tools/call` 的 `params._meta.progressToken` 提供字串或整數，並讓同時執行的要求使用不同代碼。省略代碼時只會回傳原本的結果。進度代碼會原樣出現在通知裡，請勿用檔名或工作內容當代碼。

以下範例適用於已初始化、允許 `json_tools` 的按需連線。工具回傳結果後，第一步取出文字，第二步計算摘要。

```json
{"jsonrpc":"2.0","id":17,"method":"tools/call","params":{"_meta":{"progressToken":"work-17"},"name":"agenticos.call","arguments":{"name":"json_tools","arguments":{"mode":"sort","text":"[3,2,1]"},"steps":[{"op":"select","pointer":"/text"},{"op":"sha256"}]}}}
```

用戶端會依序收到 `progress` 為 0、1、2、3 的通知，以及帶有原始要求識別碼 17 的最終回覆。以下是第一步轉換完成時的通知。

```json
{"jsonrpc":"2.0","method":"notifications/progress","params":{"progressToken":"work-17","progress":2.0,"total":3,"message":"已完成第 1 步轉換"}}
```

- 工具本身計一個工作單位，每個 `steps` 轉換再加一個單位。進度反映已完成的工作量，耗時可能因步驟而異。
- `host_file_sha256` 校驗一般檔案時會依讀取比例回報小數進度，中間通知至少間隔 200 毫秒。完整讀取並核對檔案版本後才算完成。
- 失敗時進度可能停在中途，請以最終回覆的 `error` 或 `result.isError` 判讀結果。取消時請使用原始要求的 `id`，例如本例的整數 17。

## 虛擬桌面名稱與順序

用 `desktop_workspaces` 取得編號、自訂名稱、視窗和目前桌面。將編號字串 `target`、新名稱 `name` 和清單版本 `revision` 傳給 `desktop_rename_workspace` 可替背景桌面命名，不會切換畫面。空字串恢復預設名稱。要調整順序時，改用 `desktop_reorder_workspace` 並提供 `source`、`target`、`order`。詳見[操作方式和版本檢查](../../docs/workspace-order.md)。

## 整組排列三或四個視窗

在快速搜尋中，依序搜尋同一背景桌面上已開啟的程式，每找到一個就按 F6 加入選取。按下列快捷鍵，或點底部對應的排列圖示。即使八個桌面都已使用，也可直接排列。

| 選取數 | 快捷鍵 | 格局 | 依選取順序放置 |
| --- | --- | --- | --- |
| 3 | F7 | `thirds` | 左、中、右各三分之一 |
| 3 | F8 | `left-stack` | 左側主窗、右上、右下 |
| 3 | Shift+F8 | `right-stack` | 右側主窗、左上、左下 |
| 3 | F9 | `top-stack` | 上方主窗、左下、右下 |
| 3 | Shift+F9 | `bottom-stack` | 下方主窗、左上、右上 |
| 4 | F7 | `grid` | 左上、右上、左下、右下 |

四種主窗配置都以第一個選取的視窗為主窗，與 `grid` 一樣沿用目標桌面的水平及垂直分隔線位置。`thirds` 使用等寬三欄。視窗分屬不同桌面、ID 重複、目標桌面有全螢幕視窗或任何一格小於應用程式最小尺寸時，整組維持原狀。成功時會展開選取的最小化視窗。背景排列保留目前桌面和輸入焦點，前景排列會聚焦清單中的第一個視窗。

先用 `agenticos --windows desktop list --json` 或 MCP 的 `desktop_workspaces` 確認程式所在桌面。以下操作只排列已開啟的視窗。

```sh
agenticos --windows arrange thirds terminal,files,monitor --json
agenticos --windows arrange left-stack text-editor,terminal,clock --json
agenticos --windows arrange top-stack text-editor,terminal,clock --json
agenticos --windows arrange grid terminal,files,monitor,clock --json
```

MCP 呼叫 `desktop_arrange_group`，傳入 `{"layout":"thirds","ids":"terminal,files,monitor"}`。回覆的 `desktop` 是目標桌面編號，`windows` 依指定順序列出各視窗的 ID、排列方式、座標和尺寸。

## 視窗置中與並排

寬螢幕可從標題列的排列子選單選擇「左側三分之一」、「中間三分之一」或「右側三分之一」，快捷鍵分別是 `Ctrl+Super+6`、`Ctrl+Super+7`、`Ctrl+Super+8`。三欄使用固定等分，不會更動雙窗並排比例。每次只移動指定視窗。若應用程式最小尺寸超過欄位可用範圍，該選項會停用。

在 Linux 桌面開啟標題列的排列子選單，選「視窗置中」，或按 `Ctrl+Super+5`。置中會保留浮動時的寬高。如果視窗已經最大化或貼齊，會先取回原浮動尺寸，並限制在目前可用工作區內。改變解析度後仍維持置中，按 `Ctrl+Super+↓` 可還原。

先用 `agenticos --windows list --all --json` 或 MCP 的 `desktop_windows` 取得已開啟的視窗 ID。下列範例假設終端機和時鐘已在同一個未鎖定的桌面開啟。

| 操作 | CLI | MCP 工具和參數 |
| --- | --- | --- |
| 讀取座標和尺寸 | `agenticos --windows geometry terminal --json` | `desktop_window_geometry` · `{"id":"terminal"}` |
| 貼齊中間三分之一 | `agenticos --windows tile terminal center-third --json` | `desktop_place_window` · `{"id":"terminal","placement":"center-third"}` |
| 置中 | `agenticos --windows tile terminal center --json` | `desktop_place_window` · `{"id":"terminal","placement":"center"}` |
| 左右並排 | `agenticos --windows pair columns terminal clock --json` | `desktop_pair_windows` · `{"axis":"columns","first":"terminal","second":"clock"}` |
| 指定並排比例 | `agenticos --windows pair columns terminal clock 60 --json` | `desktop_pair_ratio` · `{"axis":"columns","first":"terminal","second":"clock","percent":"60"}` |
| 左側占 55% | `agenticos --windows split columns 55 --json` | `desktop_split_windows` · `{"axis":"columns","percent":"55"}` |

想讓編輯器比終端機寬，可在視窗標題列的排列選單選「左側三分之二」（Ctrl+Super+9），再把終端機放在「右側三分之一」（Ctrl+Super+8）。反向配置使用「左側三分之一」（Ctrl+Super+6）和「右側三分之二」（Ctrl+Super+0）。按 Ctrl+Super+↓ 可還原浮動位置。跨欄排列與三欄共用間距，不會移動雙窗分隔線。

```sh
agenticos --windows tile text-editor left-two-thirds --json
agenticos --windows tile terminal right-third --json
```

單窗排列的 `placement` 可用 `left-third`、`center-third`、`right-third`、`left-two-thirds`、`right-two-thirds`、`center`、`floating`、`maximized`、`left`、`right`、`top`、`bottom`、`top-left`、`top-right`、`bottom-left`、`bottom-right`。請選擇目前桌面可見且允許排列的視窗。

指定比例時，`columns` 由左往右分配，`rows` 由上往下分配。`percent` 為第一個視窗占工作區的百分比，接受 0 到 100 的整數字串。桌面會依貼齊視窗的最小尺寸調整分隔線，回傳的 `position` 為實際像素座標。省略 CLI 的百分比或使用 `desktop_pair_windows` 可沿用該桌面的比例。兩種方式均可直接配置背景桌面。

要排列單一背景視窗，在快速搜尋輸入程式名稱，以 F6 選取其他桌面上已開啟的視窗。按 F7 置中、F8 最大化，或點選底部對應圖示。要回到原本的浮動位置，重新選取該視窗並按相同快捷鍵。已達八個桌面時仍可使用。選取兩個視窗時，F7 與 F8 則用於並排。

CLI 和 MCP 也可直接使用上表的 `tile` 與 `desktop_place_window`。先用 `desktop_workspaces` 確認目標視窗所在桌面。背景排列不切換桌面，也不改變焦點、顯示順序或最小化狀態。貼齊時依目標桌面的分隔線計算。若背景桌面有全螢幕視窗，請先離開全螢幕。CLI 與 MCP 重複指定同一位置會保持該位置，還原請指定 `floating`。

要在背景並排，先用 `desktop_workspaces` 查詢兩個已開啟視窗的 ID。兩者必須位於同一桌面。執行 `desktop_pair_windows` 或 CLI 的 `pair` 會保留目前桌面與輸入焦點，不會建立桌面。快速搜尋中可依序用 F6 勾選同一背景桌面的兩個支援程式，再按 F7 左右並排、F8 上下並排，或點選底部對應圖示。桌面已達八個時仍能操作。

並排時 `columns` 表示左右，`rows` 表示上下。第一個視窗位於左側或上方。`percent` 是 0 至 100 的整數字串，依各視窗最小尺寸調整。各桌面的分隔線獨立，同一桌面同方向的貼齊視窗共用分隔線。`pair` 回傳目標桌面的實際像素座標 `position`，`split` 只調整目前桌面。若操作結果未確認，先以 `desktop_window_geometry` 讀回兩個視窗的位置。

## 查詢 MCP 連線負載

初始化後，Agent 可透過 [MCP 資源](https://modelcontextprotocol.io/specification/2025-11-25/server/resources) 讀取目前連線的工作佇列。一般和按需模式都支援。即使 64 個名額已用完，這項查詢也不必排在工具後面。每次讀取只回傳統計，不傳送工作識別碼、參數、檔案路徑或工具輸出。

```json
{"jsonrpc":"2.0","id":"queue","method":"resources/read","params":{"uri":"agenticos://mcp/queue"}}
```

將回覆的 `result.contents[0].text` 解析為 JSON。若要探索可用資源，呼叫 `resources/list`。

| 欄位 | 判讀方式 |
| --- | --- |
| `running`、`queued`、`pending` | 執行中、排隊中及兩者合計。包含工具清單查詢。 |
| `maxPending`、`bytes`、`maxBytes` | 要求數上限、已接收且尚未釋放的原始要求位元組數及其上限。 |
| `parallelQueries`、`queuedQueries` | 此連線是否啟用並行查詢，以及排隊中符合額外工作者資格的要求數。 |
| `sample` | 尚未取樣或預算已清除時為 `null`。其餘時候提供最近一次的總名額 `workers`、調度原因 `reason`、經過毫秒數 `ageMs` 和是否仍有效 `fresh`。 |
| `cancelled`、`rejectedFull` | 此連線已收到有效取消通知的工作數，以及因容量不足而拒絕的要求數。重複取消同一工作只計一次。 |

當 `pending` 達上限或剩餘位元組不足時，先等既有要求回覆再送下一批。若 `sample.fresh` 為假，請忽略舊的名額數。讀取狀態不會觸發硬體取樣，也不會預留名額。處理取消通知後，執行中的工作仍須等到退出才會釋放容量。

### 訂閱佇列變動

在同一條 `--mcp` 標準輸入輸出連線上，先確認初始化回覆的 `capabilities.resources.subscribe` 為 `true`。送出 `notifications/initialized` 後，依 [MCP 資源訂閱規格](https://modelcontextprotocol.io/specification/2025-11-25/server/resources#subscriptions) 訂閱佇列。

```json
{"jsonrpc":"2.0","id":"watch","method":"resources/subscribe","params":{"uri":"agenticos://mcp/queue"}}
```

收到 `result: {}` 後，先用上面的 `resources/read` 讀取初始值。後續只要工作進出佇列、開始執行、有效取消、容量不足遭拒或調度取樣更新，伺服器就會傳送下列通知。請依 `method` 辨識通知，依 `id` 配對各筆要求的回覆。

```json
{"jsonrpc":"2.0","method":"notifications/resources/updated","params":{"uri":"agenticos://mcp/queue"}}
```

通知只含本連線的資源 URI。收到後再次讀取即可取得最新統計。約 40 毫秒內的變動會合併，因此可能看不到短暫的中間狀態。單純讀取與取樣時間流逝不會觸發通知。若要追蹤單筆工作的進度，請另用 `_meta.progressToken`。

```json
{"jsonrpc":"2.0","id":"stop","method":"resources/unsubscribe","params":{"uri":"agenticos://mcp/queue"}}
```

收到停止訂閱的成功回覆後，這條連線就不會再收到佇列通知。重複訂閱只會保留一份，重複停止也會成功。結束連線後自動釋放訂閱。缺少 URI 或型別錯誤會回覆 `-32602`，其他資源（含個別工具規格）會回覆 `-32002`。

本機一般與按需模式共用訂閱實作，設計參考 [LocalAI 的 MCP 服務](https://github.com/mudler/LocalAI/blob/master/core/services/localaitools/server.go) 與 [Codex App Server 的狀態查詢和更新通知](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#mcp-server-startup)。這兩個專案都不是執行相依套件。

## 取消 MCP 工具要求

同一條連線預設依序執行工具。若 Agent 需要在等待桌面或檔案操作時繼續處理小型查詢，可選用下列啟動方式。

```sh
agenticos --mcp --parallel-queries --allow document_create,text_stats,timestamp_convert,table_tools,table_query,table_join
agenticos --mcp --parallel-queries --defer-tools --allow document_create,text_stats,timestamp_convert,table_tools,table_query,table_join
```

啟用後，每條連線保留一個主工作者，依排隊量和系統負載最多同時執行四筆。有多筆查詢待處理時才增設第三、第四個工作者。主工作者以外的名額只接收整行不超過 16 KiB 且不含按需轉換步驟的純計算，包括 `color_contrast`、`text_stats`、`text_lines`、`text_frequency`、`timestamp_convert`、`uuid_inspect`、`data_checksums`、`data_codec`、`calculate`、`calculate_integer`、`json_pointer`、`json_keys`、`table_tools`、`table_query` 和 `table_join`。例如等待桌面確認時，可同時整理請求內附的 CSV、分組加總或跨表查找。桌面與檔案操作仍依序派送。若下一步依賴前一步的結果，請等收到回覆再送出。

有候選查詢時，同一條連線共用一份系統調度預算，最多每 250 毫秒取樣一次。可用核心數、CPU 等待、記憶體和 I/O 壓力，以及 cgroup 配額都會影響並行量。`AGENTICOS_MAX_PARALLEL_SAMPLES` 可設為 1 至 4，限制包含主工作者的總名額。設為 1 時由主工作者依序處理。降載時讓已派送的計算完成，資源恢復後會自動繼續派送積壓的查詢。並行上限降低時，系統會回收超過配額的閒置查詢執行緒。查詢佇列清空且一秒內沒有新的查詢通知時，系統也會回收額外的閒置執行緒。執行中的查詢會繼續完成。回收後不再定期喚醒，下一批查詢可在同一條連線重新擴充。

### 放電時的 Agent 調度

Linux 確認系統電池正在放電時，活動監視器的「資源壓力」頁會顯示剩餘電量。終端機可執行 `agenticos-monitor pressure --json`，本機 MCP 可呼叫 `system_pressure`。兩者都可讀取 `agent_dispatch.load.discharging_pct`。電量是主要限制時，`agent_dispatch.reason` 為 `battery`。

| 剩餘電量 | 唯讀工具並行量 | 新啟動的本機推論建議執行緒 |
| --- | --- | --- |
| 大於 15% | 沿用其他資源限制 | 沿用原設定 |
| 6% 至 15% | 可用名額的一半，向上取整 | CPU 預算的一半，至少一條 |
| 0% 至 5% | 一次一筆 | CPU 預算的四分之一，至少一條 |

調度器保留更嚴格的 CPU、熱區和記憶體等限制，讓已派送的工作完成。接上外部電源或開始充電時解除電池限制。每個程序最多快取電量兩秒。系統會略過標示為周邊的電池，若有多顆系統電池，則用總剩餘能量除以總滿充能量。缺少必要讀值或無法判定供電狀態時省略百分比，維持其他調度規則。

### 短時間資源等待

在支援 PSI 的 Linux 上，透過同一條 MCP 連線每秒呼叫一次 `system_pressure`，從第二次開始可查看 `agent_dispatch.load.recent_wait_pct`。其中 `window_ms` 是取樣間隔，`cpu`、`memory`、`io` 是期間至少一項工作因該資源而等待的時間百分比。CPU 等待率與 CPU 使用率是不同指標。

調度器在取樣間隔小於 500 毫秒時沿用上次結果，超過 2 秒則重新建立基準。CPU、記憶體、I/O 等待率任一達到各自的 50%、10%、30% 時，新一批唯讀工作的並行上限減半並向上取整。達到 80%、20%、60% 時，上限降為一個。若其他限制更嚴格，採用較低的上限。短暫等待不會中斷執行中的工作或調整模型推論執行緒。

### 群組記憶體事件

Linux 上的常駐服務也會比較目前 cgroup v2 的 [記憶體事件計數](https://docs.kernel.org/admin-guide/cgroup-v2.html#memory-interface-files)。只讀取本層的 `memory.events.local`。首次讀取或間隔超過 10 秒時重新建立基準，避免把歷史事件當成新壓力。缺少這個檔案時，仍依可用記憶體、配額與等待率調度。

使用同一條 MCP 連線呼叫 `system_pressure`，可從 `agent_dispatch.load.cgroup_memory_event` 查看近期事件。單次啟動的 CLI 不會繼承其他程序的取樣紀錄。沒有近期事件時，回覆會省略該欄位。

| 近期事件 | 調度方式 |
| --- | --- |
| `reclaim` | 偵測到 `high` 或 `max` 增加，接下來 2 秒最多使用一半的可用名額，奇數向上取整。 |
| `oom` | 偵測到 `oom` 或 `oom_kill` 增加，接下來 5 秒只保留主工作名額。 |

每次偵測到新事件會延長對應的降載時間，兩者重疊時優先採用 `oom`。期間推論前綴快取建議值為 128 MiB，不會強制重啟已載入的模型。降載時間結束後，下一次取樣會依當時的其他資源限制重新決定名額。

等待工具回覆時，仍可傳送 `ping` 檢查連線，或依 [MCP 取消規格](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation) 傳送取消通知。用戶端需按 JSON-RPC 的 `id` 配對回覆，因為 `ping` 的回覆可能先抵達。

```json
{"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":"job-17","reason":"使用者停止工作"}}
```

`requestId` 必須與原要求的 `id` 相同，包括字串或整數型別。通知不帶自己的 `id`。直接調用、按需調用和工具清單都適用。取消已結束或不存在的要求不會影響下一次操作。

- 排隊中的要求會立即移除，釋放容量。每條連線最多同時保留 64 筆工具要求，原始資料共 2 MiB，包含執行中的要求。超過上限時回傳錯誤碼 `-32000`。`error.data` 包含 `pending`、`maxPending`、`bytes` 和 `maxBytes`。若 `dispatched` 為 `false`，該筆尚未派送，可等其他要求完成後再送。
- 已執行的 CLI 工具會收到停止訊號。支援中斷的子程序會停止，多步轉換會在下一步開始前檢查取消狀態。已派送的桌面操作及不支援中斷的工作可能繼續完成。
- 取消通知本身沒有回覆。若取消在工具完成前生效，服務不會再傳回該筆結果。取消不會復原已發生的變更。寫入檔案或調整系統設定後，請先核對實際狀態再決定是否重試。

## 限定每個 MCP 連線的工具

若只需整理報表，可以讓該服務提供表格、文字統計及工具搜尋功能。先預覽清單，再用同一組選項啟動。

```sh
agenticos --local-tool --list --allow table_query,table_tools,text_stats,desktop.find_tools,desktop.list_tools
agenticos --mcp --allow table_query,table_tools,text_stats,desktop.find_tools,desktop.list_tools --page-size 16
```

- `--allow` 限定可列出、搜尋及呼叫的名稱。省略時包含全部可用工具。`--deny` 明確排除工具，兩者同時指定時排除優先。每個選項可重複使用或以逗號列出多個完整名稱，不接受萬用字元。CLI 名稱可用 `text_stats` 或 `cli.text_stats`，兩者套用相同限制。
- `--page-size` 可指定每頁 1 至 128 項，省略時維持一次列出全部。用戶端將 `tools/list` 回覆的 `nextCursor` 原樣傳入下一次的 `params.cursor`，直到回覆沒有 `nextCursor`。連線或可見目錄變動時，若收到 `-32602`，請從第一頁重查。分頁只改變單次傳輸量，若要縮小模型收到的工具集請使用 `--allow`。
- 設定只適用於這個服務行程。其他行程及獨立啟動的 CLI 各自取得可用工具。每個工具仍擁有原本的操作能力，例如允許開啟應用程式就能開啟多種已安裝程式。請按工作需求選擇工具並保留用戶端操作確認。

### 在本機搜尋目前可用的工具

`agenticos --local-tool --search` 從標準輸入讀取一份 JSON。它只查目前的工具目錄，不執行命中的工具。可使用和調用時相同的 `--allow` 與 `--deny`。使用者、桌面連線或執行環境變更後，請從第一頁重新查詢。

```sh
printf '%s\n' '{"query":"ids: app:表格資料品質","limit":16}' |
  agenticos --local-tool --search --allow table_profile,text_stats
printf '%s\n' '{"query":"options: param:to=csv"}' |
  agenticos --local-tool --search --allow table_query,table_tools,table_join
```

第一個查詢的 `tools` 為 `["cli.table_profile"]`。第二個查詢列出可選 CSV 的工具與參數選項。使用 `name` 呼叫工具，`id` 保留名稱空間。用 `app:office.*` 尋找辦公應用程式，用 `name:table_*` 篩選工具名稱。應用程式也可以使用中、英、日、韓文的完整顯示名稱。

| 查詢前綴 | 回傳內容 |
| --- | --- |
| `ids:` | 只回傳完整識別碼 |
| `brief:` | 名稱和參數名稱 |
| `options:` | 名稱、參數與可選值。空陣列表示未列舉選項 |
| `schema:` | 輸入規格與可用的註記，省略工具說明 |
| 省略前綴 | 完整的工具規格和說明 |

一般 MCP 和按需 MCP 皆可從初始化結果的 `capabilities.experimental` 確認是否支援 `agenticos/searchTools`。這個擴充方法的 `params`、CLI 的 JSON 輸入及按需工具 `agenticos.search` 的 `arguments` 採用同一格式。

```json
{"jsonrpc":"2.0","id":2,"method":"agenticos/searchTools","params":{"query":"brief: name:table_*","offset":0,"limit":16}}
```

`query` 最多 4,096 個字元。分頁從 0 開始，將 `next_offset` 傳回相同查詢的 `offset`，直至收到 null。每頁預設 3 筆，`ids:` 和 `brief:` 可指定 `limit` 為 1 到 128。其他檢視預設最多 3 筆。若 MCP 連線設有 `--page-size`，它同時決定預設值和上限。工具清單的 `nextCursor` 只適用於標準 `tools/list`。

### 按需搜尋與調用

按需模式將較長的語法說明留到需要時再讀。呼叫 `agenticos.search`，傳入 `{"query":"","help":"search"}` 查看篩選、分頁與多項查詢，或傳入 `{"query":"","help":"steps"}` 查看結果轉換語法。說明查詢不會派送工具，也不能與 names、offset 或 limit 合用。

如果用戶端會把整份目錄送進模型，可用 `--defer-tools` 讓 `tools/list` 固定只列出 `agenticos.search` 和 `agenticos.call`。原有設定仍會直接列出各工具。以下範例提供本機表格、JSON 與文字處理功能。

```json
{"mcpServers":{"agenticos":{"command":"agenticos","args":["--mcp","--defer-tools","--allow","table_query,table_tools,json_tools,json_patch,json_apply,text_stats"]}}}
```

在 `tools/call` 的 `params` 中先搜尋用途，再依回傳的 `tools[].name` 和 `inputSchema` 調用。以下兩行分別是搜尋及執行的參數。

```jsonl
{"name":"agenticos.search","arguments":{"query":"JSON 鍵名排序"}}
{"name":"agenticos.call","arguments":{"name":"json_tools","arguments":{"mode":"sort","text":"{\"z\":1,\"a\":2}"}}}
```

- `query` 支援完整名稱、用途及命名空間，空字串可瀏覽目錄。搜尋每頁預設 3 項，`--page-size` 可設 1 至 128。保留查詢，將回傳的 `next_offset` 整數傳入 `offset` 續查，直到 `next_offset` 為 `null`。桌面鎖定或工具清單變動後，請從第一頁重查。
- `agenticos.call` 的內層 `arguments` 為物件，值須為字串，無參數時傳入 `{}`。若已知道名稱及參數，可直接調用。服務每次都會重新核對允許清單、排除清單、工具可用性和參數。直接以原工具名呼叫 `tools/call` 會被拒絕。
- 按需模式須以 `--allow` 明列工具，排除優先。搜尋入口已內建，請勿加入 `desktop.find_tools` 或 `desktop.list_tools`。用戶端只會看到共用的調用入口，核准前請檢查內層名稱及參數。若依賴用戶端逐一授權不同工具，請保留一般模式。
- 可用 `agenticos --local-tool --list --defer-tools --allow json_tools,text_stats` 預覽入口。若要核對實際授權的工具及參數，移除 `--defer-tools` 後列舉。

### 執行前檢查工具參數

```sh
agenticos --local-tool --check uuid_generate '{"version":"v4","count":"2","format":"standard"}'
```

也可把最後一個參數換成 `-`，從標準輸入讀取 JSON。預檢會核對當下可用的工具和參數規格，成功時回傳 `schema_valid: true`、`dispatched: false`，不執行目標工具。規格不符時以非零狀態結束，診斷 JSON 寫至標準錯誤。工具若要求內嵌 JSON，預檢也會確認 `request` 的 JSON 語法與最外層型別。內容是否符合業務規則、檔案權限和執行結果仍要等正式呼叫才能確認。

### 在按需 MCP 預檢工具

啟用 `--defer-tools` 後，可在 `agenticos.call` 的外層 `arguments` 內加上布林值 `check_only: true`，與目標工具的 `name`、`arguments` 和選填的 `steps` 同層。以下是 `tools/call` 的 `params` 範例。

```json
{"name":"agenticos.call","arguments":{"check_only":true,"name":"json_tools","arguments":{"mode":"compact","text":"[1,2]"},"steps":[{"op":"select","pointer":"/text"}]}}
```

成功時 `structuredContent` 包含 `schema_valid: true`、`execution_state: "not_dispatched"` 與 `dispatched: false`。有提供轉換步驟時，`steps_checked` 會列出已檢查結構的步驟數。預檢不執行目標或轉換，因此不保證文字能解析、檔案能讀寫或結果含指定欄位。省略旗標或設為 `false` 會正式執行，並重新核對權限和規格。字串 `"true"` 和數字 `1` 都會被拒絕。

如果轉換設定錯誤，單筆預檢與正式調用都會在派送前回報 `step_issues`。例如傳入 `[{"op":"select"},{"op":"sha256"}]`，第一步缺少路徑，回覆的 `details` 會標明 `index: 0`、`reason: "missing_field"` 和 `field: "pointer"`。補上 `"pointer":"/text"` 即可選取文字欄位。若工具參數也有問題，同一份回覆會列出 `argument_issues`。只有確認 `dispatched` 為 `false` 才能據此判斷工具尚未執行。

### 依回覆修正工具參數

一般 MCP 與按需模式的 `agenticos.call` 都會在執行目標工具前檢查參數。若回傳 `isError: true`，且 `structuredContent.error` 為 `invalid_tool_arguments`，請先確認 `execution_state` 是 `not_dispatched` 且 `dispatched` 為 `false`。此時目標工具尚未執行，可依 `inputSchema` 及 `argument_issues` 修正後用新請求 ID 送出。其他錯誤未必能安全重送。

- `expected_object` 為真時，將參數改為 JSON 物件。按需模式要修改的是內層 `arguments`。
- `missing` 列出必填但未提供的欄位，`non_string` 列出需要改為字串的欄位。
- `invalid_choices` 依欄位列出允許選項。`unexpected_count` 是多餘欄位數，可對照 `inputSchema.properties` 移除。
- `invalid_json.request` 指出字串內的 JSON 問題。`invalid_syntax` 會附上解析器回報的行號 `line` 與位元組欄位 `column`。`expected_object` 表示需要物件，`string_instead_of_object` 表示解析後仍是字串，請檢查是否多做了一次 JSON 編碼。工時工具仍接受 TSV、班次陣列或報表物件，Office 與試算表保留空字串的預設參數。
- `duplicate_key` 表示同一物件內有重複鍵，包含解碼後相同的 Unicode 逸出寫法。`line` 與 `column` 指向第二次出現的鍵名結尾（從 1 起算，欄位以 UTF-8 位元組計）。請先確認要保留的值。此檢查適用於工具的 JSON `request`，不限制 JSON 工具要處理的 `text` 原文。
- `suggested_choices` 只在選項拼法有唯一對應時出現。例如 `Left_Main` 可對應 `left-main`。這是來自工具規格的建議，仍須核對意圖後自行重送。

例如呼叫 `uuid_generate` 時若傳入 `{"version":"4","count":2}`，需要補上格式、把數量改為字串，並選用支援的版本。修正後可傳入 `{"version":"v4","count":"2","format":"standard"}`。診斷不回傳輸入值或多餘欄位名稱。

### 在 MCP 回傳前整理資料

啟用 `--defer-tools` 時，`agenticos.search` 的 `transformable` 會列出本頁支援轉換的 CLI 診斷工具。呼叫 `agenticos.call` 時，將 `steps` 陣列和 `name`、`arguments` 放在同一層。省略 `steps` 就會照常回傳原始結果。

下例只回傳 `items` 的門市和營收統計。第一步從工具結果的 `text` 取出 JSON 字串，第二步擷取陣列，第三步按門市加總。

```jsonl
{"name":"agenticos.search","arguments":{"query":"cli.json_tools"}}
{"name":"agenticos.call","arguments":{"name":"json_tools","arguments":{"mode":"compact","text":"{\"items\":[{\"store\":\"甲\",\"amount\":2},{\"store\":\"甲\",\"amount\":3}]}"},"steps":[{"op":"select","pointer":"/text"},{"op":"select","pointer":"/items"},{"op":"table_query","from":"records","to":"csv","query":{"group_by":[1],"sum":[2]}}]}}
```

成功時 `structuredContent.text` 為 `store,count,sum_2` 與 `甲,2,5` 兩行 CSV，`bytes` 為文字的 UTF-8 位元組數。工具或轉換失敗時請檢查 `isError`。轉換只處理這次調用的結果，無法讀取對話歷史或呼叫其他工具。步驟需要的資料仍會在本機產生。

每次支援 1 到 8 步，步驟陣列壓縮成 JSON 後最多 4,096 位元組，輸入結果及每步輸出各限 256 KiB。可用 `agenticos --transform --help` 查看取欄、行篩選、表格查詢、編解碼及雜湊的設定。

### 在本機篩選工具結果

`filter` 依原有順序保留符合條件的整列。下例從巢狀訂單清單找出金額至少 100.50 的訂單，再只取編號。

```sh
printf '%s' '{"orders":[{"id":1,"total":"99.90"},{"id":2,"total":"100.50"}]}' | agenticos --transform '[{"op":"filter","rows_pointer":"/orders","pointer":"/total","test":"gte","value":"100.50"},{"op":"project","fields":[{"name":"編號","pointer":"/id"}]}]'
```

結果為 `[{"編號":2}]`。同一組步驟也可放進按需 MCP 的 `agenticos.call` 參數 `steps`。Agent 要處理已取得的完整工具結果時，使用 `desktop:transform_tool_result`，傳入 `call_id` 並將 `steps` 編碼成 JSON 陣列字串。外層若有 `stdout` 或 `text` 字串，先用 `select` 取出。

- `from` 預設為 `array`，也可填 `jsonl`。若指定 `rows_pointer`，會從輸入或每個 JSONL 物件取出指定陣列。條件中的 `pointer` 相對於每一列，空字串表示整列。
- `value` 一律填字串。文字比較可用 `eq`、`ne`、`contains`、`starts_with`、`ends_with`，區分大小寫。字串會先解碼，其他純量依原始文字比對，因此數字 1 和字串「1」都符合 `"value":"1"`。
- 數值比較可用 `num_eq`、`num_ne`、`gt`、`gte`、`lt`、`lte`。可處理十進位數字及其字串表示，保留整數和小數精度，不接受指數表示法。
- 多個篩選步驟依序套用。指定路徑缺漏、鍵名重複而無法判定、欄位為物件或陣列、數值條件遇到非數字時，整步失敗。沒有符合項目時回傳 `[]`。

### 從文字擷取欄位並按筆數排名

以下指令從日誌取出每個服務名稱，合併相同名稱後按出現次數排序。輸出為 `[{"service":"sync","count":2},{"service":"mail","count":1}]`。

```sh
printf '%s\n' 'service=mail' 'service=sync' 'service=sync' |
  agenticos --transform '[{"op":"regex_records","pattern":"service=(?P<service>[a-z]+)"},{"op":"group_count","fields":[{"name":"service","pointer":"/service"}]},{"op":"rank","pointer":"/count","limit":2}]'
```

MCP 的 `data_pipeline` 以 `text` 接受日誌，`steps` 傳入上述 JSON 陣列字串。若已透過 `regex_test` 取得 `records`，在 `agenticos.call` 的 `steps` 陣列中省略第一步，並為 `group_count` 加上 `"rows_pointer":"/records"`。模型可只讀取最後的排名。

`group_count` 支援 JSON 陣列與 `"from":"jsonl"`。各分組欄位的 `pointer` 相對於每筆資料，`name` 是輸出欄名，不能使用 `count`。空陣列會得到空陣列。數字保留原文，字串依解碼結果分組，缺欄會回報錯誤。

### 在本機取出排名前幾筆的結果

若要查詢耗時最長的兩項工作，可用 `rank` 依巢狀欄位排名，再用 `project` 只回傳名稱。以下範例會保留同分項目原本的先後順序，輸出 `[{"工作":"備份"},{"工作":"匯出"}]`。

```sh
printf '%s' '{"jobs":[{"name":"預覽","timing":{"ms":3}},{"name":"備份","timing":{"ms":"12.50"}},{"name":"匯出","timing":{"ms":12.5}}]}' | agenticos --transform '[{"op":"rank","rows_pointer":"/jobs","pointer":"/timing/ms","limit":2},{"op":"project","fields":[{"name":"工作","pointer":"/name"}]}]'
```

- `limit` 必填，範圍為 1 至 4096。每列都會檢查，排名時最多保留指定筆數。若最後一名同分，以先出現的資料優先。
- 預設按十進位數字由大到小排列，接受數字字串，不接受指數。要找最低幾筆可設 `ascending` 為 `true`。
- `text` 設為 `true` 時，按解碼後的文字順序比較，區分大小寫。純量與路徑規則同 `filter`，缺欄或遇到無法比較的值時不回傳部分結果。
- `from` 可選 `array` 或 `jsonl`。搭配 `rows_pointer` 可在多行的子陣列中取全體前幾名。先套用 `filter` 即可限定排名範圍。
- 按需 MCP 的 `agenticos.call` 接受同一組 `steps`。對話中的 `transform_tool_result` 可直接使用已存結果的 `call_id`，並以 JSON 字串傳入步驟。

### 各組取前幾名

在 `rank` 加入 `group_pointer`，即可在一次呼叫內選出每組的前 `limit` 筆。下例找出各部門耗時最長的工作，再用 `project` 只回傳部門與名稱。

```sh
printf '%s' '[{"dept":"設計","job":"預覽","ms":3},{"dept":"工程","job":"測試","ms":12},{"dept":"設計","job":"匯出","ms":9}]' | agenticos --transform '[{"op":"rank","group_pointer":"/dept","pointer":"/ms","limit":1},{"op":"project","fields":[{"name":"部門","pointer":"/dept"},{"name":"工作","pointer":"/job"}]}]'
```

輸出為 `[{"部門":"設計","工作":"匯出"},{"部門":"工程","工作":"測試"}]`。組別按首次出現的順序排列，各組同分時保留原始順序。使用 `jsonl` 時，同組可跨行及子陣列比較。省略 `group_pointer` 仍對全部資料排名。

分組欄位須存在且為 JSON 純量。字串依解碼後的內容分組，數字依原始寫法分組，數字 `1` 與字串 `"1"` 分屬不同組。所有組合計最多保留 4096 筆，超過上限會回報錯誤。直接 MCP 的 `data_pipeline`、按需 MCP 的 `agenticos.call` 和對話內的 `transform_tool_result` 都能使用這個步驟。

### 在同一步使用兩份工具資料

要比對同一份 JSON 中的原文與新版，可讓 `pointer` 和 `right.pointer` 分別指向兩個欄位。下例只輸出第二行的變更。

```sh
printf '%s' '{"old":"開頭\n舊文\n","new":"開頭\n新版\n"}' | agenticos --transform '[{"op":"text_diff","pointer":"/old","right":{"pointer":"/new"},"context":0}]'
```

| 步驟 | 第二份資料 | 輸出 |
| --- | --- | --- |
| `text_diff` | `right` 指定新版 | 統一格式差異，`context` 預設 3，可填 0 至 20 |
| `text_patch` | `patch` 指定差異檔 | 核對原文後的完整新版 |
| `table_join` | `lookup` 指定對照表 | 依 `from`、`lookup_format`、`to` 及 `join` 合併的表格 |

省略步驟最外層的 `pointer` 時，整份上一步輸出就是主資料。第二份資料可直接填入短字串，或填入帶有 `pointer` 的物件。兩個路徑都相對於這一步開始時的輸入，字串會自動解引號。按需 MCP 的 `steps` 也可使用這三種操作。

在 Agent 的 `desktop:transform_tool_result` 中，主資料由工具的 `call_id` 指定。第二份資料可以額外指定同一對話的呼叫 ID 或已保存的結果參照。下例以訂單結果為主資料，查找另一份價目表，再選出品號與單價。使用時請把 `prices` 換成實際價目表呼叫 ID，並將陣列序列化成 `steps` 字串。

```json
[
  {"op":"table_join","pointer":"/stdout","from":"csv","lookup":{"call_id":"prices","pointer":"/stdout"},"lookup_format":"csv","join":{"left":[1],"right":[1],"mode":"inner"},"to":"csv"},
  {"op":"table_query","from":"csv","to":"csv","query":{"header":true,"columns":[1,3]}}
]
```

這個例子假設訂單欄位是品號及數量，價目表欄位是品號及單價。`agenticos --tool-log --result` 搭配 `--transform` 時，第二份資料的 `call_id` 使用同一對話的工具紀錄參照。兩筆紀錄都必須成功、可供讀取，且各自不超過 256 KiB。一般 `--transform` 和按需 MCP 只處理本次輸入，不接受歷史參照。

### 從不同格式的工具結果選取可用欄位

當來源工具把同一項資料放在不同欄位時，使用 `coalesce` 依序檢查 1 至 16 個 JSON Pointer。例如先取即時量測，沒有資料時改用同一份回覆中的快取，再依數值取最高兩筆。

```sh
printf '%s' '{"live":[],"cached":[{"value":0},{"value":31},{"value":12}]}' |
  agenticos --transform '[{"op":"coalesce","pointers":["/live","/cached"],"skip_empty":true},{"op":"rank","pointer":"/value","limit":2}]'
```

預設略過缺欄、陣列越界與 `null`。開啟 `skip_empty` 也略過空字串、空陣列與空物件。`0`、`false` 和只含空白的字串仍是有效資料。所有欄位都缺值時會回報錯誤，若要保留資料列，可在 `default_json` 填入有效的 JSON 文字。例如填入字串 `"null"` 會輸出 JSON 的空值。

```sh
printf '%s\n' '{"display":"小林"}' '{"name":"小陳"}' '{}' |
  agenticos --transform '[{"op":"coalesce","from":"jsonl","pointers":["/display","/name"],"default_json":"null"}]'
```

上述結果為 `["小林","小陳",null]`。省略 `from` 時處理整份 JSON，指定 `array` 或 `jsonl` 時逐列選值並輸出陣列，另可用 `rows_pointer` 指定巢狀陣列。輸出保留 JSON 型別與數字精度。要將所選的 JSON 字串交給純文字步驟，可接上 `{"op":"select","pointer":""}`。

對話中的 `transform_tool_result`、MCP 的 `data_pipeline` 及按需調用的 `agenticos.call` 都支援這個步驟。它只在已取得的資料中選值，不會自動執行備援工具。查詢失敗、被查詢的鍵重複、路徑穿過非空純量或陣列索引格式錯誤時，流程仍然中止。

### 對齊不同版本的欄位

在 `project`、`group_count`、`dedup` 的 `fields` 或 `collect` 的 `items` 中，可將單一 `pointer` 改成 `pointers`，依序查找 1 至 16 條路徑。以下範例將新舊裝置編號合併計數。

```sh
printf '%s' '[{"id":"A"},{"device_id":"A"},{"id":null}]' |
  agenticos --transform '[{"op":"group_count","fields":[{"name":"裝置","pointers":["/id","/device_id"],"skip_empty":true,"default_json":"null"}]}]'
```

結果為 `[{"裝置":"A","count":2},{"裝置":null,"count":1}]`。備選路徑會跳過缺少的欄位及 null。`skip_empty` 可再略過空字串、空陣列、空物件。零與 false 仍是有效值。全部落空時，只有指定 `default_json` 才會使用該 JSON 文字。單一 `pointer` 照常保留 null。重複鍵、無效路徑、無法讀取的歷史結果或無效的內層 JSON 仍會中止轉換。

### 彙整多次量測，不重跑工具

在同一對話中，可用 `desktop:transform_tool_result` 的 `collect` 步驟讀取多筆成功的工具結果。假設三次量測的 `stdout` 都含有類似 `{"label":"第一次","usage":17}` 的 JSON 文字。將第一筆的呼叫 ID 或 `result_ref` 傳給外層 `call_id`，以下步驟序列化為 `steps` 字串，並將第二、三筆參照換成實際值。

```json
[
  {"op":"collect","items":[
    {"pointer":"/stdout","json_pointer":""},
    {"call_id":"history:snap:b","pointer":"/stdout","json_pointer":""},
    {"call_id":"history:snap:c","pointer":"/stdout","json_pointer":""}
  ]},
  {"op":"rank","pointer":"/usage","limit":2}
]
```

第一步按指定順序組成三筆量測的陣列，第二步取使用率最高的兩筆。省略項目的 `call_id` 會從這一步的輸入取值。`pointer` 指向要讀的欄位，空字串表示整份結果。只有當欄位內容是 JSON 字串時才加 `json_pointer`，例如填入 `/usage` 可直接取出其中的使用率。任何項目找不到、無權讀取或解析失敗，整組就會失敗，不會略過項目。

`agenticos --tool-log --result` 搭配 `--transform` 也可用同一組步驟。一般 `--transform`、MCP 的 `data_pipeline` 和按需調用的 `agenticos.call` 只讀取本次輸入，不接受額外的歷史參照。

若要改成具名物件，可為每一項指定唯一且非空白的 `name`。下例會保留編號的前導零與布林型別。

```sh
printf '%s' '{"job":{"id":"007"},"ready":false}' |
  agenticos --transform '[{"op":"collect","items":[{"name":"編號","pointer":"/job/id"},{"name":"完成","pointer":"/ready"}]}]'
```

輸出為 `{"編號":"007","完成":false}`。每步可取 1 至 16 項，每份來源與每步輸出上限為 256 KiB。

### 用套件名稱或 ID 找工具

只記得開頭時，可以在第一個詞末加一個星號。比如 `app:development.*` 搜尋開發工具，`app:JSON*` 搜尋顯示名稱或套件 ID 以 JSON 開頭的應用程式。英文字母不分大小寫。若名稱含空格，可以輸入第一個詞加星號，或直接輸入完整名稱。星號前必須有文字。

搜尋結果依套件 ID 排序，保留各套件原有的工具順序。多個套件共用的工具只列一次。附加用途關鍵字時，依關聯性排序。分頁時應沿用同一查詢。命令列請用引號包住查詢，避免 shell 展開星號。

```sh
agenticos --find-tools 'cli:app:games.*' --limit 2 --json
agenticos --find-tools 'app:development.* param:mode=from-entries'
agenticos --local-tool desktop.list_tools '{"query":"app:星光*","offset":"0"}'
```


在桌面「Agent 工具目錄」的搜尋欄輸入 `app:development.table`，可查看表格查詢、跨表查找、格式轉換等工具與參數。內建 Agent 的 `find_tools`、`list_tools`、一般 MCP 和按需 MCP 都接受相同查詢。可在前方加 `cli:` 或 `desktop:` 限定命名空間。

```sh
agenticos --find-tools app:development.table --json
agenticos --local-tool desktop.find_tools '{"query":"app:development.uuid"}'
agenticos --local-tool desktop.list_tools '{"query":"cli:app:office.suite","offset":"0"}'
```

使用按需 MCP 時，傳入 `{"name":"agenticos.search","arguments":{"query":"app:development.json"}}`。用同一查詢搭配 `next_offset` 續查，從 `tools` 取得名稱和 `inputSchema`，再交給 `agenticos.call`。查詢不會授權或執行任何工具。

| 套件查詢 | 可查到的操作 |
| --- | --- |
| `app:office.suite` | Word、PowerPoint、Excel 的讀取、儲存、更新與 PDF 匯出 |
| `app:media.player` | 播放狀態、佇列、音軌、字幕、跳轉與播放設定 |
| `app:studio.notebook` | 查詢版本、讀取欄位及呼叫已宣告的動作 |
| `app:development.checksums` | 文字、編碼資料及檔案校驗 |

索引涵蓋內建套件。結果依平台、可用程式和連線權限過濾。套件查詢不代表已安裝，請用 `desktop.search_apps` 核對。沒有專用工具的套件，在桌面解鎖且已授權時，可透過 MCP 查到 `desktop.describe_app` 和 `desktop.open_app`。未知套件 ID 或沒有可用工具時，清單為空。

### 本機搜尋

不需開啟對話視窗。搜尋可用用途或完整識別碼，支援 `cli:`、`desktop:`、`system:` 前綴。未解鎖時不會列出需要該桌面工作階段的工具。

```sh
agenticos --local-tool desktop.find_tools '{"query":"CSV 平均"}'
agenticos --local-tool desktop.list_tools '{"query":"cli:","offset":"0"}'
```

`desktop.find_tools` 最多回傳 6 筆。將 `matches` 中的 `mcp_name` 用作 `tools/call` 的名稱，依 `tool.parameters` 填入參數。`desktop.list_tools` 每次列出最多 16 個識別碼，`mcp_names` 可直接呼叫。若有更多結果，將 `next_offset` 轉為字串，保留原查詢交給 `desktop.list_tools` 續查。

### 用戶端設定範例

[Codex 的 MCP 設定](https://developers.openai.com/codex/mcp/)支援工具允許與排除清單。下例在啟動 AgenticOS 時即限制服務可用的工具。

```toml
[mcp_servers.agenticos]
command = "agenticos"
args = ["--mcp", "--allow", "table_query,text_stats,desktop.find_tools"]
```

[LocalAI 的 MCP 設定](https://localai.io/docs/features/mcp/)可透過標準輸入輸出啟動本機工具。請確認執行 LocalAI 的環境有安裝 AgenticOS 指令。以下內容放入模型的標準輸入輸出服務設定。

```json
{"mcpServers":{"agenticos":{"command":"agenticos","args":["--mcp","--allow","table_query,text_stats,desktop.find_tools"]}}}
```

## 開啟與操作應用程式

在已登入並解鎖的 Linux 桌面上，用 `desktop.search_apps` 查詢套件 ID。以下範例假設已安裝記事本。先執行前兩行，確認版本、動作和欄位，再依使用者要求寫入。

```sh
agenticos --local-tool desktop.search_apps '{"query":"記事本","scope":"installed","offset":"0"}'
agenticos --local-tool desktop.describe_app '{"id":"studio.notebook"}'
agenticos --local-tool desktop.invoke_app_action '{"id":"studio.notebook","revision":"1","action":"save","input":"週五整理報表"}'
agenticos --local-tool desktop.read_app_field '{"id":"studio.notebook","field":"entries","offset":"0"}'
agenticos --local-tool desktop.open_app '{"id":"studio.notebook"}'
```

- `desktop.describe_app` 列出檢視類型、版本、宣告的欄位及動作。套件標籤和欄位內容都是資料，不應當作操作指令。
- `desktop.invoke_app_action` 與桌面按鈕使用相同的儲存流程。`revision` 請傳入字串，版本不同時先重新查詢。只有 `requires_input` 為真才傳入內容，最多 2048 個 UTF-8 位元組，其餘動作傳入空字串。逾時時先讀取欄位確認，避免重複寫入。
- `desktop.read_app_field` 對清單每頁最多回傳 32 筆，沿用回傳的 `next_offset` 取得下一頁。文字和數字使用位移 `"0"`。過長的單筆結果仍使用工具結果分頁。
- `desktop.open_app` 會請前景桌面顯示已安裝的應用程式。`view_sent` 表示已送出畫面，載入可能仍在進行。若要查看剛寫入的資料，可以再次開啟。此操作不會自動安裝套件。
- 欄位與動作僅限套件宣告的表單介面。沒有宣告動作的網頁、系統面板及原生應用程式可透過 `open_app` 開啟，個別功能請查詢 `tools/list`。此介面不執行任意程式或網頁腳本。

## 日期與時間回歸測試

在 Linux 執行 `sh tests/date_time_regression.sh target/debug/agenticos`，可一併驗證行事曆查詢與寫入、夏令時間切換、ISO 週日期和年序日。行事曆測試使用獨立的暫存資料。日期換算會比對 2000 至 2399 年每年的年初、二月最後一天和年末。

安裝 Playwright、Chromium 與 WebKit 後，執行 `node tests/local_tools_smoke.cjs target/debug/agenticos` 可比對桌面和 CLI 結果，並檢查 MCP 的工具探索、分頁與呼叫。

## Word 與 PowerPoint 段落行距和縮排

在「常用」選擇首行縮排或懸掛縮排。CLI 和 MCP 可在段落編輯項目加入 `indentFirst`，接受 -72 到 72 的整數點數字串。正值內縮，負值凸出，`"0"` 對齊其他行，`"inherit"` 恢復繼承。以書目為例，`"indentLeft":"18","indentFirst":"-18"` 會讓後續各行比首行內縮 18 點。[段落設定與完整範例](../../docs/office-paragraph-spacing.md)

開啟 DOCX 或 PPTX，選取要編輯的段落，在「常用」工具列的「行距」選單選擇 1、1.15、1.5 或 2 倍。行距套用至整個段落，選取一部分文字也一樣。可復原或重做，並在存檔前預覽。選「繼承」可移除段落直接設定的行距，改由文件樣式決定。這不會清除段前與段後間距。

使用 MCP 的 `office_read` 取得 `revision`、`part` 與段落的 `id`、`text`。以下範例只改行距，請以實際版本和文字替換範例值。將 JSON 編碼成 `request` 字串傳給 `office_read` 並加上 `preview: true` 可先預覽。另存使用 `office_save`，更新原檔使用 `office_update`，存檔時移除 `preview`。

```json
{
  "revision": "讀取時取得的版本",
  "edits": [
    {"part":1,"id":"body/1","before":"會議紀錄","text":"會議紀錄","lineSpacing":"1.5"}
  ]
}
```

CLI 可將以上內容存成 `edit.json` 後執行 `agenticos --office save /文件/原稿.docx /文件/新版.docx --stdin < edit.json`。簡報使用相同欄位，請取用對應投影片的段落識別碼。

`lineSpacing` 使用字串 `"1"`、`"1.15"`、`"1.5"`、`"2"` 或 `"inherit"`。省略時保留原設定。固定行高及其他尚未支援的自訂值會顯示為「自訂」，讀取結果為 `"unsupported"`，請勿將該值寫回。

## Word 與 PowerPoint 字數統計

在編輯器底部按「字數統計」，可檢查全文的字詞、字元、不含空白字元及非空段落數。簡報還會顯示目前投影片的字詞數。統計包含編輯中的修改，無須先儲存。

```sh
printf '%s' '{"statistics":true,"part":2}' | agenticos --office read /home/agenticos/簡報.pptx --stdin
```

本機 MCP 使用 `office_read`，`path` 填絕對路徑，`request` 填上述 JSON 字串。Word 可省略 `part`，簡報從 1 起算。`statistics` 是全文，`part_statistics` 是指定投影片或 Word 全文。兩者皆提供 `words`、`characters`、`nonspace`、`paragraphs`。可帶入 `revision`、`edits` 與 `append` 核對草稿。請與搜尋、預覽及定位分開要求。

範圍與編輯器可讀取的文字區塊一致，包含正文、表格及投影片文字物件。漢字和假名逐字計，其他連續字母與數字合計一詞，字中撇號不拆詞。字元按 Unicode 碼點計，不額外加入段落分隔符。分詞結果可能與其他辦公軟體不同。

## 跳至指定播放時間

在 Linux 桌面播放器點擊播放時間，或在 Mac App 播放器點擊開啟檔案旁的時鐘。兩者都可以按 Ctrl+G，輸入以下任一格式後按 Enter 或勾號跳轉，按 Esc 取消。

- `1:23` 或 `1:02:03.500` 從開頭定位。
- `+2:00` 快轉兩分鐘，`-0:30` 倒退三十秒。位移量須大於零且不超過片長。
- `75%` 跳到全片的四分之三。可輸入 0 到 100 的整數百分比，跳到結尾可能會播放下一首。

僅限可定位且已知片長的媒體。Mac App 切換曲目時會取消尚未送出的時間。

命令列可用 `agenticos --media-queue seek-time 1:23.5 --json`。本機 MCP 的 `media_seek` 接受 `{"position_ms":"1:23.5"}` 或原有的 `{"position_ms":"83500"}`。先用 `desktop_media_status` 確認可定位，回傳 `observed` 為真才代表已確認位置。

### 插入 PowerPoint 文字方塊

用 `office_read` 讀取指定頁的 `slide_geometry.next_id`，將這個值填入 `slide_objects` 的 `id`。加入 `insert_text` 會建立原生文字方塊，內容需為非空白單行文字，上限 8192 個 UTF-8 位元組。物件 ID 在同頁不可重複。若回覆沒有 `next_id`，此頁無法新增。

```json
{"revision":"請換成讀取的版本","part":2,"page":2,"preview":true,"slide_objects":[{"part":2,"id":3,"x":720000,"y":900000,"w":3600000,"h":900000,"insert_text":"下季工作重點"}]}
```

可以用相同的請求透過 `office_read` 預覽，再移除 `preview` 交給 `office_update`。儲存後請重新讀取文件。調整已存方塊位置時省略 `insert_text`，修改文字則使用 `blocks` 中的段落 ID 與 `edits`。

在 `office_read`、`office_update`、`office_save` 或 PDF 匯出請求中，可用 `slide_layers` 指定物件由後至前的順序。每頁最多出現一次，每組必須列出 2 至 256 個互異的 `slide_geometry.objects[].id`，未列入的物件保留原層位。下例將第 2 頁物件 7 放在 3 的後方。可先用 `office_read` 加上 `preview: true` 與 `page: 2` 確認畫面。

```json
{"revision":"請換成讀取的版本","part":2,"slide_layers":[{"part":2,"ids":[7,3]}]}
```

同一批次的文字修改沿用重排前的段落 ID。存檔後必須重新讀取段落 ID 和版本。

依投影片對齊時，從 `office_read` 回傳的 `slide_geometry` 取得頁面尺寸和物件座標。水平靠左、置中、靠右分別用 `x = 0`、`round((width - w) / 2)`、`width - w`。垂直方向使用相同公式，將 `x、width、w` 換成 `y、height、h`。一公分等於 360000 EMU。將更新後的 `part、id、x、y、w、h` 放進 `slide_objects`，連同原本的 `revision` 交給 `office_update`。

在簡報的「物件格式」中多選兩個物件，從「排列選取物件」選「交換位置」。選取三個以上時，改用「依選取順序輪換位置」。例如依序選取 A、B、C，A 移到 B 的左上角，B 移到 C 的左上角，C 移到 A 的左上角。整批可一次復原。

Agent 可從 `office_read` 取得同頁物件的原始座標，保留各自的 `part、id、w、h`，將每個物件的 `x、y` 改為下一個物件的原始座標，最後一個使用第一個的座標。確認所有物件均在頁面內後，將整組 `slide_objects` 與原始 `revision` 一次送交 `office_update`，省略 `slide_layers` 以保留圖層順序。

新增圖案時使用同一頁的 `next_id`。欄位 `insert_shape` 接受 `rect`、`roundRect`、`ellipse`、`triangle`、`diamond`、`rightArrow`、`star5`。可選填 `fill`（預設 `#4472C4`）及置中的 `insert_text`。存檔後移動或縮放請省略這三個新增欄位。

```json
{"revision":"請換成讀取的版本","slide_objects":[{"part":2,"id":4,"x":720000,"y":1800000,"w":2400000,"h":900000,"insert_shape":"rightArrow","fill":"#208C8A","insert_text":"下一步"}]}
```


### 移動與縮放 PowerPoint 物件

用 `office_read` 讀取指定 `part` 的 `revision` 與 `slide_geometry`。其中 `width`、`height` 是投影片尺寸，`objects` 列出最多 256 個可調整的頂層圖形、文字方塊與圖片。使用物件的 `id`，不要套用段落編號。座標原點位於左上角，單位為 EMU，每毫米 36000。範例將第二頁的物件移到距左方 10 mm、上方 15 mm 的位置，尺寸設為 100 × 40 mm。

```json
{"revision":"請換成讀取的版本","part":2,"page":2,"preview":true,"slide_objects":[{"part":2,"id":2,"x":360000,"y":540000,"w":3600000,"h":1440000}]}
```

請換成實際頁碼和物件 ID。僅移動時保留原本的 `w`、`h`。將 JSON 字串交給 `office_read` 的 `request` 預覽，移除 `preview` 再透過 `office_update` 儲存。CLI 可將相同 JSON 傳給 `agenticos --office update /絕對路徑/簡報.pptx --stdin`。一次最多修改 256 個物件，先套用投影片排列及新增頁，再依新頁碼調整物件。物件須完整位於投影片內。`lockAspect` 為真時只能等比例縮放。群組內、已旋轉、鎖定及缺少明確座標的物件不列入。

桌面上先產生預覽，再拖曳物件或右下角控制點。按住 Shift 拖曳控制點可等比例調整。選取物件後用方向鍵移動 1 mm，Shift 加方向鍵移動 10 mm，Alt 加方向鍵調整大小。按 Esc 可取消尚未放開的拖曳。

### 調整 PowerPoint 播放順序

先用 `office_read` 取得已儲存 PPTX 的 `revision` 和 `parts`。例如把第三頁移到第一頁，可將下列 JSON 編碼成 `request` 字串，傳給 `office_read` 預覽。

```json
{"revision":"請換成讀取的版本","slide_order":[3,1,2],"part":1,"preview":true,"page":1}
```

確認後移除預覽欄位，保留版本和排列，交給 `office_save` 另存或 `office_update` 更新原檔。CLI 可將同一份 JSON 送入 `agenticos --office update /絕對路徑/簡報.pptx --stdin`。只須套用一次，存檔後請重新讀取版本。每個原頁碼必須出現一次，從 1 開始。先重排既有頁面，再處理 `append`，文字修改與搜尋均依新頁碼定位。跨節移動時各節頁數維持不變，自訂放映清單保留原順序。

桌面版在頁碼欄輸入目的頁碼後按「移至」，可連續移動並預覽，按儲存才寫入。請先儲存尚未寫入的文字及新增頁面。

在「檢視」的「投影片瀏覽」按「多選」，可逐張點選或取消。也可按住 Ctrl 或 ⌘ 點選，按住 Shift 選取連續範圍。選好後按「移至最前」、「移至最後」，或拖曳選取的縮圖到其他頁。整組會保留目前頁序，移動後仍保持選取。「清除選取」會結束多選，「還原順序」會撤回尚未儲存的重排。

例如從四張投影片中先點第 4 張再點第 2 張，移至最前後的順序是第 2、4、1、3 張。Agent 可傳入 `"slide_order":[2,4,1,3]` 取得相同結果。

在投影片瀏覽模式多選後，按「前移一頁」或「後移一頁」可分別移動每一段。已碰到首頁或末頁的段落會留在原位，其他段落仍可移動。移動後會保持選取，直到清除選取或離開瀏覽模式。

CLI 與 MCP 的 `office_read`、`office_save`、`office_update` 可指定 `slide_step`。例如以下操作會將第 2、4 張各前移一頁，四張投影片會排成 2、1、4、3。

```json
{"revision":"請換成讀取的版本","slide_step":{"pages":[2,4],"direction":"up"}}
```

`direction` 用 `up` 或 `down`，`pages` 指定 1 至 10000 個不重複的頁碼。若已傳入 `slide_order`，頁碼從該排列的第 1 張算起。預覽後可用傳回的完整 `slide_order` 配合原本的 `revision` 儲存，不要再次附加 `slide_step`。逐頁移動不可與反轉、標題排序或整組搬移合用。

若只想排序不相鄰的頁面，請在「投影片瀏覽」多選至少兩張，按「標題 ↑」或「標題 ↓」。例如第 2、4 頁分別是「章 10」和「章 2」，升冪會交換這兩頁，第 3 頁保持原位。標題相同的頁面維持原來先後，沒有文字的頁面會排到選取位置的最後。排序後可接著調整同一批投影片，儲存前仍可還原順序。

CLI 及 MCP 可用下列請求預覽，降冪時把 `title_asc` 改成 `title_desc`。選取 2 至 10000 個不重複的頁碼。排序以當前草稿的頁序為準，輸入陣列的順序不影響結果。若要將所選頁面原位反轉，可用 `reverse`。

```json
{"revision":"請換成讀取的版本","slide_step":{"pages":[2,4],"direction":"title_asc"},"part":2,"preview":true,"page":2}
```

連續移動多張投影片時，可使用 `slide_move`。例如將第 2 至 4 張移到最前面，原有三張的相對順序不變。

```json
{"revision":"請換成讀取的版本","slide_move":{"start":2,"count":3,"to":1},"part":1,"preview":true,"page":1}
```

`start` 是原本的起始頁，`count` 是張數，`to` 是移動後的起始頁。三者皆從 1 起算，來源與目的範圍都必須落在原有頁數內。每次請擇一使用 `slide_move` 或 `slide_order`。桌面版先切到要移動的第一張，在頁碼欄輸入目的頁，設定「從本頁起移動張數」後按「移至」。每次移動後張數會回到 1。

### 依投影片標題排序

簡報編輯器從目前頁面起，輸入至少兩張，按「標題 ↑」或「標題 ↓」預覽。可直接切換方向，按「還原順序」回到已儲存的排列。排序前請先儲存新增頁面及文字變更。

透過 `office_read` 預覽第 2 至 4 張的標題升冪排列，將下方 JSON 編碼為 `request` 字串。CLI 的 `--office read` 可用 `--stdin` 傳入同一份 JSON。

```json
{"revision":"請換成讀取的版本","slide_sort":{"start":2,"count":3,"descending":false},"part":2,"preview":true,"page":2}
```

`start` 從 1 起算，`count` 為 2 至 10000，不可超出原有頁數。`descending` 設為 true 即可降冪排列。優先採用標題或置中標題的首個非空段落，否則採用一般文字方塊的首個非空段落，略過日期、頁碼、頁首頁尾。數字按自然順序比較，忽略全半形與大小寫差異。同值維持原順序，無文字的頁面在兩個方向都排到所選範圍末尾。

預覽會傳回完整的 `slide_order`。可將此排列和原本的 `revision` 交給 `office_save` 或 `office_update` 儲存。若同時指定 `slide_order` 和 `slide_sort`，先套用排列再依標題排序。不可同時指定 `slide_move` 或 `slide_reverse`。

### 凍結 Excel 窗格

使用 `spreadsheet_read` 取得版本，把下列 JSON 換成實際版本後編碼為 `request` 字串即可預覽。確認後交給 `spreadsheet_update` 儲存。CLI 使用 `agenticos --spreadsheet update /絕對路徑/營收.xlsx --stdin`，標準輸入為相同 JSON。

```json
{"revision":"請換成讀取的版本","sheet_ops":[{"op":"freeze","sheet":0,"rows":1,"columns":1}]}
```

`sheet` 從 0 起算，`rows` 是從上方凍結的列數，`columns` 是從左方凍結的欄數。兩者皆填 0 取消凍結。讀取結果的 `frozen.rows` 和 `frozen.columns` 會回傳實際設定。若資料頁不含固定的標題，`frozen.headers` 會另外附上格式化的文字。前 `top` 列含左上角與欄名，接著是當頁每列左方的 `left` 欄。最多補傳 8 列與 4 欄，不改變 `cells` 的索引。

### 讀取 Word 文件大綱

在 `office_read` 的 `request` 傳入 `{"outline":true}`，或由 CLI 執行下列指令。

```sh
printf '%s' '{"outline":true}' | agenticos --office read /home/user/報告.docx --stdin
```

`outline` 陣列列出正文標題的段落 `id`、大綱層級 `level`（1 至 9）、`text` 和段落位移 `offset`。超過 256 字元的標題以 `truncated` 標記。每批最多 256 筆。若 `next_offset` 有值，將它填入下一次的 `offset`，同時帶入原回覆的 `revision` 和相同草稿。

要讀取完整段落，移除 `outline`，以該標題的 `offset` 和文件的 `revision` 執行一般讀取。表格內的標題不列入大綱，請使用回傳的位移定位。

### 設定 Word 正文的大綱層級

一般讀取的 `blocks[].outlineLevel` 是段落直接指定的層級。`inherit` 代表沿用樣式，實際標題層級可用 `outline: true` 查詢。在 `office_read` 預覽草稿或用 `office_update`、`office_save` 寫入時，`edits[].outlineLevel` 接受字串 `"1"` 到 `"9"`、`"body"`（本文）與 `"inherit"`（移除直接設定）。只修改層級時，將讀到的段落原文同時放進 `before` 及 `text`。此功能限可編輯的正文段落。

```json
{"revision":"請換成原檔版本","edits":[{"part":1,"id":"body/3","before":"營收概況","text":"營收概況","outlineLevel":"2"}]}
```

### DOCX 段落分頁

在「常用」的「分頁設定」選單調整目前正文段落。用 `office_read` 讀取 `blocks[]`，再透過 `office_update`、`office_save` 或 `agenticos --office update /home/user/報告.docx --stdin` 傳入同名欄位。

| 欄位 | 功能 |
| --- | --- |
| `keepNext` | 與下段同頁，適合標題和緊接的內文 |
| `keepLines` | 段落不分頁 |
| `pageBreakBefore` | 段前分頁，讓章節從新頁開始 |
| `widowControl` | 孤行控制，減少頁首或頁尾只出現一行的情況 |

`on` 開啟，`off` 明確關閉，`inherit` 移除直接設定並沿用樣式。省略的欄位保留原設定。讀到 `unsupported` 時請略過該欄位。

```json
{"revision":"請換成原檔版本","edits":[{"part":1,"id":"body/3","before":"營收概況","text":"營收概況","keepNext":"on","pageBreakBefore":"on"}]}
```

### XLSX 篩選檢視

將以下請求交給 `spreadsheet_read` 或透過標準輸入傳給 `agenticos --spreadsheet read /home/user/業績.xlsx --stdin`。範例讀取第一張工作表 B3 至 F100，保留 C 欄為北區或南區且 E 欄已出貨的資料。

```json
{"filter_range":{"sheet":0,"row":3,"column":2,"bottom":100,"right":6,"criteria":[{"column":3,"values":["北區","南區"]},{"column":5,"values":["已出貨"]}]}}
```

工作表從 0 起算，列與欄使用從 1 起算的絕對位置。首列用於 `headers`。各條件依顯示字串精確比對，空白寫成空字串。回覆有 `matches`、資料總筆數 `total`、最多 28 筆 `rows`（原始 `row` 與 `cells`，結果文字每格最多 768 位元組）。將 `next_offset` 填入 `filter_range.offset` 並在外層帶回 `revision` 即可接續讀取。可搭配外層的草稿 `edits` 和 `sheet_ops`。

在 `filter_range` 內加入 `"choices":3` 改為查詢 C 欄候選值與次數。計數會排除該欄自己的篩選條件。若 `clipped` 為真，加入 `query` 以不分大小寫的子字串縮小候選清單。每欄最多選 256 個值，範圍最多 32 欄、十萬個資料格。此查詢不會改寫工作表。

### XLSX 篩選結果排序

在欄位選單勾選「排除勾選值」後，按「套用」即可保留其餘所有值，包含候選清單未列出的值。搜尋只縮小候選清單，先前勾選的值仍會保留。CLI 與 MCP 可在每個條件中獨立設定 `exclude`，預設為 `false`。例如以下條件保留北區，並排除 E 欄空白及已取消的資料。

```json
{"filter_range":{"sheet":0,"row":1,"column":1,"bottom":300,"right":5,"criteria":[{"column":3,"values":["北區"]},{"column":5,"values":["","已取消"],"exclude":true}]}}
```

在篩選檢視點選欄名，可選「重複值」或「只出現一次」。再點一次取消，或用「清除篩選」一起清除。Agent 可在 `spreadsheet_read` 的 `filter_range` 傳入 `frequency`，一次指定一欄。先套用 `criteria`，再依公式重算後的顯示文字精確比對，忽略空白與空字串。候選值查詢 `choices` 須分開送出。

以下查詢第 2 欄所有重複值，含首次出現的列。改用 `unique` 則只列出出現一次的值。排序和分頁在統計後進行，原始列號不變。

```json
{"filter_range":{"sheet":0,"row":1,"column":1,"bottom":300,"right":5,"frequency":{"column":2,"mode":"duplicate"}}}
```

在 `spreadsheet_read` 的 `filter_range` 內傳入 `sort` 陣列，依序指定主要與次要欄。欄號使用工作表絕對位置，不得重複或超出選區。`descending` 預設為 `false`。以下範例先依第 2 欄升冪，同值再依第 5 欄降冪。

```json
{"filter_range":{"sheet":0,"row":1,"column":1,"bottom":300,"right":5,"sort":[{"column":2},{"column":5,"descending":true}]}}
```

排序先於分頁。接續查詢需保留相同的 `criteria`、`sort`、草稿及版本，`rows[].row` 仍是原始列號。升冪時數值在文字前，文字在布林值前，降冪反向。空白一律排最後。各欄排序文字轉成小寫後上限 16 MiB。排序不會寫入 XLSX。

### 同時換算全部單位

選好來源單位後按「全部單位」，可查看並複製同類別所有換算結果。再按一次回到單一目標，保留原本選取的單位。無法表示的單項顯示「—」，其他項目仍可使用。

終端機執行 `agenticos --calculate --all-units 32 F`，或以本機工具及 MCP 呼叫 `convert_all_units`，傳入 `{"value":"32","from":"F"}`。來源代號區分大小寫。回傳的 `results` 陣列依畫面順序列出每個 `unit` 和數值 `value`，無法表示的單項為 `null`。

### 計時器常用時間

在已解鎖的 Linux 桌面，常用時間從左到右編號 1 至 5。可用圖釘儲存一格，或按迴轉箭頭還原一格。以下示範將第二格改成兩分七秒的泡茶計時器，啟動後把常用時間還原成三分鐘。已啟動的泡茶計時器會繼續倒數。

| 操作 | CLI | 本機 MCP 工具 | 參數 |
| --- | --- | --- | --- |
| 列出 | `agenticos --timer presets --json` | `desktop_timer_presets` | `{}` |
| 儲存 | `agenticos --timer save-preset 2 127 泡茶 --json` | `desktop_save_timer_preset` | `{"slot":"2","seconds":"127","title":"泡茶"}` |
| 啟動 | `agenticos --timer start-preset 2 --json` | `desktop_start_timer_preset` | `{"slot":"2"}` |
| 還原 | `agenticos --timer reset-preset 2 --json` | `desktop_reset_timer_preset` | `{"slot":"2"}` |

時長為 1 至 86400 秒。名稱限單行，最多 80 個 UTF-8 位元組，MCP 無名稱時傳入空字串。`custom` 表示這格是否自訂。修改或啟動只回傳目標格。MCP 啟動成功後可用 `preset.timer_id` 對照 `desktop_timers` 的 `id`。如果啟動結果未確認，請先查現有倒數，避免重複建立。僅需讀取設定時，可以只開放 `agenticos --mcp --allow desktop_timer_presets`。

### 批次控制桌面倒數計時器

在已解鎖的桌面開啟「日期與時間」的倒數計時器，按清除按鈕左邊的迴轉箭頭，即可讓所有已到期的項目按各自的設定時長一起重新開始。進行中和暫停中的倒數保持原狀。

可用 `agenticos --timer list --json` 或 `desktop_timers` 核對現況。終端機執行 `agenticos --timer restart-finished --json`，或以本機工具及 MCP 呼叫 `desktop_timer_group` 並傳入 `{"action":"restart-finished"}`。若要讓暫停中的計時器回到各自的完整時長，使用 `agenticos --timer reset-paused --json` 或傳入 `{"action":"reset-paused"}`。這會保留暫停狀態，不影響進行中與已到期的項目。同一工具也支援 `pause-all`、`resume-all` 和 `clear-finished`。回覆中的 `running`、`paused`、`finished` 是操作後各狀態的總數。若只要重新開始單一已到期項目，請用 `desktop_control_timer` 並傳入 `{"action":"restart","id":"3"}`，將編號換成實際值。

## 從桌面 Agent 操作終端機

Linux 桌面解鎖後，官方 Agent 可透過 `--mcp --desktop-agent` 使用以下工具。開啟和切換分頁不會替使用者執行指令。

| 工具 | 參數 | 作用 |
| --- | --- | --- |
| `terminal_open` | `draft` | 開啟新分頁並前移視窗。空字串開啟空白分頁，單行文字會留在提示字元後，等待使用者核對及按 Enter。 |
| `terminal_tabs` | 無 | 查詢分頁 ID、名稱、作用中分頁與窗格。MCP 的陣列放在 `structuredContent.result`。 |
| `terminal_focus_tab` | `tab_id`、`pane` | 切換到指定分頁。用 `keep` 保留窗格，或以 `1`、`2` 選擇窗格。 |
| `terminal_place_tab` | `tab_id`、`position` | 將分頁移到從 1 起算的位置，保留原來的焦點。 |

先查詢分頁 ID，再切換或排列。操作後重新查詢確認。若未收到回執，先檢查分頁清單，以免重複建立分頁。

```sh
agenticos --terminal-open
printf '%s' 'pwd' | agenticos --terminal-open -
agenticos --local-tool terminal_tabs '{}'
```

草稿最多 1024 個 UTF-8 位元組，禁止換行、控制字元和雙向文字控制符。請勿把密碼、金鑰或其他機密放進草稿。需要驗證時，請在終端機的密碼提示中自行輸入。

## 內建 WebView 工具的複製按鈕

在桌面上，甘特圖、加權平均、生活試算的百分比與食譜、模型用量報表、推論效能報表、JSON 工具和編解碼工具共用桌面的純文字複製通道。一次最多 16 KiB，以 UTF-8 位元組計算。超出上限、含有空字元或桌面拒絕要求時，請縮小範圍再試。主機不會截取前半段當成複製成功。

Session 先比對內建套件內容，再為符合條件的原生桌面頁面提供 `navigator.clipboard.writeText`。這個介面不提供讀取剪貼簿的功能。自訂版本及動態替換過的頁面不會取得這個通道。以一般瀏覽器開啟時沿用瀏覽器剪貼簿。

安裝 Playwright 的 Chromium 和 WebKit 後，執行 `node tests/app_copy_smoke.cjs target/debug/agenticos` 可比對八個工具的輸出。Linux 的 `desktop_copy_only_requires_original_web_view` 測試另核對 Session 實際送出的權限與腳本。

## 依耗時找出工具瓶頸

「開發」的[工具效能](../tool-profile/README.md)可載入開窗當下的對話快照，也可貼入工具清單。執行 `agenticos --tool-log --latest-question --profile-json` 能一次統計最近提問的完整範圍。對話內的 Agent 可用 `list_tool_results` 的 `turn:profile` 游標。本機 MCP 使用 `tool_profile`，只分析 `request` 中的紀錄。兩種來源均依累計耗時列出前 12 種工具及 P50、P95。
