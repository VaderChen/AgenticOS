# YourDesk 遠端桌面

### 本機 ID 與預設密碼

開啟 YourDesk 後，工具列會顯示本機 ID、複製按鈕及共享狀態。查詢 ID 不需要開啟共享或連網。按快速連線列左側的設定按鈕，另開「YourDesk 設定」視窗。選擇「網路安全」，最上方可複製裝置 ID，下方並排顯示配對與常駐共享控制，接著是預設密碼。關閉設定視窗會保留主視窗和共享狀態。桌面和連線引擎須一起更新。

在被控端的「預設密碼」輸入 6 到 63 個半形英數或符號，按勾號儲存。建議使用長且不重複的密碼。重新輸入並儲存即可變更。按垃圾桶再按勾號確認清除，清除後必須重新設定密碼才能共享。共享時無法修改，請先停止共享。密碼設定本身不會啟動共享。

桌面帳號的設定目錄下會以 0600 權限保存 `YourDesk/pairing.key`。這是可用於驗證的金鑰，須比照密碼保護，不要複製到其他機器。介面只顯示是否已設定，無法回看已儲存的密碼。控制端的站台清單不會存入這份金鑰。

### 常駐共享

在被控端選好連線方式後，開啟「常駐共享」。裝置 ID 和 IP 直連都需要已儲存的預設密碼。關閉設定視窗或控制端斷線後，仍可再次連入。桌面重啟後會讀取原本的共享模式。螢幕鎖定或熄屏時暫停，回到已解鎖的桌面後自動恢復。

手動關閉「常駐共享」會中斷連線並取消自動啟動。桌面只在 `/etc/agenticos/yourdesk-sharing.conf` 記錄啟用中的連線方式。啟動失敗時，重試間隔從 1 秒逐步增加到 60 秒。

### IP 直連

關閉「使用裝置 ID 配對」後可使用 IP 直連，連接埠為 `47823`，兩端須能直接互通。

1. 在被控端開啟 YourDesk，從設定進入「網路安全」，由本機使用者開啟共享。只開啟視窗不會啟動服務。
2. 複製畫面上的主機位址，使用已設定的預設密碼。
3. 在控制端的 YourDesk 輸入主機位址和密碼。連線成功後，工具列會顯示接收狀況。使用完畢請關閉共享。

### 裝置 ID 配對

兩端須安裝支援配對的 YourDesk 引擎及桌面。未設定時沿用獨立桌面版的 `wss://desktop.mars-cloud.com:8080/ws`。如需自訂，請將同一個可信任的 YourDesk 訊號伺服器網址寫入兩端的 `/opt/agenticos/yourdesk/signal.conf`，只填一行 WSS 或 HTTPS 網址，例如 `wss://signal.example.org/ws`（範例網址無法連線）。檔案需允許桌面帳號讀取，請勿填入帳密。獨立版請在連線設定指定相同的訊號服務。

1. 由被控端使用者在「YourDesk 螢幕共享」確認已啟用「使用裝置 ID 配對」（預設開啟），再開啟共享。此模式不開啟 IP 直連監聽。
2. 送出配對請求後，複製畫面上的 `YD-` 裝置 ID，使用已設定的預設密碼。控制端在「主機 IP 或裝置 ID」填入 ID，再輸入密碼連線。
3. 訊號服務只協助配對，畫面和輸入經 WebRTC 傳輸。若防火牆或 NAT 阻止兩端建立點對點通道，僅靠 ID 仍無法連線。控制端斷線後，被控端會自動重新註冊。

在已安裝新版引擎的 Linux 桌面，以一般使用者執行 `/opt/agenticos/yourdesk/agenticos-yourdesk --device-id` 可離線查詢本機 ID。此指令不會啟動共享或向伺服器註冊。識別碼沿用獨立版的裝置識別演算法，重裝系統或更換硬體後可能改變。

### 跨網段連線與 iPad

若 IP 直連回報無法到達主機，可在被控端選擇裝置 ID 配對，控制端選擇已存的 ID 站台。ID 配對需要兩端都能連到訊號伺服器，識別碼本身不表示主機正在共享。

iPad 的每套 Linux 環境各有自己的 `/etc/machine-id`。請保留原檔，勿從其他設備複製。若出現 TLS CA 錯誤，請檢查客體是否有最新的公開根憑證集合 `/etc/ssl/certs/ca-certificates.crt`。新版 Mac 與 iPad App 會在啟動桌面時補齊缺少的識別碼和公開根憑證。桌面更新保留這些檔案，App 更新只會替換仍符合上次封裝摘要的憑證集合。自行修改的憑證需自行維護。此流程不會安裝 YourDesk 或啟用共享。iPad 需保持 App 在前景。若使用除錯版，可在啟動參數指定 `--start-environment` 和已安裝的環境 UUID，這只會啟動桌面，不會自動共享。

