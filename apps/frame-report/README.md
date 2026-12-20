# 畫格分析

在「畫格分析」按「量測 3 秒」，保持視窗可見。圖表顯示 WebView 連續兩次動畫回呼時間戳的差距。可改選目標更新率重算超時區段，或拖曳滑桿逐筆檢查。開啟時顯示範例，實際取樣會取代範例。可按「停止」取消本次量測。

## 依更新週期查看耗時

圖表下方的四個按鈕列出各組取樣筆數，底線長度表示占比，外框標記游標所在組別。按一下會跳到下一筆符合的取樣，到末端後從頭尋找。沒有取樣的組別無法點選。更改目標更新率時，原始微秒值不變，分組會重新計算。

GUI 複製的報告、CLI、`frame_report` 和 `desktop_frame_report` 都提供 `period_counts`。四個數字依序代表一個週期以內、超過一個至兩個週期、超過兩個至三個週期、超過三個週期。每組包含上限，更新率未知時整欄為 `null`，介面隱藏分組。Agent 可用 JSON Pointer `/period_counts/3` 讀取超過三個週期的筆數。

以 60 Hz 為例，33,333 微秒歸入第二組，33,334 微秒歸入第三組。每個上限以完整週期倍數計算，再捨去不足一微秒的部分。分組描述取樣耗時，不能據此判定面板掉幀。

## 定位超時區段

每筆超過目標週期的時間加總為累計超時（`excess_us`）。圖表下方列出累計超時最多的五個連續區段（`top_overruns`）。按下區段可跳到該段最高耗時的取樣，底色標出範圍。切換目標更新率會重新計算區段。更新率未知時兩欄均為 `null`，已知且沒有超時時則為 0 與空陣列。

每段的 `start`、`end` 為包含首尾的取樣序號，`peak_at` 為段內峰值在整份報告中的序號，皆從 1 開始。`excess_us` 以微秒計，同分時先列出較早的區段。Agent 可用 JSON Pointer `/top_overruns/0/peak_at` 定位累計超時最嚴重的區段峰值。累計超時不能用來推算實際掉幀數。

## 讀取桌面合成時間

在 Linux 桌面按「讀取桌面」，圖表會顯示最近的合成耗時，並把游標移到耗時最長的取樣。這是按下按鈕當時的快照。若要查看另一段操作的結果，完成操作後回到視窗，再按一次「讀取桌面」。按「複製報告」可將取樣與統計值一同交給 Agent。

只有內建的「畫格分析」能在前景讀取這份快照。鎖屏、視窗被完全遮住或桌面尚無取樣時，讀取失敗會保留目前資料。無法使用桌面連線時，也可在已登入的 Linux 桌面終端執行下列命令，複製輸出到原始資料欄並按「分析」。

```sh
agenticos --frame-report --desktop
```

桌面保留最近 120 次從合成開始到送出的微秒數，最舊一筆在前。查詢只讀取既有紀錄，不會觸發繪圖。閒置時留下的資料可能早於目前工作。WebView 回呼間隔包含排程等待，桌面合成耗時只涵蓋其中一段工作，兩者不能直接相加。超過週期也可能源自計時精度或刷新率差異，無法直接判定面板掉幀。

## 離線計算與本機 MCP

```sh
agenticos --frame-report - <<'JSON'
{"source":"desktop_submit","refresh_millihertz":60000,"samples_us":[1000,17000,20000,16666,34000]}
JSON
```

輸入最多 64 KiB，包含 1 到 2048 個非負整數微秒值，每筆不超過一天。來源可為 `desktop_submit` 或 `webview_interval`。更新率使用毫赫茲，範圍為 1000 到 1000000，未知填 0。更新率未知時，週期與超時統計回傳 null。P50、P95、P99 採最接近排名法，最大值或最長連續超時有多筆時取最早一筆，序號從 1 開始。上例有三筆超時，最長一段從第 2 筆開始，共兩筆。

- `desktop_frame_report` 接受空物件，讀取 Linux 桌面的合成報告。
- `frame_report` 的 `request` 是上例的 JSON 字串，支援離線預檢。可將圖表複製的報告傳回此工具重算。
- `desktop.open_app` 可用 `{"id":"development.frame-report"}` 開啟視窗。

