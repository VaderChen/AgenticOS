# AgenticOS

AgenticOS 在 X64 與 ARM64 Linux 上啟動單一工作區的 Agent 桌面。Rust 服務負責對話、Responses API 和 App 管理，原生 C 桌面接收觸控、滑鼠與鍵盤。P10 由內部 eMMC 啟動，板上的 Rust 服務透過 Wi-Fi 連線。USB 可供維護及救援。

P10 實機驗收時，Mac 已偵測到平板的 USB 資料裝置移除。平板在這段期間以 `wlan0` 為預設路由，透過 llmproxy 收到 `P10-WIFI-OK`。之後平板自動重新開啟 USB，Mac 也重新登入了維護主控台。

## 從原始碼開始

首次簽出後，先執行 `./scripts/prepare-source-assets.sh`，再依下方步驟建置。準備資源需要 Node.js、C 編譯器、pkg-config、Cairo、FreeType、FFmpeg、curl、shasum 與 patch。腳本會依固定版本和 SHA-256 下載字型、碼表與第三方依賴，並產生提示音、開機動畫和測試映像。

## 開機動畫

Linux 桌面與 X64、ARM64 UEFI 映像共用 AgenticOS 的雙斜框開機動畫。原始 GIF 為 640 × 400、36 幀，每秒 20 幀，長 1.8 秒。面板就緒後播放一輪，再切到桌面。播放器會依面板比例置中，並套用裝置的旋轉設定。[預覽開機 GIF](assets/boot/agenticos.gif)

P10 從 eMMC 重新開機實測，Linux 核心啟動後第 1.95 秒顯示動畫，送出全部 36 幀，第 3.94 秒顯示桌面。從面板另擷取了六張不同時刻的畫面，核對圖案、顏色與橫向位置。

更換美術時，更新 `assets/boot/agenticos.gif` 並重新建置目標架構。建置工具透過 FFmpeg 解碼 GIF，將首幀及後續有變化的區域編入執行檔。Linux 安裝包也會將原始 GIF 放在 `/opt/agenticos/agenticos-boot.gif`。

## 桌面與應用程式

Linux 桌面依 framebuffer 尺寸設定畫布。1280 × 720、1280 × 800 與 1920 × 1080 可使用原生像素。超過 1920 × 1200 畫布範圍時會等比例縮放。P10 的 1920 × 1200 面板沿用 960 × 600 觸控介面。VirtualBox 的 USB Tablet 使用絕對座標，支援滑鼠移動、點擊與拖曳。

P10 可用實體音量鍵調整喇叭音量。按鍵時會短暫顯示音量條與百分比，點右上喇叭圖示可調整音量或靜音。點右上螢幕圖示，可點選或拖曳亮度條，在 1% 至 100% 之間即時調整背光。點「關閉螢幕」或短按電源鍵即可熄屏，再按電源鍵會恢復熄屏前的亮度。螢幕關閉期間暫停桌面動畫，背景服務繼續運作。

左上系統選單可開啟設定、終端機、計畫與活動監視器。左下 Dock 可用觸控開啟 Apps、Google Chrome、終端機及計畫。右側半透明狀態列以圖示呈現網路、電量、帳號、用量與輸入狀態，時鐘顯示時、分。點圖示可查詢詳細資料。在視窗右上角可最大化、縮小或關閉，縮小的視窗可從畫面底部還原。Apps 頁支援安裝、開啟和卸載套件。

點右上角藍牙圖示，或從「系統設定」開啟「藍牙」。先讓鍵盤或滑鼠進入配對模式，點「搜尋裝置」，選取名稱後點「配對」。若鍵盤要求輸入畫面上的數字，請在該鍵盤輸入後按 Enter。裝置詳細資料可用來連線、中斷連線或移除配對。

X64 與 ARM64 桌面共用相同的藍牙介面與 Rust 服務協定。一般 Linux 需啟用系統 D-Bus 及 BlueZ 的 `bluetoothd`。P10 的板級服務將 Qualcomm 控制器連到隔離的 BlueZ 客體，再把鍵鼠事件送入桌面的 Linux 輸入層。配對金鑰保存在獨立資料碟，更新客體時會保留。已配對周邊且藍牙開啟時，服務會保持可連線。沒有配對或連線時，關閉視窗後會釋放客體記憶體。

桌面的裝置與監控查詢採用逐筆回呼。藍牙視窗可在控制器啟動時先點搜尋或取消。BlueZ 發現裝置時，桌面依裝置 ID 新增一列。名稱、連線或配對狀態變動時更新原列，服務移除裝置時也會同步移除該列。搜尋期間即可點選裝置，重新整理時也能接收其他裝置的事件。

點狀態列的網路圖示可查看 Wi-Fi、有線網路與系統 DNS。Wi-Fi 已連線時優先顯示訊號圖示，其餘時間顯示網路線，離線時加上斜線。介面卡片的「詳細內容」可查看位址、閘道與無線訊號。

系統介面依使用者的任務將相關控制或讀值放在同一張卡片，以圓角、細邊框與留白區隔分類。有下一層資料時，摘要卡片在右下角提供「詳細內容」，詳細頁可返回。WebView App 可使用 `article.aos-card`，以原生 `details` 與第一個子元素 `summary` 展開細節。導向其他頁面時，使用卡片頁尾內的連結，並在無障礙名稱中帶入分類名稱。

Wi-Fi 設定頁開啟時訂閱 `wpa_supplicant` 的基地台新增、移除與掃描完成事件，並讀取基地台快取。相同 SSID 的多個基地台合併顯示。開啟硬體資訊時，每找到一台裝置便可檢視，後續讀到的驅動與韌體版本會補到原列。活動監視器逐筆接收本機讀值、IPMI 感測器以及 Redfish 各頁資源。關窗會釋放該視窗的訂閱或查詢程序。

桌面以同一款 20 像素反鋸齒圓環表示等待。搜尋藍牙和 Wi-Fi、讀取硬體與監控資料、開啟 Apps、等待 Agent 回覆或瀏覽器首個畫面時，圓環會出現在對應操作旁。搜尋期間仍可操作已出現的結果。完成、取消或出錯時移除圓環。縮小視窗、完全遮住圓環或熄屏時，系統暫停該動畫的畫格排程。可見時以每秒 30 格為目標，只更新變動區域。