### 操作檢視器

- **全螢幕**　按工具列「1:1」左邊的全螢幕圖示放大檢視器，再按同一位置的離開圖示回到一般視窗。工具列會保留，斷線時自動離開全螢幕。切換前會先釋放遠端按鍵和滑鼠。工具列空間不足時，可先放大視窗或用下方指令。
- **原始大小**　預設按比例縮放到視窗內。按工具列的 `1:1` 顯示收到的影像原始像素，再按一次恢復符合視窗。小畫面會置中，大畫面可拖曳底部與右側捲軸查看。控制遠端時，捲軸只移動本機視野，滑鼠滾輪仍送給遠端。開啟僅觀看後可直接拖動畫面，或用滾輪上下移動視野。切換螢幕或重連時會保留顯示模式並回到左上角。桌面會將顯示比例存到 `/etc/agenticos/yourdesk-view.conf`，下次啟動時沿用。此檔不含連線資料。若無寫入權限，設定只在本次桌面程序有效。若主機傳送前已降低解析度，原始大小以收到的影像為準。
- **切換螢幕**　遠端主機回報多台螢幕時，工具列會出現編號。點選編號即可切換，超過四台時可按目前編號旁的按鈕往前或往後移動。切換期間會先釋放按鍵並暫停輸入，等主機確認並送來該螢幕的完整畫面才恢復操作。若超過十秒仍無法完成，連線會中止。僅觀看時也可切換，切換後仍維持僅觀看。
- **鍵盤與滑鼠**　Mac 與 Windows 原生 YourDesk 連入 AgenticOS 時，會協商實體鍵盤掃描碼。預設將 Mac 的 ⌘ 對應到 Ctrl，關閉按鍵映射後保留為 Super。舊版檢視器仍能傳送一般按鍵。快速拖曳時只合併相鄰的滑鼠移動，保留按鍵、點擊與滾輪的順序。檢視器在失焦時送出重設，斷線時桌面也會釋放這條連線按住的鍵與滑鼠左鍵。
- **延伸鍵與組合鍵**　實體鍵模式支援 Pause、F13 至 F24，實際可用的按鍵依來源鍵盤和原生 YourDesk 的平台對應表而定。遠端應用程式自行決定如何處理快捷鍵。
- **雙向文字剪貼簿**　雙方協商原生 YourDesk 文字剪貼簿後，可同步最多 16 KiB 的 UTF-8 文字。AgenticOS 檢視器按 Ctrl+V、Ctrl+Shift+V 或 Shift+Insert 時會先傳文字再送按鍵。長按不會重複傳送文字，Ctrl+Alt+V 不會觸發貼上前的傳送。僅觀看和鎖定期間暫停同步。舊版只支援文字。
- **從原生 YourDesk 貼到本機對話**　建置時透過 Go overlay 接入同一份原生剪貼簿 Sync。Mac 使用 ⌘V，Windows 使用 Ctrl+V。文字與 PNG 沿用系統剪貼簿，PNG 的 Base64 上限為 4 MiB 減 2048 位元組。貼入對話時先檢查 PNG 標頭、尺寸與結尾，再以 24 KiB 緩衝區分段解碼寫入私有草稿。寫入或關檔失敗會清理未完成的檔案，保留原本草稿。超過此上限時，原始 PNG 若在 8 MiB 以內，會改用同一套附件機制貼入。檔案沿用原生延遲傳送，按貼上才讀取內容，在目前對話的附件位置保存。一次支援一個非空白一般檔案，最大 8 MiB。對話不會自動送出。
- **對話改圖**　原生對話框會在檔案完整寫入並關閉後才掛上附件。私人草稿不開放目錄權限，主程序只將目前對話已驗證的原圖檔案描述符交給生圖程序。「無法存取原圖」表示無法開啟或驗證來源。「無法解碼原圖」表示內容、格式或尺寸未通過檢查。失敗時保留草稿，可重新貼上再送出。
- **貼上期間的鍵鼠與畫面**　被控端沿用原生 YourDesk 的有序控制工作者，讓剪貼簿額度與確認訊息可以獨立處理。控制通道忙碌時，兩次擷取至少相隔 100 毫秒。協商後，本機桌面與引擎透過既有 C 訊息每段最多傳送 32 KiB，段與段之間仍可處理畫面請求。分段 PNG 編碼重用單一 32 KiB 緩衝區，每次最多處理 24 KiB 原圖，只有末段可能需要 Base64 補齊。收齊才更新剪貼簿，舊版未公告分段能力時仍傳送完整內容。桌面從收到圖片或檔案的第一段起，在本地對話顯示「正在接收附件」，暫停貼上與送出，避免誤用舊內容。送出按鈕會顯示桌面端已收到的位元組百分比與進度條。多條連線同時接收時，按尚在傳輸的附件總大小計算。進度每跨過一成才主動要求重繪，快速傳輸可能直接完成。收齊後請確認附件再送出，系統不會補送先前的送出指令。若桌面端連續約 30 秒收不到後續資料，會清除未完成的內容並依原有機制中斷該連線。傳輸超過 2 秒時，原生剪貼簿的進度由程序內回呼接收，避免文字事件混入桌面的二進位通道。
- **僅觀看**　點鎖頭會先放開按住的滑鼠左鍵和鍵盤按鍵，再停止轉送滑鼠移動、點擊、滾輪及鍵盤事件。再點一次恢復控制。此設定保留到桌面程序結束，重新連線也會沿用。它只限制這個檢視器送出的輸入，不會更改主機權限。
- **重新取得完整畫面**　遠端支援時會出現刷新按鈕。畫面缺塊時可要求主機補送完整影格，無須重新連線。僅觀看時也可使用。
- **FPS**　每秒收到並完成解碼的影格數，包含局部更新。畫面靜止時，若主機停止送圖，數值會降到零。
- **KiB/s**　每秒完成接收的壓縮影像資料量，不包含傳輸協定、音訊或重傳流量。舊版後端未提供資料量時只顯示 FPS。視窗很窄時，僅觀看提示優先顯示。