## 同步檢查 Chrome 與 WebView

在「畫格傳輸與記憶體」按「同步量測 1 秒」，保持視窗在前景。兩組計數器共用同一段等待時間，實際區間各自以 `elapsed_ms` 表示。量測結果與上方的合成圖表分開保留。按「複製傳輸資料」會複製這份快照的 JSON。若失焦、鎖屏或讀取失敗，先前成功的快照仍留在畫面。

- WebView 統計所有視窗，包含「畫格分析」本身。DMA-BUF 匯入與拒絕為期間增量，軟體畫格包含原始、色段與差分畫格。靜止時可以沒有匯入。單靠匯入量無法判斷 GPU 使用率。
- 瀏覽器欄顯示 Chrome、Netflix 或 Spotify 的畫面更新批次、通知次數、更新像素和結束時接收端緩衝容量。畫布與前幀是兩份配置容量的合計。數值不含程序 RSS 或 GPU 記憶體。
- `browser_state` 為 `sampled` 時才有瀏覽器資料。起訖都無可用畫面時為 `unavailable`，工作階段變更或只有一端能取樣時為 `changed`。這兩種狀態的 `browser` 都為 null，仍可檢查 WebView。若要保留瀏覽器焦點，可從另一個終端執行命令。

在 Linux 桌面使用 `agenticos --render-performance` 或 `agenticos --render-performance --json`。本機 MCP 工具 `desktop_render_performance` 接受空物件，也可透過 `agenticos --local-tool desktop_render_performance '{}'` 取得相同結構。取樣不讀取網址或頁面內容。

## 比較兩次量測

先按「讀取桌面」或「量測 3 秒」，再按「設為基準」。重做相同操作後，用相同方式取樣。圖表上方顯示本次減去基準的 P50、P95、P99、最大耗時和超時比例。負值代表耗時或比例下降。兩次取樣筆數可以不同。若來源或目標更新率不同，畫面會保留基準並暫停比較。按「清除基準」即可回到單次分析。基準只保存在目前視窗，複製比較報告時會一併匯出。

桌面 Agent 可先用 `desktop_frame_report` 取得目前合成紀錄，再以 `frame_report` 比較兩組資料。將基準的 `source`、`refresh_millihertz` 和 `samples_us` 放入本次輸入的 `baseline` 物件。沿用原本的 JSON 字串 `request`。CLI 範例如下。

```sh
agenticos --frame-report '{"source":"desktop_submit","refresh_millihertz":60000,"samples_us":[8000,12000,18000],"baseline":{"source":"desktop_submit","refresh_millihertz":60000,"samples_us":[10000,24000]}}'
```

`comparison.p95_delta_us` 在此例為 −6000 微秒。超時比例由 1/2 降至 1/3，兩組比例各四捨五入到基點再相減，`comparison.over_budget_delta_bps` 為 −1667，代表減少 16.67 個百分點。更新率未知時此欄為 `null`。桌面最近的合成紀錄可能重疊，請先讓新操作產生足夠畫格。合成送出與 WebView 回呼時間不能直接換算為掉幀數或 GPU 使用率。

## 找出耗時變化最大的位置

按「最大差值」可跳到變化最大的一對樣本。圖表會標出這兩筆，旁邊顯示前後耗時及帶正負號的變化量。若有多對並列，會選取最早的一對。桌面量的是合成至送出的耗時，WebView 量的是動畫回呼間隔。即使兩筆都在目標週期內，也能查看耗時是否大幅變動。

報告的 `adjacent` 使用相鄰兩筆的絕對差值。N 筆樣本產生 N−1 個差值，按大小排序後取第 ⌈0.95 × (N−1)⌉ 筆作為 `p95_us`。`max_us` 是最大差值，`peak_at` 是原始序列中該對後一筆的序號，從 1 起算。更新率未知時仍可計算。只有一筆時 `adjacent` 為 `null`，任一組不足兩筆時 `comparison.adjacent_p95_delta_us` 也為 `null`。