原生桌面與 WebView 共用按鈕強調色、選取底色、焦點框、圓角和圓環尺寸。系統的色彩與尺寸定義在 `linux/theme.def`，內建計算機也使用這些設定。Web App 使用一般 HTML 控制項即可取得預設樣式。主要按鈕可加上 `aos-primary`。時間未知的作業可放置 `<progress aria-label="正在載入"></progress>`，有進度數值時則指定 `value` 和 `max`。等待說明應跟隨 App 語言。WebKit 在本機 App 的頂層文件套用樣式，App 可覆寫內容區的外觀。[WebKit 樣式表介面](https://webkitgtk.org/reference/webkit2gtk/2.36.6/webkit2gtk-4.0-WebKitUserContent.html)

應用程式可使用 `agenticos-monitor hardware --ui-events` 接收硬體紀錄，以匯流排及裝置 ID 辨識同一台設備。`agenticos-monitor watch <名稱> --ui-events` 逐行送出 `BEGIN`、帶索引的 `R` 紀錄及 `END`，失敗時送出 `ERR`。同一輪查詢內，相同索引代表同一筆讀值。`--json` 可取得完整結果。

P10 實機冷啟動藍牙時，點右上角圖示後可先按搜尋。三輪實際畫面的中位數為 0.27 秒可按搜尋、9.49 秒顯示第一台附近裝置，前版分別是 10.19 秒與 12.03 秒。控制器就緒的中位數是 8.43 秒。沒有配對或連線時，五輪均在關窗後 8.62–9.69 秒回收藍牙客體，待機只留下約 0.33 MiB RSS 的藍牙閘道。

Chrome 與 WebView App 開啟時會顯示經過的分、秒。連上繪圖服務後，視窗會顯示「正在等候第一個畫面」。可以先縮小視窗繼續對話，載入作業會在背景接續。

介面提供繁體中文、英文、日文與韓文。系統使用 SIL Open Font License 的 Noto Sans、Noto Sans TC、Noto Sans JP 與 Noto Sans KR，依語言選擇漢字字形。開發者僅提供舊版雙語 App 標籤時，其他語言會顯示英文。字型來源與校驗值保存在 assets/fonts/noto 目錄。[Google Fonts 字型原始碼](https://github.com/google/fonts/tree/5026800714d07231937d92eb4cceabf06e05d74e/ofl)

封裝唯讀 ext4 映像時會依檔案系統保留的時間精度重建 Fontconfig 快取。以全新使用者啟動 ARM64 映像並列出字型，Chrome 與 WebView 原先分別重建 15 份與 5 份快取，新版兩者都能直接使用映像內的索引。[Fontconfig 的快取時間檢查](https://chromium.googlesource.com/external/fontconfig/+/refs/heads/master/src/fccache.c#819)

| 圖形介面 | 桌面與 App 的運作方式 |
| --- | --- |
| 原生 2D | 原生元件與 TrueType 字形產生畫面。Vulkan 計算著色器執行圖層合成、狀態列透明混色、縮放、旋轉與面板色彩轉換。無相容 GPU 時原生桌面可使用 CPU 合成。 |
| 系統 WebView | WPE WebKit 執行 HTML、CSS 和 JavaScript。系統傳入文件與觸控、鍵盤事件，接收共享記憶體或 DMA-BUF 畫格。具備 DRM 與 EGL 的平台可匯入 GPU 紋理，P10 的隔離客體提供像素畫格，由板上的 Adreno 完成桌面合成。 |
| Vulkan 3D | App 透過系統提交有深度與頂點色彩的三角形。GPU 使用圖形管線、深度緩衝區與離屏渲染目標。開啟「3D 檢視器」後可點畫面左右兩側旋轉模型。 |

原生 2D 的局部重繪只上傳著色器會取樣的小區塊，涵蓋雙線性插值與狀態列背景混色所需的相鄰像素。著色器沿用整個面板的座標，支援分數倍率與四個旋轉方向。相容的 16、24、32 位元 framebuffer 均可使用 Vulkan 合成。桌面優先以 Linux 的 `memfd_create` 建立繪圖程序的共享緩衝區，舊核心也可使用 `/run` 暫存檔。

共用程式透過標準 Vulkan loader 選取裝置。P10 的板級轉接程式從唯讀原廠分割區取得 Adreno 驅動與韌體。平板的 Linux 3.18 缺少 WebKit 程序沙箱使用的命名空間，因此 WebView 可在本機執行無網路介面的唯讀 Linux 客體。一般 Linux 平台可直接使用原生 WPE。Web App 可載入套件自身的文件和程式，瀏覽器程序使用獨立身分與暫存工作階段。[WPE 平台架構](https://wpewebkit.org/about/architecture.html)

Android WebView 提供非同步初始化，並把網頁交給獨立的渲染程序。Android 的 EGL 層也會將驅動產生的繪圖快取存到磁碟。AgenticOS 桌面在開啟 Web App 時才啟動引擎，背景載入期間仍可操作其他視窗。相容客體在封裝時用內建頁面編譯常用著色器，執行時依虛擬 CPU 設定選用唯讀快取。P10 的 WebView 繪圖與主機的 Adreno 桌面合成分開執行。[Android WebView 啟動指南](https://developer.android.com/develop/ui/views/layout/webapps/optimize-webview-startup) · [Chromium Android WebView 架構](https://chromium.googlesource.com/chromium/src/+/main/android_webview/docs/architecture.md) · [AOSP EGL 快取](https://android.googlesource.com/platform/frameworks/native/+/master/opengl/libs/EGL/egl_cache.cpp)

2026-12-01 在同一台 TB-X705F 以 eMMC 開機，關閉預熱，依序從 Apps 點開內建計算機。每輪先釋放客體映像的檔案快取，用面板的數字判定載入和計算是否完成。計算機沒有參與著色器快取訓練。

| 實機觸控操作 | 原版 | 新版 |
| --- | ---: | ---: |
| 點開計算機到顯示 `0` | 361 秒 | 90 秒 |
| 四次觸控輸入 `7 + 8 =` 到顯示 `15` | 40 秒 | 5 秒 |

另一個 320 × 200 的測試頁等 JavaScript 綁定點擊事件後才顯示綠色。原版從啟動到綠色首幀為 547.54 秒，新版為 96.06 秒。三次單擊各等待畫面變色後才送下一次，原版用時 17.98、23.75、2.95 秒，新版用時 44.20、0.68、0.53 秒。新版的第一次單擊仍可能有明顯停頓。關閉後 0.24 秒即回收客體，回到桌面時 WebView 模擬器程序數為零。

P10 的主要耗時來自 QEMU 軟體模擬與客體內的網頁繪製。新版直接載入 App 文件，使用預先建好的唯讀著色器快取，並在 P10 軟體模擬時將客體 Linux 的週期計時器從 1,000 Hz 改為 100 Hz。Adreno 506 負責桌面合成與原生 Vulkan 3D。計算機 870 × 466 畫格使用既有的無損編碼，傳輸量可從 1,621,680 降到 51,296 位元組。

桌面合成器在首幀之後比對像素與圖層，只提交受影響的面板區域，含半透明圖層的模糊邊界。Rust 服務初始化期間即可開啟桌面，WebView 預設在開啟 HTML App 時啟動，縮小視窗會保留頁面，關閉後會釋放記憶體。管理員可建立 `/etc/agenticos/webview-prewarm` 空檔並重啟桌面，讓 WebView 在可用 RAM 達 1 GiB 時預熱，以縮短首次開啟的等待。開啟 Chrome 會暫停背景預熱。移除標記檔並重啟桌面即可恢復按需啟動。P10 開關時鐘視窗，修改前後各取 24 次畫面提交，中位數由 147 降為 40.5 毫秒。從 Linux 核心啟動到桌面首幀，原版量到 3.120 秒，新版五次 eMMC 重開機為 2.920 至 3.154 秒，中位數 2.953 秒。加入視窗載入狀態後最近一次量到 2.970 秒。

Google Chrome 來自 Google 簽章套件。具備所需桌面元件及程序命名空間的 Linux 主機可直接執行，P10 使用獨立的本機 Linux 客體。瀏覽器以獨立帳號保存設定，工具列提供返回、重新整理、網址列與觸控鍵盤。客體在專屬 D-Bus 工作階段啟動 Chrome，純虛擬顯示器使用軟體繪製。畫面透過私有通道傳送 Hextile 分塊或原始像素。一次 ARM64 發行映像的驗收，從連上顯示服務、開啟版本頁到讀取測試網頁，共收到 1,096 個 Hextile 矩形。整段的像素資料為 1,395,934 位元組，對應 15,921,092 位元組的原始像素。[Google Chrome 軟體庫金鑰](https://www.google.com/linuxrepositories/) · [RFB 畫面編碼規格](https://www.rfc-editor.org/rfc/rfc6143#section-7.7.4)

在缺少 KVM 和 PID 命名空間的舊 Linux 主機上，Chrome 客體使用單執行緒 TCG，依已執行的指令數推進客體計時。這讓瀏覽器的子程序能在預設期限內啟動。具備 KVM 的主機優先使用硬體虛擬化。客體透過 DHCP 使用 QEMU 的 DNS 轉送，也會取得主機網路設定中的備援 IPv4 DNS。[QEMU 指令計時](https://www.qemu.org/docs/master/devel/tcg-icount.html)

按 Chrome 視窗右上角的關閉鈕後，桌面可繼續操作。顯示服務會等 Chrome 保存設定並退出，再由客體同步設定磁碟。可在 Chrome 的 Linux 建置環境執行 `sh tests/browser_session_smoke.sh`，驗證顯示連線中斷時的關閉順序。

2026-12-02 在 P10 關閉預熱、每次重啟客體測量。Chrome 各用全新的測試設定碟，從啟動到收到工具列畫格，原版為 260.84 秒，調整後為 199.73 秒。這台平板的單執行緒指令模擬改用一個 Cortex-A55 虛擬 CPU。桌面收到 Chrome 畫格時會立即喚醒，縮放畫面時各列共用水平取樣位置。將 960 × 520 畫面縮放到 871 × 451，三輪實測的每幀中位數由 2.39 降為 1.74 毫秒。[QEMU 指令計時與虛擬 CPU 排程](https://www.qemu.org/docs/master/devel/multi-thread-tcg.html)

同機的 WebView 保留兩個虛擬 CPU，在 P10 軟體繪圖客體中縮短 LLVMpipe 編譯著色器的時間。320 × 200 的測試頁以 JavaScript 綁定完成的畫格判定可操作，兩輪原版為 92.35、94.19 秒，調整後為 91.83、90.16 秒。第一次點擊到變色原為 42.84、41.36 秒，調整後為 13.73、13.35 秒。連續點擊的那一輪，後三次的中位數從 0.86 秒增加到 1.26 秒。計時包含新客體啟動，主機檔案快取由 Linux 管理。[Mesa LLVMpipe](https://docs.mesa3d.org/drivers/llvmpipe.html)

P10 實測先還原前一輪的測試分頁，再點關閉。客體約 33 秒後退出，從平板設定磁碟唯讀查得 Chrome 寫入的結束狀態為 `Normal`。X64、ARM64 發行映像各自以全新設定檔測得相同結果。另在 ARM64 開啟兩個 Chrome 視窗並中斷顯示通道，瀏覽器寫入 `SessionEnded`。

TB-X705F 在第一個 DNS 無回應的 Wi-Fi 上完成了觸控測試。正式套件從 eMMC 重新開機後，第 246 秒擷取到 Chrome 工具列。這次僅輸入網域時遇到 HTTPS 升級警告，從網址列重新輸入 `https://example.com/` 後，第 568 秒擷取到網頁內文。另兩次直接輸入完整 HTTPS 網址，分別在第 405、502 秒擷取到內文。點開 Chrome 網站資訊後，實機顯示「Connection is secure」。X64、ARM64 發行映像另在 QEMU 以全新設定磁碟開啟 Chrome 版本頁及同一個 HTTPS 網址。

終端機提供互動式 PTY、捲動、實體與觸控鍵盤，使用一般 Linux 帳號。可用 `ip`、`ss`、`ping`、`traceroute`、`dig`、`host`、`nslookup` 診斷網路，使用 `curl`、`wget` 存取網站，或以 OpenSSH 的 `ssh`、`scp`、`sftp` 連接自己的主機與傳送檔案。`ssh-keygen` 可建立登入金鑰。主控台及 Agent 可用 `metrics` 取得本機感測資料，用 `netinfo` 取得介面位址。

### 活動監視器

左欄「這台裝置」下方依序提供「程序列表」、「磁碟狀態」與「網路狀態」。這三頁每兩秒更新一次，縮小視窗會暫停取樣。速率需要連續兩筆讀值，首筆以破折號表示。

- 程序列表顯示目前可見的 PID，可點 PID、CPU 或 MEM 欄名排序。MEM 是該程序的常駐記憶體。點選一列可查看父程序、執行狀態、執行緒數、虛擬記憶體、累計 CPU 時間和 nice 值。
- 磁碟狀態按掛載位置列出檔案系統。卡片顯示已使用容量與總容量，詳細內容包含裝置、存取模式、可用空間，以及核心提供的區塊裝置讀寫速率。
- 網路狀態包含實體、虛擬與回送介面。卡片顯示接收及傳送速率，詳細內容可查看鏈路狀態、IPv4、IPv6、MAC、累計流量及錯誤數。每次取樣都會更新計數；介面或位址有變動時，監視器會在下次取樣重讀屬性。

點狀態列心電圖圖示可查看 CPU、GPU 與記憶體用量趨勢。裝置每秒取樣，CPU 使用率來自兩次核心累計值的差，記憶體依 Linux 可用容量計算。GPU 資料由 KGSL 或 DRM 驅動提供。缺少使用率時顯示破折號，仍可列出可讀取的時脈。舊版驅動的溫度刻度無法判定時，介面以 `raw` 標示原始讀值。

「加入控制器」可登錄 Redfish 的 HTTPS 來源，或 IPMI 的主機名稱及選用連接埠。選取來源後，「感測器」列出最新讀值，點一列可查看該次取樣的健康狀態與上下限。零值門檻會保留。「設備資訊」可查看型號、韌體或電源狀態，實際欄位依控制器提供的資料而定。每次遠端讀取完成後間隔 15 秒再取樣，連線中斷時保留上次成功時間和數值。

Redfish 驗證 TLS，支援私有 CA 的 PEM 檔。可讀取 Systems、Chassis、Managers、Sensors、EnvironmentMetrics、ThermalSubsystem、PowerSubsystem，以及舊版 Thermal 和 Power。單一選用資源回傳 403、404 或 410 時，畫面會列出該資源的狀態，並保留可讀取的感測器。集合支援同來源分頁，每次最多 160 個請求，達上限時顯示部分結果。[DMTF Redfish 資料模型](https://redfish.dmtf.org/schemas/DSP2046_2025.2.html)

IPMI 使用 RMCP+ 的 USER 權限讀取感測器、韌體及機箱狀態。預設加密套件為 17，舊設備可明確選擇套件 3。控制器提供門檻時，CLI 的 JSON 會附上警告、嚴重及不可恢復的上下限。密碼可從平板的密碼欄位或終端機提示輸入，設定檔保存在使用者專屬目錄，權限為 `0600`。[IPMItool 感測器實作](https://github.com/ipmitool/ipmitool/blob/master/lib/ipmi_sensor.c)

```sh
agenticos-monitor read local --json
agenticos-monitor add redfish rack https://bmc.example.org reader --ca /path/to/ca.pem
agenticos-monitor add ipmi chassis bmc.example.org reader
agenticos-monitor watch rack
agenticos-monitor inventory chassis --json
agenticos-monitor watch rack --inventory
agenticos-monitor list
agenticos-monitor remove rack
```

可用 `node tests/redfish_smoke.cjs /完整路徑/agenticos-monitor` 驗證私有 CA、新舊感測器、設備資訊、分頁及部分資源失敗。Linux 安裝 OpenIPMI 和 IPMItool 後，執行 `sh tests/ipmi_smoke.sh /完整路徑/agenticos-monitor` 可在回送介面檢查 30 °C、告警門檻與韌體版本。

### 計畫與長任務

在 Agent 對話輸入 `/plan 盤點本機硬體並整理報告` 可以先審閱步驟，再從「計畫」按執行。輸入 `/task` 加上目標即可直接在背景執行。計畫、步驟成果及實際工具讀值會逐回合寫入同一工作區。可從視窗查閱成果、暫停、補充要求、繼續或取消，前景仍可繼續對話。

服務恢復後從尚未完成的步驟接續。背景計畫可保存文字成果、使用唯讀核心工具，以及依要求建立與安裝宣告式 App。單一計畫上限為 12 個步驟與 20 個模型回合，連續兩次失敗或重複取回相同資料會暫停。已暫停或取消的工作會捨棄稍後才抵達的舊回覆。

## 建置與安裝

建置主機需要 Cargo、cargo-zigbuild、X64 與 ARM64 的 Rust musl target、Zig、FFmpeg、HarfBuzz 的 `hb-subset`、Vulkan 標頭與 `glslangValidator`。建置 P10 的驅動轉接程式時，請將 `ANDROID_NDK_HOME` 指向已安裝的 Android NDK。工具鏈與 WebKit 套件使用 Docker 或 OrbStack 建置。

```sh
./build.sh --linux ARM64
./scripts/package-linux-toolchain.sh ARM64
./scripts/package-linux-webview.sh ARM64 native
./scripts/package-linux-webview.sh ARM64 vm
./scripts/package-linux-network.sh ARM64
./scripts/package-linux-browser.sh ARM64
./scripts/package-linux-desktop.sh ARM64
```

將參數換成 `X64` 即可建置相同功能的 X64 版本。標準桌面封裝於 `dist/AgenticOS-Linux-<架構>.tar.gz`，開發工具獨立封裝。解壓縮後，以系統權限執行 `./install-desktop`，在已安裝本專案 Linux 的 P10 則執行 `./install-desktop TB-X705F`。具備 WPE WebKit 2.54、EGL、GLES、libepoxy 和使用者命名空間的系統優先使用原生引擎。相容客體隨完整套件提供，可離線啟動。程式、字型與 SDK 安裝於系統目錄，大型工具鏈及虛擬客體放在 `/var/lib/agenticos-dev`。啟動入口為 `/opt/agenticos/agenticos --linux-desktop`，工作目錄為 `/opt/agenticos`。

安裝時，Chrome 與 WebView 的唯讀系統映像以稀疏檔案保存。各版本可共用內容與屬性相同的系統映像、客體核心、initramfs 與語音模型。要整理先前安裝的正式版本，可以系統權限執行以下指令。映像整理會核對原始套件的 SHA-256，保留每一版的回復路徑。若映像已稀疏化，可在第一個指令加上 `--share-only`，只檢查可共用的檔案。

```sh
/opt/agenticos/compact-system-images
/opt/agenticos/install-voice --compact
```

含 Google Chrome、WebView 及網路 CLI 的標準安裝包為 `dist/AgenticOS-Linux-<架構>.tar.gz`。既有系統也可分別執行 `/opt/agenticos/install-toolchain` 或 `/opt/agenticos/install-webview` 並附上套件路徑。一般 Linux 可在已配置 wpa_supplicant、wpa_cli 與 udhcpc 的專用無線介面執行 `/opt/agenticos/agenticos-wifi <介面名稱>`。P10 在開機時自動啟動此服務。

在已安裝相容版 WebView 的 P10，可用新版安裝器套用增量更新。將套件放到平板上，在套件所在目錄執行以下指令，關閉並重新開啟 Web App 即會使用新版。

```sh
/opt/agenticos/install-webview ./AgenticOS-WebView-P10-TCG-Update.tar.gz
```

安裝器先比對基底，與先前版本共用原有的唯讀系統碟及模擬器，校驗完成才切換。P10 在軟體模擬時選用套件內的 100 Hz 客體核心與配對模組，平板本身繼續使用原來的開機核心。重新交給安裝器先前的完整套件即可切回原版。`scripts/package-webview-overlay.sh` 可從已解壓的基底、同架構的 WebKit 服務和新的輸出目錄建置引擎與繪圖快取更新。`scripts/package-p10-webview-update.sh` 可將配對的核心與上述更新封成 P10 增量包。

## 讓 Agent 設計 App

Agent 可用 `design_app` 建立宣告式 App 或以 `build_native_app` 在本機使用 GCC、G++ 或 rustc 編譯 C17、C++20 和 Rust。安裝後在 Apps 頁開啟，原生 App 的「執行」動作讀取一行輸入並交回結果。建置及執行都使用唯讀工具鏈、私有掛載與網路命名空間，以及非特權 App 身分。系統 shell 可用 `agenticos-dev g++ --version` 和 `agenticos-dev cargo --version` 檢查開發環境。

實機驗收涵蓋 C、C++ 與 Rust App 的編譯和執行。另一次從對話要求 Agent 建立平方計算 App，平板完成 C++ 設計、編譯和安裝，輸入 `13` 得到 `169`。

套件的選用 `view` 欄位可以是 `web` 或 `vulkan`。WebView 的 `html` 與 `script` 各有 12,000 位元組上限，文件以 `<script src="/app.js"></script>` 載入自己的程式。Vulkan 的 `vertices` 接受一至 128 個三角形，每個頂點依序提供 x、y、深度、紅、綠、藍。x、y 的範圍為 −1 至 1，其他分量為 0 至 1。[計算機套件](apps/calculator.aosapp) · [3D 檢視器套件](apps/solid.aosapp)

原生 App 可透過 C/C++ 的 `<agenticos.h>` 呼叫 `agenticos_present(view_json)`，Rust 可引入 `/usr/share/agenticos/agenticos.rs` 並呼叫 `present`。系統會驗證回傳內容，再交給目前 App 的視窗。

WebView 的端對端測試會送入 HTML、CSS 和 JavaScript，讀取中心像素，再送出點擊。通過時按鈕從綠色 `#339966` 變成藍色 `#174ca2`。安裝後可用一般使用者執行下列命令。

```sh
cc -std=c11 -O2 tests/webview_smoke.c -o /tmp/agenticos-webview-smoke
/tmp/agenticos-webview-smoke /usr/local/libexec/agenticos-webview-launch
```

## UEFI 原型與 QEMU 映像

在專案目錄執行以下任一指令。主機需有 QEMU 及對應的 EDK II 韌體。此工作目錄已建置 macOS 主機執行檔與兩種客體映像。換到其他主機時，先執行 `./build.sh` 重新建置。

```sh
./run.sh --arch ARM64
./run.sh --arch X64
```

省略參數時，啟動器依本機 CPU 選擇架構。每個 `.img` 都是含 GPT、FAT32 EFI 系統分割區與核心的 **64 MiB 預安裝磁碟**。啟動器以快照方式掛載開機映像，另接一顆可寫入的 NVMe 資料碟。Rust 服務在主機保存聊天、帳號及 App 狀態，客體核心保存主控台與 Agent 寫入的檔案。

| 目標 | 預安裝磁碟 | UEFI 入口 | 已驗證硬體組態 |
| --- | --- | --- | --- |
| X64（AMD64） | `dist/AgenticOS-X64.img` | `EFI/BOOT/BOOTX64.EFI` | QEMU Q35、GOP、i8042 PS/2、16550、Local APIC |
| ARM64（AArch64） | `dist/AgenticOS-ARM64.img` | `EFI/BOOT/BOOTAA64.EFI` | QEMU virt、RAMFB/GOP、VirtIO MMIO 鍵鼠、PL011、GICv2 |

兩張映像分別經過對應的 UEFI 韌體開機。ARM64 自製核心的板級支援以 QEMU virt 為目標。Apple Silicon Mac 可作為主機執行此原型。Lenovo TB-X705F 實機目前從內部 eMMC 啟動 Alpine Linux，作為平板移植與更新開發環境。

## 第一次使用

1. **選擇主畫面。** 首次進入會看到簡易畫面。中央的圓球與霧帶使用兩至三個隨機色調，約每九秒平滑過渡至下一組。待機與收音時，彩霧的目標更新率都是每秒 30 幀。P10 的 Vulkan 合成器以面板原生解析度繪製球體與光環，在曲線邊緣取四個子像素樣本。右下角的設定圖示可切換「簡易畫面」和「桌面模式」，系統會記住選擇。Linux 桌面的左上系統選單可以開啟 Apps。
2. **連結帳號。** Linux 桌面的系統帳號目前顯示「尚未支援」。要啟用 Agent，請至「系統設定 → 連線 → AI 供應商」。在 UEFI 桌面按 F4，或切到桌面模式後選擇登入。已設定裝置 API 的安裝版本會沿用現有的模型。使用 ChatGPT 登入時，依照主機瀏覽器指示授權。 [官方登入與適用範圍](https://developers.openai.com/siwc/quickstart) · [官方 Responses 合約](https://developers.openai.com/siwc/token-sharing-open-source/models-and-inference)
3. **使用語音。** 開機時麥克風關閉。點簡易畫面右下的麥克風或按鍵盤 F3 才開始收音，結束時即關閉收音路由。音量越大，球體與霧帶起伏越明顯。說完停頓約 1.3 秒，或再點一次麥克風，即會結束收音。每次最多 60 秒。Vosk 在裝置端辨識，OpenCC 將中文轉成繁體，文字會直接交給 Agent。完整答覆會顯示在畫面上，平板依系統語言在本機合成並播放。開始下一次收音或切換桌面模式會停止朗讀。Linux 左上角系統選單常駐「對話模式」與「桌面模式」，目前模式旁會顯示勾號。對話模式也可用右下角的設定按鈕切換，桌面保留該區給訊息輸入與送出。可在同一段臨時對話繼續追問。點對話框右上角的垃圾桶會停止朗讀、清除這段對話，下一次提問從空白上下文開始。臨時對話只存在記憶體，桌面模式的對話紀錄不會列出。從建立起滿 30 分鐘便清除，重新啟動服務也會清除。桌面模式保有原有紀錄、鍵盤輸入，以及先確認語音草稿再送出的操作。
4. **管理 App。** 「應用程式」頁可安裝、開啟和卸載套件，也可匯入 `.aosapp`。內建程式庫提供計數器與記事本。卸載會移除執行資格，重新安裝後可沿用原有資料。
5. **請 Agent 設計 App。** 例如「幫我設計並安裝喝水計數器，每次加 250 毫升，也要能歸零」。Agent 透過 `design_app` 產生套件、驗證結構並保存，再依要求呼叫 `install_app`。App 會出現在同一個應用程式庫中。

### 鍵盤與語言

桌面模式中，你送出的訊息靠右，Agent 回覆靠左。桌面對話與簡易模式的臨時對話都預設使用目前的系統語言回覆。若系統設為繁體中文，輸入「hello」也會收到繁體中文回答。要讓某一則回覆使用其他語言，可以在該次訊息中明確指定，例如「請用英文回答」。語音辨識預設跟隨系統語言。在狀態列點選聲波圖示，可以固定使用另一種辨識語言，也可以切回「跟隨系統語言」。

簡易模式的朗讀一律使用目前的系統語言。切換系統語言會停止正在播放的朗讀，下一則回覆會使用新語言發音。單獨調整麥克風的辨識語言只影響輸入。

點狀態列的聲波圖示即可開啟「語音設定」。在「朗讀語速」滑桿上拖曳或點選位置，或用左右方向鍵逐格調整。範圍是 0.50 至 1.50 倍，每格 0.05 倍；1.00 倍是預設速度。放開滑桿後會保存，下一次朗讀即使用新速度。

Linux 繁體中文朗讀使用離線的 PrimeTTS 台灣華語女聲與小麥注音詞典。等待 Agent 回覆時會先載入語音模型和詞典。第一個語句合成後即送至播放器，後續語句可在前一句播放時合成。中文播報單獨提高音訊增益並保留峰值餘裕，側邊音量鍵仍可調整喇叭。「23°C」會念成「攝氏二十三度」，「0%」會念成「百分之零」。畫面保留原本的數字與單位。簡易模式有回覆時，光球上移，文字區可上下滑動，也可用方向鍵或翻頁鍵閱讀。按麥克風會聽到短促的上行音，結束收音時則會聽到下行音。

兩種模式的 Agent 回覆都支援 Markdown 標題、粗體、清單、引文、程式碼和表格。公式可用 `$…$` 或 `\(…\)` 放在文字中，也可用 `$$…$$` 或 `\[…\]` 獨立置中。支援根號、分數、求和、上下標等常用 LaTeX 寫法，例如 `$\frac{1}{2}$`。超出支援範圍的公式會顯示原文。

要刪除桌面對話，請在左側紀錄選取對話，點選該列的垃圾桶，核對名稱後按「刪除」。紀錄較多時可使用清單標題旁的箭頭翻頁。刪除最後一筆紀錄後，桌面會開啟一個空白對話。

| 操作 | 功能 |
| --- | --- |
| F1 | 在英文與繁體中文介面之間切換 |
| F2 | 切換英數及倉頡五代。輸入字碼後，空白選第一字，1–5 選字，Tab 翻候選頁 |
| F3 / F6 | 開始或停止錄音／切換辨識語言 |
| F4 / F5 / F7 / F8 | 開啟系統帳號（UEFI 桌面為登入或登出）／新增對話／系統資訊／切換 Apps 頁 |
| F9 | 切換主控台，Enter 執行指令，Page Up、Page Down 捲動輸出 |
| Page Up / Page Down | 捲動對話、App 欄位，或在程式庫中翻頁 |
| 程式庫中的 ↑、↓、Enter、Delete | 選取、安裝或開啟、卸載 |
| App 中的 Esc | 回到程式庫 |

介面字串集中在 `kernel/strings.tsv`。介面語言與辨識語言分開保存。字型包含 Unicode 基本多文種平面，第一版支援英文與繁體中文。

## 主控台與系統工具庫

可問 Agent「檢查裝置溫度與 GPU 時脈」，或執行 `agenticos-monitor sensors --json`，直接讀取活動監視器使用的熱區、CPU 0 時脈與 GPU 資料。P10 等舊核心的溫度刻度不明時會標為 `raw`。主機板或伺服器另可用標準 `sensors` 指令，或問 Agent「檢查風扇轉速」，取得 hwmon 驅動提供的轉速、電壓與溫度。虛擬機能看到的項目取決於宿主提供的裝置。[Linux thermal 介面](https://docs.kernel.org/driver-api/thermal/sysfs-api.html) · [Linux hwmon 介面](https://docs.kernel.org/hwmon/sysfs-interface.html)

若已知道 PID，可問 Agent「查 PID 123 的父程序與執行緒數」，或在終端機執行 `agenticos-monitor process 123`。加上 `--json` 可取得常駐與虛擬記憶體（KiB）、累計 CPU 秒數、啟動時刻（開機後的時鐘滴答數）和其他程序欄位。每次只讀取指定 PID 的資料，沿用程序列表的欄位與單位。[Linux 核心 procfs 文件](https://docs.kernel.org/filesystems/proc.html)

Linux 終端機內建 `lsblk`、`findmnt`、`lscpu` 與 `jq`。Agent 可搜尋「區塊裝置」、「掛載點」或「JSON 格式化」呼叫對應工具。`list_block_devices` 查詢 Linux 區塊裝置，系統工具 `lsblk` 顯示 AgenticFS 資料磁碟。

在 Linux 終端機執行 `agenticos-monitor processes`，可列出常駐記憶體（RSS）最高的十個可見程序，包含 PID、名稱及 KiB 數值。加上 `--json` 可供程式取用。也可以問 Agent「哪些程序佔用記憶體最多？」。RSS 包含共用頁面。

查詢「哪個程序占用 CPU」或執行 `agenticos-monitor processes --cpu`，可列出取樣期間耗用 CPU 時間最多的十個程序。工具間隔一秒讀取程序的使用者與核心 CPU 計數，以 PID 和啟動時間比對兩次取樣。百分比以單一邏輯核心為 100%，多執行緒程序可以超過 100%。加上 `--json` 可取得 PID、名稱及百分比。靜置時只列出有使用 CPU 的程序。

`agenticos-monitor power` 列出 Linux 核心偵測到的供電裝置、電量及充電狀態。加上 `--json` 可取得結構化資料，缺少的屬性以 `null` 表示。也可問 Agent「電池電量還有多少？」。

在系統主控台使用 `crc32 /路徑` 可重新讀取 AgenticFS 檔案，比對寫入時保存的校驗值。成功時會傳回八位十六進位 CRC-32。Agent 也可搜尋「檔案完整性」使用同一工具。

詢問「剩餘磁碟空間」可列出 Linux 各掛載點的可用容量。詢問「平均負載」可查看主機運作時間及最近 1、5、15 分鐘的平均負載。升級工具包時，安裝程式會在歷史版本之間共用內容、權限及修改時間相同的檔案。維護時也可執行 `/opt/agenticos/share-network-tools`。

在 Agent 詢問「虛擬記憶體」、「磁碟吞吐量」或「每核使用率」，可分別查詢 `vmstat`、`iostat`、`mpstat`。前兩項會列出開機以來的平均值及接下來一秒的取樣，`mpstat` 會逐核列出一秒內的使用率。終端機可直接使用指令自訂取樣間隔。

從桌面左上系統選單開啟「硬體資訊」，左欄依核心回報的硬體類別列出名稱與裝置數量，右欄顯示所選類別的裝置。首次開啟時優先顯示主機板或處理器。點選裝置的「詳細內容」可查看匯流排、識別名稱、硬體版本、韌體版本、驅動程式及驅動版本。左欄底部的「全部」可跨類別瀏覽。熱插拔後按「重新整理」即可更新，原先選取的裝置仍存在時會維持選取。版本欄位顯示「未提供」代表核心或裝置沒有公開該值。

終端機執行 `agenticos-monitor hardware` 可列出整份清單，加上 `--json` 可取得結構化資料。Agent 的 `list_hardware` 支援篩選和分頁，例如可問「列出 USB 裝置和它們的驅動」。掃描會依各裝置實際公開的 sysfs 屬性讀值，CPU 欄位可由逐核的 `/proc/cpuinfo` 補足，網卡另透過唯讀的 ethtool 介面查詢驅動與韌體版號。Agent 在同一次回答中以相同條件翻頁時共用該次清單，重查第一頁或變更條件時會重新掃描。回答結束即釋放清單。

在 Linux 終端機可用 `lsusb` 查看 USB 主機列舉的周邊，用 `lspci -nnk` 查看 PCI 裝置、廠商和裝置代碼及綁定驅動。`nproc` 顯示程序可用的處理單元數，`getconf PAGESIZE` 以位元組顯示記憶體分頁大小。Agent 可用「USB 周邊」、「PCIe 裝置」、「可用處理器數」及「記憶體分頁大小」搜尋這些工具。有 PCI 匯流排的環境會提供 Agent 的 PCI 查詢。

TB-X705F 實機的一次查詢列出 621 個核心裝置節點，其中 345 個有綁定驅動。同一顆實體晶片可以公開多個節點。這台平板回報的 SoC 是 SDA450，硬體修訂版為 1.1，八個 CPU 核心的修訂版都是 r0p4。Adreno 506 的驅動是 `kgsl-3d`，內建 eMMC 的驅動是 `mmcblk`。這次查詢中沒有裝置公開獨立的驅動版本號。

Agent 根據目前與近期提問選出相關工具。需要其他能力時，可以呼叫 `find_tools` 搜尋完整目錄，取得名稱與參數，搜尋結果會保留到該次任務結束。例如「列出網路介面」、「找出這段文字含錯誤的行」或「請問新竹天氣如何」都能直接透過對話操作。

在啟用 PSI 的 Linux 核心上，可問 Agent「檢查資源壓力」，或執行 `agenticos-monitor pressure`。輸出分列 CPU、記憶體及 I/O，`avg10`、`avg60` 和 `avg300` 是對應秒數的等待時間百分比，`total` 是累計微秒。系統層級的 CPU `full` 沒有定義。標準版 Linux LTS 核心可透過開機參數 `psi=1` 啟用計量。P10 的板級核心可使用 `vmstat` 與 `iostat` 診斷。[Linux 核心 PSI 文件](https://docs.kernel.org/accounting/psi.html)

想知道哪個網路介面出現錯誤或丟棄封包，可問 Agent「檢查網卡錯誤和封包丟棄」，或執行 `agenticos-monitor net-counters`。加上 `--json` 可取得每個介面的累計收發位元組、封包、錯誤與丟棄數量，計數來源是 `/proc/net/dev`。[Linux 介面統計說明](https://docs.kernel.org/networking/statistics.html)

磁碟還有容量卻無法建立檔案時，可問 Agent「檢查可用索引節點」。工具 `filesystem_inodes` 對應 Linux 終端機的 `df -Pi`，它會列出各掛載點的 inode 總數、已用和可用數量。

要確認 Wi-Fi 或有線網路使用哪個閘道，可問 Agent「IPv4 的預設閘道是什麼？」。`ip_route` 可從所有路由表篩出預設閘道，也可列出其他目的地。`ip_rule` 可查路由規則的優先順序，`ip_neigh` 可查核心已記錄的 IPv4 ARP 或 IPv6 鄰居。三項工具均可選 IPv4 或 IPv6。

Agent 在服務內直接執行 `head`、`tail` 與 `sha256sum`，保留原始換行和 UTF-8 位元組。工具庫另依裝置上的執行檔提供 `curl`、`ip`、`ss`、`grep`、`wc`、`sort` 和 `uniq`。Agent 的 `curl` 使用 HTTPS GET 讀取公開端點，每次最多 32 KiB。文字工具讀取傳入的文字，可接續處理前一個工具的輸出。Agent 內建的 `cut` 能以定位字元分隔資料，傳入欄位 `2,4-` 即可取出第二欄與第四欄以後的資料。各列長度不同時只輸出該列實際存在的欄位，並保留選中的空欄位。Linux 有提供核心模組資訊時，可查詢「已載入的核心模組」，由 `lsmod` 列出模組名稱、大小和使用次數。`get_weather` 透過 Open-Meteo 查找城市並取得當地時間的氣溫、風速、濕度和七日預報。[Open-Meteo 預報資料說明](https://open-meteo.com/en/docs)

按 **F9**，輸入 `help` 可查看目前開機核心提供的指令。主控台在客體內直接執行；使用 Agent 時，同一份工具表會註冊成 Responses 的 `system` 命名空間。每次工具呼叫都有獨立序號，核心回傳實際輸出或錯誤，再交給模型。Agent 可這樣使用：「請查看 CPU 和可用記憶體，把結果寫到 /report，再打開給我看。」

| 類別 | 指令 | 取得的資料或操作 |
| --- | --- | --- |
| 核心與 CPU | `help`、`uname`、`cpuinfo`、`uptime`、`ps` | 核心架構、CPU 識別、上線處理器數、單調運作時間、核心工作狀態與執行次數 |
| RAM | `free`、`memtest` | 4 KiB 實體頁的總量、配置量與可用量。測試會配置兩頁、寫入、核對並釋放 |
| 磁碟 | `lsblk`、`df` | NVMe 磁區大小與數量、掛載狀態、檔案資料量及剩餘目錄項目 |
| 檔案系統 | `ls`、`stat`、`cat`、`mkdir`、`write`、`rm` | 列目錄、查類型與大小、讀寫 UTF-8 文字、建立目錄、刪除檔案或空目錄 |

以下指令可以逐行在主控台執行。含空白的路徑使用雙引號，`write` 將路徑之後的文字作為完整檔案內容。

```text
mkdir /notes
write /notes/開機紀錄 第一次開機成功
cat /notes/開機紀錄
ls /notes
```

**CPU 與 RAM。** 兩種架構都透過 HAL 取得 CPU 識別與單調時鐘。第一版啟用一個 CPU，以合作式排程輪流處理輸入、服務通訊與繪圖；`ps` 顯示每項工作的實測執行時間（毫秒）。記憶體配置器依 UEFI 可用區段建立位元圖，能配置連續實體頁、回收已配置區塊，並拒絕釋放非起點或重複釋放的指標。`free` 顯示核心可管理的實體頁數。

**磁碟與資料格式。** 兩端使用同一套原生 NVMe 驅動。X64 透過 PCI 組態埠探索控制器，ARM64 透過 PCI ECAM。核心建立管理與 I/O 佇列、識別 512 位元組邏輯磁區的 namespace 1，支援讀、寫與 flush。此版驗證的組態是單一 NVMe 控制器、直接連至 PCI 根匯流排，另有獨立 UEFI 開機碟。[NVMe 規格](https://nvmexpress.org/wp-content/uploads/NVM-Express-1_4c-2021.06.28-Ratified.pdf) · [QEMU virt 板級說明](https://www.qemu.org/docs/master/system/arm/virt.html)

**AgenticFS v1。** 啟動器首次建立 2 MiB 稀疏卷 `~/.local/share/agenticos/system-volume.img`，兩種架構開啟同一個工作區時沿用同一顆卷。v1 容納 64 個檔案或目錄項目，單檔上限 4 KiB，絕對路徑上限 95 個 UTF-8 位元組。每個項目有兩組索引及資料區。寫入依序提交資料、flush、含世代號及 CRC 的索引、再 flush。冷掛載驗證索引和資料，選擇最新的完整世代。非空目錄的刪除會回傳錯誤。

## 核心與服務的分工

```mermaid
flowchart TB
    FW[UEFI 韌體] --> Boot[AgenticOS 載入與記憶體移交]
    Boot --> Kernel[共用 C11 核心、實體頁配置、圖形桌面與 Apps]
    Kernel --> HAL[硬體抽象層]
    HAL --> X[X64 平台驅動]
    HAL --> A[ARM64 平台驅動]
    Kernel <-->|有長度邊界的 UART 訊框| Host[本機 Rust 服務]
    Host --> Agent[工具註冊、執行紀錄與 Agent 回合]
    Agent --> API[OpenAI Responses API]
    Host --> Voice[原生語音辨識]
    Host --> Store[單一工作區與 App 狀態]
```

- **核心。** UEFI 提供初始 framebuffer 與記憶體地圖。核心呼叫 `ExitBootServices` 後，使用自己的堆疊、例外向量、頁面配置器、畫面緩衝區及輸入迴圈。共用程式透過 `kernel/hal.h` 使用平台服務。X64 入口使用 NASM，ARM64 入口使用 AArch64 組合語言。ARM 的裝置探索可讀取 FDT，板級預設值對應 QEMU virt。
- **驅動。** X64 將 PS/2 scan code、ARM64 將 VirtIO input 事件轉成同一套實體鍵與滑鼠事件。兩端 UART 共用同一種訊框。VirtIO 事件結構節錄自 Linux v6.12 UAPI，授權條款隨映像提供，其餘平台程式以 AgenticOS 核心介面實作。[Linux i8042](https://github.com/torvalds/linux/blob/v6.12/drivers/input/serio/i8042-io.h) · [Linux VirtIO input](https://github.com/torvalds/linux/blob/v6.12/include/uapi/linux/virtio_input.h)
- **Agent。** 參考 NR-Intern 的工具註冊、結果先保存及完成驗證。模型可呼叫已註冊的桌面與客體核心工具。每次工具執行記錄 run、對話、call ID、名稱、參數及結果。重複的 call ID 可重用已完成結果。桌面、套件與工具共用同一個工作區。參考來源是 NR-Intern 的工具註冊、執行迴圈及持久化模組。
- **授權與傳輸。** 對照 LoadBalanceProvider 的帳號授權、權杖輪替與 Responses 路由。AgenticOS 使用自己的動態註冊身分，透過 PKCE 和 loopback 回呼完成授權，驗證 state、OIDC 簽章、issuer、audience 及 nonce，依已授與的 scope 使用方案。單一服務循序輪替權杖。Responses 請求使用 `store:false`、`stream:true`，工具結果接續後，收到 `response.completed` 才保存成功回合。[官方註冊流程](https://developers.openai.com/siwc/token-sharing-open-source/sign-in)
- **主機資料。** `~/.local/share/agenticos/desktop.json` 保存對話、設定、App、工具觀察與資料。`identity.json` 保存該裝置的授權。服務以使用者專屬檔案權限和原子置換寫入，並以鎖避免兩個實例同時修改。VM 與服務之間透過專用 socketpair 連接。升級時沿用原有目錄、JSON 欄位與資料卷，直接執行 `./build.sh` 再以 `./run.sh` 開機即可。

## App 與系統套件

| 格式 | 用途 | 安裝與更新 |
| --- | --- | --- |
| `.aosapp` | 共用於 ARM64 與 x64 的宣告式 App，支援欄位、動作、WebView 與 Vulkan 視圖 | 在 Apps 匯入，或由 Agent 設計與安裝。同一個 ID 可匯入較高的 `revision` |
| Alpine `.apk` | 桌面、服務、語音、網路工具、Chrome、WebView 與編譯器 | 由 Alpine 的 `apk` 驗證簽章、解析相依與架構，在本機套件庫安裝、升級與移除 |

Flatpak 與 AppImage 列入後續階段。這裡的 APK 使用 Alpine 套件格式。Android App 需要另外的執行環境。

### 宣告式 App

`.aosapp` 是 UTF-8 JSON。`format: 1` 指檔案結構，正整數 `revision` 則是同一個 App 的發行版號。既有檔案省略版號時視為第 1 版。更新保留安裝狀態與已儲存的欄位資料，有資料的欄位必須沿用原 ID 與型別。卸載後重新安裝也可沿用原資料。範例見 [計數器](apps/counter.aosapp) 與 [記事本](apps/notebook.aosapp)。

| 欄位 | 可用動作 |
| --- | --- |
| `number` | `set`、`add`、`clear` |
| `text` | `set`、`clear` |
| `list` | `append`、`pop`、`clear` |

動作以 `target` 引用欄位。值可以是常數，或以 `$input` 取得使用者輸入。C 桌面負責繪圖與編輯，Rust 執行器驗證套件、套用動作並保存結果。操作以安裝狀態為前提。每個套件可定義最多 12 個欄位與 12 個動作，程式庫可翻頁。同一 ID 與版號重複匯入相同內容會沿用原有項目。內容衝突或降版時會拒絕變更。

### Linux 安裝媒體與套件來源

ARM64 與 x64 各提供一個標準 UEFI 安裝 ISO。安裝精靈會詢問是否安裝 GCC、G++、Rust 與 Cargo，預設略過。開機顯示圖形精靈，選取至少 12 GiB 的空白磁碟，確認後才開始寫入。精靈透過網路取得 Alpine 基底套件。自製套件優先從本機媒體讀取，也可從發行站台的 stable 套件庫下載。P10 使用板型專用的開機與救援流程。

| 架構 | 安裝映像 |
| --- | --- |
| ARM64 | [標準 ISO](https://backup.mars-cloud.com/apps/agenticos/stable/installer/ARM64/standard/AgenticOS-ARM64-standard.iso) |
| x64 | [標準 ISO](https://backup.mars-cloud.com/apps/agenticos/stable/installer/X64/standard/AgenticOS-X64-standard.iso) |

略過開發工具後，開啟「系統設定 → 系統 → 開發工具」，按「安裝」即可補裝。系統管理員也可執行 `agenticos-dev --install`。兩種方式都會從套件媒體或正式站台取得同一份簽章套件。安裝完成後，可以直接請 Agent 用 C、C++ 或 Rust 建立 App。管理員執行 `agenticos-dev` 可進入開發環境，或用 `agenticos-dev rustc --version` 查詢編譯器版本。

自製套件庫位於 `dist/InstallerSource/repository/{aarch64,x86_64}`。QEMU 可將 `dist/InstallerSource` 以唯讀 9p 分享，掛載標籤為 `agenticos-packages`。VirtualBox 可掛載另一片卷標為 `AOSPACKAGES` 的資料光碟，其根目錄須含 `repository/`。安裝 ISO 內建驗證公鑰。

安裝精靈只在 AI 供應商選擇頁顯示「稍後設定」。進入供應商後，可按「上一步」返回。桌面的「系統設定 → 連線 → AI 供應商」可選 OpenAI、Claude 或自訂 HTTPS Responses API，輸入金鑰後再選預設模型。「線上」與「本地」分類共用標題分隔線。本地大型語言模型（LLM）目前顯示「尚未支援」。自訂服務未提供模型清單時可手動輸入模型識別碼。按「儲存」才會套用，右上角的人像圖示與設定中的「系統帳號」均顯示「尚未支援」。

桌面從發行站台取得簽章版本索引，比對目前架構、板型、核心與已安裝的套件。有更新時會顯示系統更新視窗，列出元件與下載量。選「稍後」可延後，確認後才開始下載並驗證簽章。視窗分別顯示下載與安裝進度，完成後由使用者決定重開機時間。[正式版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [下載安裝 ISO](https://github.com/VaderChen/AgenticOS/releases/latest)

標準桌面依賴獨立版本的 `agenticos-fonts`。這個跨架構套件包含 Noto 字型、授權檔及 Fontconfig 設定。從舊版首次升級時，OTA 會一併安裝字型套件。後續只更新桌面時可沿用已安裝的字型。

早期透過 USB 手動部署的 P10，需要先由受信任的安裝媒體啟用桌面 OTA。桌面用 `/etc/agenticos/ota-public.der` 驗證版本索引，apk 用 `/etc/apk/keys/package.rsa.pub` 驗證系統套件。板級更新器使用平板既有的 `/agenticos/release.pub`。具備這些元件及支援 OTA 的桌面後，才能從系統選單確認更新。

開始一次發行前執行 `node scripts/release-version.cjs --stamp`。共用的 `VERSION` 記錄台北時間的 `0.YY.MMDD build HHmm`，兩個架構使用同一分鐘的版號。僅更新已安裝的套件時，可以沿用標準 ISO。版本索引的 `installers[].media_version` 記錄開機媒體的建置版號，透過網路安裝時會取得目前發行的套件。下載目錄與 Git 標籤使用 `0.YY.MMDD-build.HHmm`，桌面 APK 使用 `0.YY.MMDD.HHmm-r0`，獨立元件保留自己的版本。

維護者先準備兩個架構的桌面與元件成品，將 RSA 簽章私鑰以 `package.rsa` 存在 `AGENTICOS_PACKAGE_KEYS` 指定的目錄。發行修改過的元件前，需提高該元件的版本或 `-rN` 修訂號。封裝器會拒絕覆寫內容不同的既有版號。[套件版本表](linux/installer/versions.tsv)

```sh
./scripts/package-installer-repo.sh ARM64
./scripts/package-installer-repo.sh X64
./scripts/package-installer-iso.sh ARM64
./scripts/package-installer-iso.sh X64
```

發行目錄可用 `node scripts/package-ota-release.cjs <核心套件目錄> <板級套件目錄> <輸出目錄> [前版 versions.json]` 產生。前版索引與同目錄的簽章會先通過驗證。站台根目錄的 `stable` 指向校驗完成的版本，`versions.json` 與 `versions.json.sig` 分別指向該版本的索引與簽章。

VirtualBox 用的獨立套件光碟可執行 `./scripts/package-installer-media.sh ARM64` 或 `./scripts/package-installer-media.sh X64` 產生。這片資料光碟只放對應架構的目前發行版本。安裝時將它與開機 ISO 同時掛載為兩部光碟機。

核心版本可用 `agenticos-kernel status` 離線查詢。在由 Alpine 管理開機映像的機器上，系統管理員可執行 `agenticos-kernel check` 核對已設定套件庫的版本，再以 `agenticos-kernel upgrade` 升級目前使用的核心套件。開機選單於下次重新啟動時載入新映像。P10 使用板級開機映像，工具會顯示實際執行的版本及更新方式。

系統管理員可使用 `agenticos-package-update check` 檢查新版。桌面會以確認視窗列出本次更新，確認後以 `agenticos-package-update apply <確認碼>` 對應的流程安裝。每日排程只檢查版本。管理本機媒體的個別套件時，可指定對應的 APK 索引。

```sh
agenticos-source
index="/media/agenticos-packages/repository/$(apk --print-arch)/Packages.adb"
apk -X "$index" add agenticos-toolchain
apk -X "$index" del agenticos-toolchain
```

## 從原始碼建置

建置工具為 Rust 1.90 以上、Cargo、Clang、支援 PE/COFF 的 LLD、NASM 與 FFmpeg。QEMU 及 OVMF/AAVMF 用於開機驗證。FFmpeg 也供語音輸入使用。Linux 主機的套件匯入視窗使用 Zenity，macOS 使用系統檔案選擇器。可透過 `CC`、`LD_LLD` 與 `NASM` 指定工具。

```sh
./build.sh
cargo run --locked --release --bin voice-assets
./run.sh --arch ARM64
```

`./build.sh X64` 或 `./build.sh ARM64` 可個別建置。產物及雜湊寫入 `dist/`。字型、碼表與驅動資料的來源列於 [第三方資料](assets/NOTICE.txt)。本專案建置、測試與執行使用 C、組合語言、Rust 與 shell。

主機建置和封裝預設使用專案內的 `build/host/` 存放 Cargo 套件、Zig 快取與大型暫存。將專案放在外接 SSD 時，這些檔案也會寫入 SSD。可用 `AGENTICOS_BUILD_STORAGE` 指定其他位置。明確自訂的 `CARGO_HOME`、Zig 快取路徑及暫存目錄會優先採用。直接執行 Cargo 或 Zig 前，可先在專案根目錄執行 `. ./scripts/build-env.sh` 使用同一套設定。

啟動器會尋找本機 QEMU 韌體。如系統使用其他安裝位置，可設定 `AGENTICOS_X64_UEFI` 與 `AGENTICOS_X64_VARS`，或 `AGENTICOS_ARM64_UEFI` 與 `AGENTICOS_ARM64_VARS`。錄音使用系統預設輸入，需要指定裝置時可設定 `AGENTICOS_AUDIO_INPUT`。

## 平板的 USB、網路更新與救援

Lenovo Tab P10（TB-X705F）已安裝 Alpine Linux 3.24.4 ARM64。原廠核心與 Alpine 開機環境位於 `boot`，可寫入的根檔案系統位於 eMMC 的 `/cache/agenticos-linux/rootfs`。**清除或格式化 `cache` 會刪除這份 Linux 系統與使用者檔案。** 實機通過重開機與檔案持久化測試，原廠 `recovery` 映像也已讀回比對。

平板顯示中英文開機狀態，前鏡頭朝上時為 1920 × 1200 橫向，可從 Mac 的 USB 主控台登入。Mac 可經已配對的原廠 Fastboot 重裝 Linux 開機映像。平板本身的 Wi-Fi HTTPS 更新曾在原廠 Android 下用普通檔案驗證，Alpine 已啟用 Wi-Fi 驅動與原生桌面。首次設定頁支援選取基地台、輸入密碼與取得 IP，連線狀態顯示在右上角。[平板登入、USB 還原與更新指令](ota/README.md)

## 驗證

```sh
cargo test --workspace --locked --release --all-targets
cargo test --locked --release --test services boot_previous_data_volume -- --ignored
./build/agenticos-smoke
cc -std=c11 -Wall -Wextra -Werror -fno-builtin tests/fs_smoke.c kernel/filesystem.c kernel/runtime.c -o build/fs-smoke
./build/fs-smoke
cc -std=c11 -Wall -Wextra -Werror -fno-builtin tests/memory_smoke.c kernel/memory.c kernel/runtime.c -o build/memory-smoke
./build/memory-smoke
./scripts/speech-smoke.sh
```

相容性測試載入由舊版執行檔產生的測試資料，檢查既有對話、語言、App 安裝狀態與數值、工具紀錄及授權資料，並重新寫入與開啟。Rust 服務測試使用本機 HTTP 模擬 OAuth 與 Responses，涵蓋簽章、權杖輪替、授權撤銷、串流失敗及單一工作區保存。雙平台開機測試使用 QMP 注入鍵鼠，檢查倉頡輸入、語音草稿、App 設計、安裝、計數、卸載與重裝後的資料。模型與麥克風在這組開機測試使用替身。原生語音測試另以中英文語音樣本通過 Vosk 與繁體轉換；macOS 以系統語音產生樣本，Linux 的樣本產生工具為 espeak-ng。

雙平台測試另會在主控台執行系統指令，由 Agent 工具寫入繁中檔案，再切換到另一種架構冷開機讀回。兩種架構也會掛載舊版建立的資料卷，讀回原有繁中檔案。關機測試涵蓋等待 HTTP 標頭、接收部分模型回覆以及等候主機子程序。檔案系統測試可對每個寫入與 flush 步驟注入故障，並驗證損壞資料回復、滿碟與空間回收。

真實供應商測試支援 `./build/agenticos-smoke --live ARM64`（串流對話）、`--live-app X64`（模型設計、安裝與桌面操作計數器）、`--live-system ARM64`（模型查 CPU、RAM、磁碟並寫檔，主控台讀回）。執行前指定 `AGENTICOS_TEST_BASE`、`AGENTICOS_TEST_MODEL` 以及 `AGENTICOS_TEST_KEY_ENV`（既有金鑰的環境變數名稱）。這些測試建立隔離的桌面與資料卷，使用該金鑰所屬的 HTTPS 端點。

## 自製核心原型的工程範圍

第一版已驗證「自有核心開機、雙架構共用桌面、Agent 工具、可操作 App」。完整裸機產品仍需要三組工程工作。

1. **原生裝置與網路。** 擴充實機儲存控制器及板型支援，補上網卡、音訊與 USB HID 驅動，建立 TCP/IP、DNS、可信時間及 TLS。驗收條件是拔掉主機橋接後，客體自己取得網路、完成授權並送出一筆 Responses 請求。
2. **使用者態與持久化。** 在核心之上建立獨立位址空間、行程排程、系統呼叫與憑證服務，擴充檔案容量和權限，再將 Agent、語音與套件管理移入使用者態。驗收需涵蓋斷電恢復與 App 個別故障。
3. **實機交付。** 為選定的 X64 與 ARM64 板型驗證音訊、網路、電源管理、安裝、更新與回復。第一版的宣告式 App 可隨共用桌面移植。原生二進位 App 另需版本化 ABI、行程隔離與權限模型。