螢幕選擇功能需要遠端主機回報各螢幕的編號。AgenticOS 內建分享端目前提供單一桌面。舊版桌面沒有在輸入事件標示目標螢幕，搭配新版後端連接會回報多台螢幕的主機時，請一併更新桌面才能操作。

## 顯示與更新

「畫面增強」顯示系統繪圖裝置，可前往顯示設定與硬體資訊。「編解碼分析」分列影像編解碼與桌面繪圖。未旋轉且對齊的 XRGB 畫面擷取會依硬體使用 SSSE3 或 NEON 轉成 RGB，「關於」可開啟 AgenticOS 軟體更新。

### 串流編解碼

串流預設依序使用 **HEVC、H.264、JPEG**。控制端若只支援 H.264 硬體解碼，會優先協商 H.264。連線初期先用 JPEG 顯示桌面。控制端透過 `video-capabilities` 告知支援的格式，被控端依雙方能力選擇。編碼失敗會在同一幀嘗試下一個可用格式。解碼失敗時控制端會撤回該格式並要求關鍵幀。切換編碼器會重新建立參考幀，影像群組最長 10 幀。HEVC 和 H.264 連續更新時最高每秒擷取 30 幀，JPEG 上限為 15 幀。傳輸丟幀後一秒內暫降至最高 15 幀。若單次擷取耗時較長，只扣除本幀已用時間，不追補過期影格。桌面半秒沒有變化就改為每秒查詢 8 次，平時略過未變動畫面。收到遠端操作時會提前喚醒擷取。

- Linux 被控端優先嘗試 NVENC 或 VA-API。HEVC 限硬體編碼，H.264 可使用 libx264。若無法產生有效的 H.264 影格、缺少媒體套件或解析度為奇數，沿用 JPEG。JPEG 由 CPU 編碼，支援局部更新。
- Linux 控制端嘗試 NVDEC 或 VA-API，H.264 可使用 FFmpeg 軟體解碼。VA-API 解碼一般視訊範圍的 HEVC 或 H.264 時，優先用視訊處理器（VPP）轉色。VPP 失敗時沿用同一幀，由 CPU 轉色。NVDEC 與全範圍影像仍由 CPU 轉色。遺失參考幀時略過相依畫面，等到下一個關鍵幀再恢復。JPEG 小於 262,144 像素時直接由 CPU 解碼，大圖硬體解碼失敗時在同一幀切回 CPU。
- Apple App 使用 VideoToolbox 硬體編解碼。iPad 需 iPadOS 17.4 以上才能要求硬體編碼，解碼需 17.0 以上。每條連線獨立保留參考幀。Apple 主程式與客體的 YourDesk 引擎都需更新。
- Linux 硬體路徑須有支援該格式的 FFmpeg 組態、驅動與裝置權限。請在「設定」的「編解碼分析」確認當前連線兩端的實際狀態。桌面繪圖裝置與影像編解碼器可不同。

### 畫面擷取與效能測試

Linux 可執行 `/usr/local/libexec/agenticos-yourdesk-video --benchmark-hevc` 確認硬體 HEVC 編解碼。使用合成影像，無需共享桌面。HEVC 沒有純軟體測試組，`cpu` 欄位為 `null`。沒有任何可用路徑時傳回非零結束碼。