以上例來說，本次兩個差值為 4000 和 6000 微秒，最大變化發生在第 2 到第 3 筆。基準只有一個差值，為 14000 微秒，因此相鄰差值 P95 降低了 8000 微秒。

也可以從標準輸入讀取資料。

```sh
echo '{"source":"webview_interval","refresh_millihertz":0,"samples_us":[8000,12000,18000]}' | agenticos --frame-report -
```

本機 MCP 的 `frame_report` 與 `desktop_frame_report` 共用上述欄位。桌面 Agent 可在 `desktop.calculate_flow` 的 `outputs` 中用 JSON Pointer `/adjacent/p95_us` 檢查差值。

## 找出最慢的 5% 取樣

按「最慢 5% 平均」可依時間順序跳到下一筆入選的取樣，最後一筆後回到第一筆。這項統計顯示最慢一組的平均耗時，適合配合 P95 查看少數很慢的操作。只有一筆時，介面直接顯示該筆耗時，報告仍包含統計值。

GUI 複製的報告、CLI 與本機 MCP 的 `slowest_5pct` 都有三個欄位。筆數 `count` 為總筆數除以 20 後向上取整，`cutoff_us` 為入選的最低耗時，`mean_us` 為平均耗時四捨五入至整數微秒。門檻同分時優先取較早的取樣。例如 21 筆中最慢三筆為 20,000、19,999、19,999 微秒，會選兩筆，平均為 20,000 微秒。

可用 JSON Pointer `/comparison/slowest_5pct_mean_delta_us` 查詢本次與基準各自取整後的平均差，正值表示變慢。更新率未知時仍可計算。這項資料衡量合成耗時或動畫回呼間隔，無法單獨判斷 GPU 使用率或掉幀數。

例如用 CLI 查看一筆明顯偏慢的取樣對平均值的影響。以下 21 筆取樣中，最慢兩筆分別為 50 與 20 毫秒，平均為 35 毫秒，P95 為 20 毫秒。

```sh
printf '%s\n' '{"source":"webview_interval","refresh_millihertz":60000,"samples_us":[16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,16000,20000,50000]}' |
  agenticos --frame-report -
```

## WebView 畫格傳輸

在「畫格分析」按下「同步量測 1 秒」，或執行 `agenticos --render-performance --json` 同時查詢瀏覽器與 WebView。也可透過本機 MCP 的 `desktop_render_performance` 或 `desktop_webview_performance` 讀取同一組 WebView 統計。

- `cpu_full_frame_bytes` 將取樣期間的每張軟體畫格按寬 × 高 × 4 位元組加總，包含尺寸改變或內容相同的畫格。
- `cpu_payload_bytes` 是實際傳送的軟體畫格資料量，包含差分描述，排除外層通訊標頭。`cpu_saved_bytes` 是兩者的差額，適合比較局部更新與傳送完整像素的成本。
- `row_delta_frames` 和 `row_delta_bytes` 是跨列差分的幀數和資料量，已納入既有差分幀數和軟體傳輸量。舊版桌面缺少這些欄位時不顯示該兩列。

DMA-BUF 直接匯入另行統計。沒有軟體畫格時，節省比例顯示「—」。這些數值無法換算為 FPS、GPU 記憶體用量或實際的速度提升。

## 背景畫布的回收量

同步量測時，瀏覽器與 WebView 分別顯示起點和終點的背景畫布容量、已回收量與保留量。切回前景會還原畫布，所以回收量可以下降。舊版桌面缺少相應資料時會隱藏這一區。Agent 的 `render-memory` 工作範本也可讀取相同數據。

CLI 與 MCP 的欄位各有 `_start` 和 `_end` 兩個時間點。`retained_canvas_bytes` 等於 `hidden_canvas_bytes` 減去 `reclaimed_canvas_bytes`。`reclaimed_canvas_bps` 以萬分之一為單位，四捨五入到整數。沒有隱藏畫布時比例為 `null`，有背景畫布且尚未回收時為 0。

這些計數限於桌面接收端可回收的原始畫布。保留量已包含在接收端的 CPU 緩衝區統計中，請勿再次加總。瀏覽器程序、其他工作程序和 GPU 用量需另外量測。