HEVC 與 H.264 在第一次擷取或畫面尺寸變更時取得完整 RGB 畫面。後續只要桌面有小範圍更新，連線引擎就按座標把變動區域寫回同一張底圖，再交給視訊編碼器。控制端要求關鍵幀時，即使桌面靜止，也能用目前的底圖輸出完整關鍵幀。切換回 JPEG 時，直接傳送獨立的變動區塊。

首幀送出約 1 秒後，被控端會重新擷取完整桌面，之後每 5 秒再校正一次。即使桌面未通報變動，或最後一個更新封包遺失，控制端也能收到新的完整畫面。傳送失敗時，下次擷取會再試。AgenticOS 控制端若發現缺少參考幀，也會主動要求補幀，並限制重複請求的頻率。

測量流暢度時，請分別記錄桌面呈現幀數、接收端收到的完整影格數與實際顯示幀數。測試期間保持畫面變動，排除連線與編碼器暖機時間。移動游標、拖曳大型視窗和全螢幕播放涉及的讀回範圍不同，應分開比較。

**2026 年 12 月 15 日硬體 HEVC 接收測試**

兩站僅切換連線引擎，桌面程式維持原版。測試端每秒送出 60 次游標移動，暖機 2 秒後取樣 10 秒。一般測試比較原版與新版，壓力測試比較兩種關鍵幀處理方式，每秒要求兩次關鍵幀。

| 測試 | NVIDIA | AMD2-2 |
| --- | ---: | ---: |
| 一般移動，原版 | 1.75～3.11 FPS | 22.52～26.36 FPS |
| 一般移動，新版 | 26.69 FPS | 26.75 FPS |
| 要求關鍵幀時重讀完整畫面 | 1.00 FPS | 26.50 FPS |
| 要求關鍵幀時更新底圖再編碼 | 25.53 FPS | 26.07 FPS |

NVIDIA 在壓力測試中的最長收幀間隔由 1,102 毫秒縮短為 160 毫秒，AMD2-2 由 163 毫秒縮短為 140 毫秒。AMD2-2 的幀率變動小，仍需另外量測大型視窗拖曳。測試端只統計接收的影格，未測量 Mac 原生程式解碼和實際顯示速度。

Linux 優先讀取目前顯示的線性 DMA-BUF，無法讀取時使用桌面前景緩衝區。重用映射時，每次讀取仍會與顯示裝置同步。連續傳送完整畫面時，每條連線最多保留一張不超過 16 MiB 的 RGB 緩衝區，連續 15 次請求沒有更新、尺寸變更或切回局部更新時釋放。

在已解鎖的桌面執行 `agenticos --yourdesk benchmark` 可測試 H.264。需要支援測試的系統媒體套件。測試以 1280 × 720 合成動畫分別測量 全 CPU、自動選擇、直接輸入 XRGB 與固定 CPU 轉色四種路徑。除 XRGB 外都計入 RGB24 打包時間。直接輸入 XRGB 僅供比較，實際連線仍使用 RGB24。

`decoder` 和 `conversion` 分別顯示解碼和轉色後端。比較 `auto` 和 `cpu_conversion` 兩組時，先核對編解碼器是否相同。解碼時間包含轉色與讀回記憶體。每組首幀耗時另列於 `startup_us`。將 `encode_us`、`decode_us` 分別除以 `frames` 可得每幀平均微秒數。`worst_frame_us` 是暖機後最慢一幀的編解碼合計時間。無法完成的路徑顯示 `null`。測試不讀取使用者畫面，也不計入跨程序傳輸、網路或顯示延遲。

## 常用站台

選擇新增站台，填入 IP 或裝置 ID、站台名稱及選填的群組後儲存。左側可按群組篩選，快速連線列可直接輸入 IP 或裝置 ID。名稱可貼入中文，長度上限為 63 個 UTF-8 位元組。直接連線仍可略過站台名稱。

- 在清單上方輸入部分名稱、群組、裝置 ID、IP 或連接埠即可篩選，英文字母不分大小寫。只剩一筆時，在搜尋欄按 Enter 可帶入該站台並移到密碼欄，仍需手動連線。按搜尋欄旁的叉號或在欄內按 Esc 可清除搜尋。CLI 和 MCP 的查詢各自獨立，不會更動桌面篩選。
- 點選清單中的站台會帶入位址、清空舊密碼並移到密碼欄。輸入密碼後按連線圖示。修改位址時也會清空密碼。
- 同一個裝置 ID 或相同 IP 和連接埠再次儲存即改名。裝置 ID 會統一儲存為大寫。省略連接埠時採用 47823。IPv6 指定連接埠時請加方括號，例如 `[2001:db8::3]:5555`。
- 按站台右側的編輯圖示，填入群組名稱後按勾號或 Enter。每個站台可屬於一個群組，名稱上限為 48 個 UTF-8 位元組。留空儲存會移出群組，按 Esc 或叉號可取消。窄視窗會優先顯示名稱與群組，點選站台即可查看完整位址。
- 按站台右側的向上箭頭，可將它移到完整清單的第一筆。搜尋時也能使用，其他站台順序不變。下次開啟時會沿用新順序。
- 清單最多 24 個站台，按箭頭翻頁。按垃圾桶後再按勾號確認移除，按叉號或 Esc 取消。移除只影響本機清單。
- 桌面將名稱、群組與位址或裝置 ID 儲存在 `/etc/agenticos/yourdesk-sites.tsv`，檔案權限為 0600，不保存密碼。若格式損壞，桌面會停止寫入，修復後需重新啟動桌面程序。

## CLI 與本機 MCP

在已解鎖的 Linux 桌面執行 `agenticos --find-tools app:utilities.yourdesk` 可查看可用工具。查詢裝置 ID 時，系統先確認桌面已解鎖，再由本機引擎離線取得識別碼。回覆只有 `device_id` 欄位，不會開啟共享。一般連線狀態不包含裝置 ID。

| CLI | MCP 工具 | 參數 |
|---|---|---|
| `agenticos --yourdesk benchmark` | `desktop_yourdesk_benchmark` | `{}` |
| `agenticos --yourdesk device-id` | `desktop_yourdesk_device_id` | `{}` |
| `agenticos --yourdesk sites` | `desktop_yourdesk_sites` | `{}` |
| `agenticos --yourdesk sites 開發` | `desktop_yourdesk_site_search` | `{"query":"開發"}` |
| `agenticos --yourdesk save 192.0.2.7 開發機` | `desktop_yourdesk_site_save` | `{"address":"192.0.2.7","label":"開發機"}` |
| `agenticos --yourdesk save YD-ABCD-EFGH-IJKL-MNOP-234A 測試站` | `desktop_yourdesk_site_save` | `{"address":"YD-ABCD-EFGH-IJKL-MNOP-234A","label":"測試站"}` |
| `agenticos --yourdesk group 192.0.2.7 研發` | `desktop_yourdesk_site_group` | `{"address":"192.0.2.7","label":"研發"}` |
| `agenticos --yourdesk ungroup 192.0.2.7` | `desktop_yourdesk_site_ungroup` | `{"address":"192.0.2.7"}` |
| `agenticos --yourdesk first 192.0.2.7` | `desktop_yourdesk_site_first` | `{"address":"192.0.2.7"}` |
| `agenticos --yourdesk remove 192.0.2.7` | `desktop_yourdesk_site_remove` | `{"address":"192.0.2.7"}` |
| `agenticos --yourdesk status` | `desktop_yourdesk_status` | `{}` |
| `agenticos --yourdesk fit` | `desktop_yourdesk_view` | `{"action":"fit"}` |
| `agenticos --yourdesk native` | `desktop_yourdesk_view` | `{"action":"native"}` |
| `agenticos --yourdesk fullscreen` | `desktop_yourdesk_view` | `{"action":"fullscreen"}` |
| `agenticos --yourdesk windowed` | `desktop_yourdesk_view` | `{"action":"windowed"}` |
| `agenticos --yourdesk refresh` | `desktop_yourdesk_view` | `{"action":"refresh"}` |
| `agenticos --yourdesk display 2` | `desktop_yourdesk_display` | `{"display":"2"}` |

站台清單及儲存操作只需要已解鎖的桌面，可在未連線時使用。清單會列出已儲存的位址與名稱，已分組的站台另有 `group` 欄位。舊版兩欄站台檔可直接讀取。儲存和移除都不會發起或中斷遠端連線。

查詢本機能否接受連線時請看 `host_state`。關閉為 `off`，啟動前重新讀取密碼設定為 `checking`，等待配對服務回覆為 `registering`，等待對方連線為 `waiting`，已有人連入為 `connected`，等待重新啟動共享程序為 `retrying`。`host_mode` 分別以 `device_id`、`direct`、`none` 表示裝置 ID、IP 直連、未啟用。等待連線並不保證網路可達。舊桌面若無此欄位，共享狀態未知。查詢不會啟動共享。

調整檢視器前先查 `state`，等到 `connected` 再操作。切換全螢幕前需讓 YourDesk 視窗取得焦點。回覆中的 `fullscreen` 表示是否正在全螢幕顯示，`mode` 表示縮放方式。兩項設定可分別調整。回覆包含影像寬高、顯示模式、僅觀看狀態及接收統計，不含主機位址、密碼或影像內容。`host_encoder` 顯示本機被控端的編碼格式與後端，尚未回報時為 `null`。`codec` 顯示接收格式（HEVC、H.264 或 JPEG），`decoder` 回報接收端最近一幀的解碼器，包含 `CPU`、`VA-API`、`NVDEC` 或 `VideoToolbox`，未連線時為 `null`。舊版桌面沒有此欄位。若 `kib_per_second` 為 `null`，代表沒有流量測量值。

`display_count` 為零代表主機未提供清單。切換時 `display` 是已確認的編號，`pending` 是正在等候的編號。等到 `pending` 歸零且 `display` 符合目標，才算切換完成。若 `can_refresh` 為真，可要求補送完整影格。`refresh_requested` 只表示本次請求已送給本機後端。

## 建置與驗證

桌面和 YourDesk 後端須一起更新才能使用全部功能。在 AgenticOS 根目錄執行下列指令，以相鄰的 YourDesk 專案建置後端。

```sh
sh scripts/build-yourdesk-peer.sh ARM64 ../YourDesk
sh scripts/build-yourdesk-peer.sh X64 ../YourDesk
```

另以 `scripts/build-linux-media.sh` 建置相同架構的媒體套件，內含 `/usr/local/libexec/agenticos-yourdesk-video`。將 `tests/yourdesk_video_test.go`、`tests/yourdesk_jpeg_test.go` 放入與引擎相同的 Go 測試模組，指定 `AOS_VIDEO_HELPER` 為解碼程序的絕對路徑，執行 `go test -run 'Test(Video|JPEG)'`。測試驗證原生封包、像素順序、解析度變更、漏幀恢復及程序異常。

在僅有內部網路的 Linux 容器使用一般帳號，執行 `AOS_YD_ISOLATED=1 python3 tests/yourdesk_stream_smoke.py 新版引擎路徑`，測試會以合成畫面建立實際 WebRTC 連線。加入第二個參數指定舊版檢視器，可驗證 JPEG 相容性。

桌面測試使用 `tests/yourdesk_toolbar_smoke.c` 取代 `linux/sharing/remote-viewer.c`，搭配 `tests/window_occlusion_raster.c` 取代 `kernel/desktop.c`，並將平台入口另行編譯為 aos_platform_main。第一個參數是字型目錄。加入第二個參數指定後端路徑即可對接 `tests/yourdesk_smoke_host.go`。測試主機只監聽本機回送位址，原生 WebRTC 需要可用的非回送網卡，可使用隔離的容器內部網路。確認測試主機也印出「收到完整畫面請求」。


測試主機和檢視器測試程序可同時設定以下環境變數。

- `YOURDESK_TEST_DISPLAYS=2` 切到第二台螢幕後，測試主機持續混入第一台的延遲回報和舊畫面。確認顏色維持在第二台，主機印出「第二螢幕收到指定按鍵」。
- `YOURDESK_TEST_DISPLAYS=1` 測試單螢幕主機接收未標示編號的舊版按鍵，確認主機印出「單螢幕收到舊版按鍵」。
- 不設定時，測試未回報螢幕清單的主機。


在獨立的 Linux 網路命名空間，以非 root 桌面帳號設定 `AOS_YOURDESK_SMOKE=1`，執行 `python3 tests/yourdesk_mcp_smoke.py AgenticOS執行檔 桌面測試執行檔 字型目錄`。請將本輪編譯的引擎掛載到容器的 `/opt/agenticos/yourdesk/agenticos-yourdesk`，並提供測試用的 `/etc/machine-id`。這項測試使用模擬的遠端影格和實際的桌面通訊，涵蓋站台新增、改名、分組、移出群組、排序、移除、CLI、MCP 直接及延遲呼叫、無效編號、切換等待與鎖定桌面。WebRTC 回送另依上方步驟驗證。


### 裝置 ID 整合測試

將 `tests/yourdesk_uid_test.go` 與 `apps/yourdesk/host.go`、`apps/yourdesk/peer.go` 放在建置腳本建立的暫存 Go 模組中，在 Linux 執行 `go test -overlay=clipboard.json -mod=mod -v .`。測試以暫時的 TLS 憑證和本機 WSS 訊號服務驗證房間、簽章與合成影像傳輸。容器需有非回送網卡，可將兩個 STUN 主機名稱指向回送位址以避免連出。測試不會讀取真實桌面或站台設定。


### 遠端輸入驗證

將 `tests/yourdesk_input_test.go` 放入同一個 Go 測試模組，執行 `go test -overlay=clipboard.json -run TestInputNative`。在隔離容器內把同架構的引擎放在 `/peer`，以一般使用者執行 `AOS_YD_ISOLATED=1 go test -overlay=clipboard.json -run TestInputWebRTC`，驗證原生掃描碼、組合鍵、重設、文字、PNG 與檔案延遲傳輸。另以 `tests/yourdesk_stream_smoke.py` 核對拖曳、右鍵及滾輪座標。桌面整合測試使用 `tests/yourdesk_smoke_viewer.go` 配合 `AOS_YOURDESK_HOST_UI_SMOKE`，在按住 A 和滑鼠左鍵時斷線，確認桌面釋放輸入且保留常駐共享。

### 跨主機驗證 Mac 貼圖與立即送出

測試使用原生 YourDesk 的 macOS 剪貼簿與 WebRTC，透過 Go overlay 為每個測試程序指定獨立命名的剪貼簿，避免兩站互傳測試圖。Linux 端使用獨立的記憶體面板、暫存家目錄與草稿，攔截對話送出事件，不呼叫模型。可沿用裝置 ID 訊號服務，無須指定站台 IP。只有選用直連模式才需要直連埠 47823。

1. 在 Mac 執行 `sh tests/yourdesk_mac_build.sh ../YourDesk build/mac-viewer`。在已建置 Linux 桌面的工作區載入 `. scripts/build-env.sh`，執行 `python3 tests/yourdesk_chat_build.py X64 build/chat-panel`。將面板及 `tests/yourdesk_chat_host.py` 放到 Linux 測試目錄。
2. 每次以 `umask 077` 與 `python3 -c 'import secrets,sys;sys.stdout.write(secrets.token_urlsafe(18))' >once` 產生 24 字元的一次性金鑰，安全複製到 Linux 測試目錄。兩端皆使用一般帳號，勿使用常駐桌面的配對密碼。
3. 在隔離的 Linux 測試環境使用獨立的機器識別碼，執行 `peer=/opt/agenticos/yourdesk/agenticos-yourdesk` 和 `export AOS_TEST_YOURDESK_ID=$("$peer" --device-id)`，確認它與正式桌面的裝置 ID 不同。勿修改主機原有的機器識別碼。執行 `python3 yourdesk_chat_host.py "$peer" ./chat-panel /usr/share/fonts/agenticos once`，主機會核對 ID 再以 `--host-uid` 等候連線。在 Mac 將 `room` 設成同一個 `YD-` 開頭的裝置 ID，隨即執行 `build/mac-viewer "$room" once 640`。若要另測直連，Linux 端不設定 `AOS_TEST_YOURDESK_ID`，Mac 端改用 `room="$host:47823"`。Linux 會在讀取後刪除金鑰，Mac 端測試結束後移除 `once`。
4. 比對兩端輸出的 PNG 位元組數和 SHA-256。面板要求只送出一次且保留原圖與描述，檢視端要求遠端確認後再收到至少六個畫格。重新產生金鑰，將高度改為 `1408` 再測一次，覆蓋較大的原始 PNG 附件傳輸。

在 Mac 與 Linux 兩端執行測試時同時設定 `AOS_TEST_FILE_PASTE=1`，可改測 Finder 的檔案貼上流程。Mac 將同一張合成 PNG 存到私有暫存目錄，以原生檔案 URL 寫入獨立剪貼簿，隨即送出貼上與 Enter。Linux 收到貼上鍵才向 Mac 讀取檔案，面板必須保留含中文及空格的檔名、完整內容與描述。此模式也可搭配下方的生圖與即時預覽驗證。

#### 首次貼上與生圖驗證

Linux 主機沿用原生 YourDesk 的剪貼簿協定。接收端在收到對方的 `hello` 之前會丟棄 `begin`，因此桌面主機必須先收到檢視端的能力公告才能回覆就緒。建置時透過既有 Go overlay 套用此條件，來源版本若改變握手程式碼，建置會要求重新核對。

- 使用 `AOS_TEST_LATE_HELLO=1 sh tests/yourdesk_mac_build.sh ../YourDesk build/mac-late` 建置延遲公告的 Mac 檢視端，重跑上面的步驟。測試只延後剪貼簿監看程序 1.5 秒，按鍵、資料與確認均經過原生通道。確認第一次貼上就包含圖檔、尺寸和描述，且只送出一次。
- 若要追加實際改圖，在已安裝 Z-Image Turbo 且有足夠可用顯存的測試站台，以具有 GPU 存取權的一般桌面帳號執行 Linux 測試，設定 `AOS_TEST_IMAGE_WORKER=/opt/agenticos/agenticos`。測試會解析面板送出的改圖命令，開啟暫存原圖後移除其目錄項，再以相同檔案描述符呼叫生圖程序。確認輸出位於暫存家目錄且 PNG 為 512 × 512。此測試直接呼叫生圖程序，未經 Session 的模型卸載與對話歷史寫入。預設不啟動模型。

若要涵蓋對話寫入與重開，除了 `AOS_TEST_IMAGE_WORKER`，再把 `AOS_TEST_SESSION` 設成相同版本的 Linux 程式庫測試執行檔絕對路徑。可用 `cargo test --locked -p agenticos --lib --no-run` 建置。測試會執行 `session::tests::yourdesk_image_history`，使用暫存家目錄和測試面板的對話識別碼，將面板送出的原始命令交給 Session。成功時只清除一次草稿，重開後從磁碟讀回問題及回覆，再將八段預覽還原成 160 × 160 RGB 像素，比對生成圖片的縮圖。最後用已安裝的 `--conversation-history` 核對文字、角色及時間。此模式會在 Session 交付原圖後核對檔案描述符與草稿指向同一個檔案，並將暫存原圖權限設為 000。確認以路徑重開會遭拒、描述符仍能讀到 PNG 檔頭，才啟動實際生圖程序。測試只改動隔離目錄內的合成圖片，暫存家目錄所在的掛載點須允許執行測試程式。

#### 改圖期間維持遠端連線

沿用上述對話重開測試。在 Mac 與 Linux 兩端設定 `AOS_TEST_LIVE_PREVIEW=1`，各自保留標準輸出。Linux 端另將 `AGENTICOS_WEBVIEW_RENDER_NODE` 設為桌面使用的 GPU 裝置，並確認測試帳號有存取權。Mac 指令最後加上一個尚未存在的測試畫格檔名，例如 `build/mac-viewer "$room" once 1408 preview.jpg`。該檔案包含隔離測試面板的完整畫格，測試完成後可刪除。

若要檢查送出前的縮圖，在 Mac 設定 `AOS_TEST_DRAFT_PREVIEW=1`。測試會先等到面板在輸入欄上方完成縮圖，收到畫格後才送 Enter。畫格保存在同目錄的 `preview.jpg.draft.jpg`。兩個畫格檔名都必須未使用，避免誤認上次的結果。預設仍測貼上後立即送出。

若要檢查沒有滑鼠事件時是否仍會更新，在 Mac 同時設定 `AOS_TEST_STATIONARY=1`。檢視端收到第一張帶有有效序號的畫格才會貼圖，送出後不再移動滑鼠。未設定時保留持續移動滑鼠的測試。兩種測試都要在三秒內收到新的畫格序號。

Mac 貼上後立即送出，測試面板收到完整指令即啟動推論。測試程式以普通帳號執行，無法代替系統桌面釋放閒置文字模型。若顯存不足，先在模型管理介面確認沒有使用中的工作，再卸載閒置模型。桌面顯示「記憶體不足」時，請檢查 GPU 與主機可用記憶體。原圖權限與圖片解碼失敗各有獨立訊息。

Session 重新開啟對話後，測試面板重播實際收到的桌面訊息，包含八段縮圖。正式對話 WebView 須顯示圖片，且中央 112 × 112 的像素須與桌面解碼結果完全相同。檢查範圍避開縮圖的圓角。通過後面板在頂端加上同步色塊，Mac 儲存該 JPEG，並繼續接收至少三個有新序號的畫格。

隔離面板的左上角由左至右依序是白、黑參考格，12 個由低位開始的序號格，以及送出狀態格。每格寬 16 像素、高 32 像素。Mac 從解碼後的 JPEG 讀取序號，忽略重播或倒退的畫格。測試要求送出後至預覽前至少有一次更新。從貼上至預覽後，相鄰更新間隔超過三秒也會失敗。Session 推論測試另設 120 秒上限，等待推論期間也會持續檢查畫面。這項量測反映隔離面板每 150 毫秒重繪時遠端看到的更新間隔，無法用來推算一般桌面的每秒畫格數。

在裝有 Pillow 的環境執行 `python3 tests/yourdesk_preview_check.py mac.log linux.log preview.jpg`。原圖大小和 SHA-256 必須完全相符。檢查程式按 Linux 回報的實際縮圖位置擷取中央區域，分成 4 × 4 區計算 RGB 通道平均值。考量 JPEG 有損壓縮，48 個值的絕對差平均不得超過 3，任一差值不得超過 8。

#### 單獨驗證生圖程序的原圖存取權

在 Linux 站台以有 GPU 權限的一般帳號執行下列測試。請先確認站台閒置，並將最後一個參數換成已安裝、支援圖生圖的模型名稱。

```sh
python3 tests/mcp_image_smoke.py /opt/agenticos/agenticos --source-fd z-image-turbo
```

測試只使用暫存目錄內的合成 PNG。先開啟原圖再撤銷讀權，確認直接開檔回報 `chat_source_access`。接著用截斷的 PNG 取代原路徑，交付截斷檔案時應收到 `chat_source_invalid`。最後交付先前開啟的完整原圖，應成功產生一張 512 × 512 的 PNG。這項測試只涵蓋生圖程序。要驗證 Mac 貼圖與畫面更新，請再執行上方的遠端連線測試。
