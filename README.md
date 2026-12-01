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

P10 可用實體音量鍵調整喇叭音量。按鍵時會短暫顯示音量條與百分比，點右上喇叭圖示可調整音量或靜音。點右上螢幕圖示，可點選或拖曳亮度條，在 1% 至 100% 之間即時調整背光。點「關閉螢幕」或短按電源鍵即可熄屏，再按電源鍵會恢復熄屏前的亮度。螢幕關閉期間暫停桌面動畫，背景服務繼續運作。

左上系統選單可開啟設定、終端機、計畫與活動監視器。左下 Dock 可用觸控開啟 Apps、Google Chrome、終端機及計畫。右側半透明狀態列以圖示呈現網路、電量、帳號、用量與輸入狀態，時鐘顯示時、分。點圖示可查詢詳細資料。在視窗右上角可最大化、縮小或關閉，縮小的視窗可從畫面底部還原。Apps 頁支援安裝、開啟和卸載套件。

Chrome 與 WebView App 開啟時會顯示經過的分、秒。連上繪圖服務後，視窗會顯示「正在等候第一個畫面」。可以先縮小視窗繼續對話，載入作業會在背景接續。

介面提供繁體中文、英文、日文與韓文。系統使用 SIL Open Font License 的 Noto Sans、Noto Sans TC、Noto Sans JP 與 Noto Sans KR，依語言選擇漢字字形。開發者僅提供舊版雙語 App 標籤時，其他語言會顯示英文。字型來源與校驗值保存在 assets/fonts/noto 目錄。[Google Fonts 字型原始碼](https://github.com/google/fonts/tree/5026800714d07231937d92eb4cceabf06e05d74e/ofl)

封裝唯讀 ext4 映像時會依檔案系統保留的時間精度重建 Fontconfig 快取。以全新使用者啟動 ARM64 映像並列出字型，Chrome 與 WebView 原先分別重建 15 份與 5 份快取，新版兩者都能直接使用映像內的索引。[Fontconfig 的快取時間檢查](https://chromium.googlesource.com/external/fontconfig/+/refs/heads/master/src/fccache.c#819)

| 圖形介面 | 桌面與 App 的運作方式 |
| --- | --- |
| 原生 2D | 原生元件與 TrueType 字形產生畫面。Vulkan 計算著色器執行圖層合成、狀態列透明混色、縮放、旋轉與面板色彩轉換。無相容 GPU 時原生桌面可使用 CPU 合成。 |
| 系統 WebView | WPE WebKit 執行 HTML、CSS 和 JavaScript。系統傳入文件與觸控、鍵盤事件，接收共享記憶體或 DMA-BUF 畫格。具備 DRM 與 EGL 的平台可匯入 GPU 紋理，P10 的隔離客體提供像素畫格，由板上的 Adreno 完成桌面合成。 |
| Vulkan 3D | App 透過系統提交有深度與頂點色彩的三角形。GPU 使用圖形管線、深度緩衝區與離屏渲染目標。開啟「3D 檢視器」後可點畫面左右兩側旋轉模型。 |

共用程式透過標準 Vulkan loader 選取裝置。P10 的板級轉接程式從唯讀原廠分割區取得 Adreno 驅動與韌體。平板的 Linux 3.18 缺少 WebKit 程序沙箱使用的命名空間，因此 WebView 可在本機執行無網路介面的唯讀 Linux 客體。一般 Linux 平台可直接使用原生 WPE。Web App 可載入套件自身的文件和程式，瀏覽器程序使用獨立身分與暫存工作階段。[WPE 平台架構](https://wpewebkit.org/about/architecture.html)

在 TB-X705F 的最新 eMMC 開機驗收中，從 Apps 點開 WebView 計算機到可操作用了 375 秒，四次觸控輸入 `7 + 8 =` 到面板顯示 `15` 共 41 秒。前兩次相同驗收的啟動時間為 371、384 秒，觸控計算分別為 45、46 秒。這台平板由 CPU 執行相容客體內的網頁繪製，Adreno 506 負責桌面合成與原生 Vulkan 3D。計算機 870 × 466 畫格的傳輸量從 1,621,680 降到 51,296 位元組，解碼後與原畫格逐像素相同。

桌面合成器在首幀之後比對像素與圖層，只提交受影響的面板區域，含半透明圖層的模糊邊界。Rust 服務初始化期間即可開啟桌面，WebView 在首幀顯示後預熱。P10 開關時鐘視窗，修改前後各取 24 次畫面提交，中位數由 147 降為 40.5 毫秒。從 Linux 核心啟動到桌面首幀，原版量到 3.120 秒，新版五次 eMMC 重開機為 2.920 至 3.154 秒，中位數 2.953 秒。加入視窗載入狀態後最近一次量到 2.970 秒。

Google Chrome 來自 Google 簽章套件。具備所需桌面元件及程序命名空間的 Linux 主機可直接執行，P10 使用獨立的本機 Linux 客體。瀏覽器以獨立帳號保存設定，工具列提供返回、重新整理、網址列與觸控鍵盤。客體在專屬 D-Bus 工作階段啟動 Chrome，純虛擬顯示器使用軟體繪製。畫面透過私有通道傳送 Hextile 分塊或原始像素。一次 ARM64 發行映像的驗收，從連上顯示服務、開啟版本頁到讀取測試網頁，共收到 1,096 個 Hextile 矩形。整段的像素資料為 1,395,934 位元組，對應 15,921,092 位元組的原始像素。[Google Chrome 軟體庫金鑰](https://www.google.com/linuxrepositories/) · [RFB 畫面編碼規格](https://www.rfc-editor.org/rfc/rfc6143#section-7.7.4)

在缺少 KVM 和 PID 命名空間的舊 Linux 主機上，Chrome 客體使用單執行緒 TCG，依已執行的指令數推進客體計時。這讓瀏覽器的子程序能在預設期限內啟動。具備 KVM 的主機優先使用硬體虛擬化。客體透過 DHCP 使用 QEMU 的 DNS 轉送，也會取得主機網路設定中的備援 IPv4 DNS。[QEMU 指令計時](https://www.qemu.org/docs/master/devel/tcg-icount.html)

按 Chrome 視窗右上角的關閉鈕後，桌面可繼續操作。顯示服務會等 Chrome 保存設定並退出，再由客體同步設定磁碟。可在 Chrome 的 Linux 建置環境執行 `sh tests/browser_session_smoke.sh`，驗證顯示連線中斷時的關閉順序。

P10 實測先還原前一輪的測試分頁，再點關閉。客體約 33 秒後退出，從平板設定磁碟唯讀查得 Chrome 寫入的結束狀態為 `Normal`。X64、ARM64 發行映像各自以全新設定檔測得相同結果。另在 ARM64 開啟兩個 Chrome 視窗並中斷顯示通道，瀏覽器寫入 `SessionEnded`。

TB-X705F 在第一個 DNS 無回應的 Wi-Fi 上完成了觸控測試。正式套件從 eMMC 重新開機後，第 246 秒擷取到 Chrome 工具列。這次僅輸入網域時遇到 HTTPS 升級警告，從網址列重新輸入 `https://example.com/` 後，第 568 秒擷取到網頁內文。另兩次直接輸入完整 HTTPS 網址，分別在第 405、502 秒擷取到內文。點開 Chrome 網站資訊後，實機顯示「Connection is secure」。X64、ARM64 發行映像另在 QEMU 以全新設定磁碟開啟 Chrome 版本頁及同一個 HTTPS 網址。

終端機提供互動式 PTY、捲動、實體與觸控鍵盤，使用一般 Linux 帳號。可用 `ip`、`ss`、`ping`、`traceroute`、`dig`、`host`、`nslookup` 診斷網路，使用 `curl`、`wget` 存取網站，或以 OpenSSH 的 `ssh`、`scp`、`sftp` 連接自己的主機與傳送檔案。`ssh-keygen` 可建立登入金鑰。主控台及 Agent 可用 `metrics` 取得本機感測資料，用 `netinfo` 取得介面位址。

### 活動監視器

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
./scripts/package-linux-desktop.sh ARM64 --development
```

將參數換成 `X64` 即可建置相同功能的 X64 版本。完整開發套件位於 `dist/AgenticOS-Development-<架構>.tar.gz`。解壓縮後，以系統權限執行 `./install-desktop`，在已安裝本專案 Linux 的 P10 則執行 `./install-desktop TB-X705F`。具備 WPE WebKit 2.54、EGL、GLES、libepoxy 和使用者命名空間的系統優先使用原生引擎。相容客體隨完整套件提供，可離線啟動。程式、字型與 SDK 安裝於系統目錄，大型工具鏈及虛擬客體放在 `/var/lib/agenticos-dev`。啟動入口為 `/opt/agenticos/agenticos --linux-desktop`，工作目錄為 `/opt/agenticos`。

含 Google Chrome、WebView 及網路 CLI 的標準安裝包為 `dist/AgenticOS-Linux-<架構>.tar.gz`。既有系統也可分別執行 `/opt/agenticos/install-toolchain` 或 `/opt/agenticos/install-webview` 並附上套件路徑。一般 Linux 可在已配置 wpa_supplicant、wpa_cli 與 udhcpc 的專用無線介面執行 `/opt/agenticos/agenticos-wifi <介面名稱>`。P10 在開機時自動啟動此服務。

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
2. **連結帳號。** Linux 桌面可從狀態列的帳號圖示登入。在 UEFI 桌面按 F4，或切到桌面模式後選擇登入。已設定裝置 API 的安裝版本會沿用現有的模型。使用 ChatGPT 登入時，依照主機瀏覽器指示授權。 [官方登入與適用範圍](https://developers.openai.com/siwc/quickstart) · [官方 Responses 合約](https://developers.openai.com/siwc/token-sharing-open-source/models-and-inference)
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
| F4 / F5 / F7 / F8 | 帳號登入或登出／新增對話／系統資訊／切換 Apps 頁 |
| F9 | 切換主控台，Enter 執行指令，Page Up、Page Down 捲動輸出 |
| Page Up / Page Down | 捲動對話、App 欄位，或在程式庫中翻頁 |
| 程式庫中的 ↑、↓、Enter、Delete | 選取、安裝或開啟、卸載 |
| App 中的 Esc | 回到程式庫 |

介面字串集中在 `kernel/strings.tsv`。介面語言與辨識語言分開保存。字型包含 Unicode 基本多文種平面，第一版支援英文與繁體中文。

## 主控台與系統工具庫

Agent 根據目前與近期提問選出相關工具。需要其他能力時，可以呼叫 `find_tools` 搜尋完整目錄，取得名稱與參數，搜尋結果會保留到該次任務結束。例如「列出網路介面」、「找出這段文字含錯誤的行」或「請問新竹天氣如何」都能直接透過對話操作。

工具庫依裝置上實際存在的執行檔提供 `curl`、`ip`、`ss`、`grep`、`head`、`tail`、`wc`、`sort`、`uniq` 與 `sha256sum`。Agent 的 `curl` 使用 HTTPS GET 讀取公開端點，每次最多 32 KiB。文字工具讀取傳入的文字，可接續處理前一個工具的輸出。`get_weather` 透過 Open-Meteo 查找城市並取得當地時間的氣溫、風速、濕度和七日預報。[Open-Meteo 預報資料說明](https://open-meteo.com/en/docs)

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

## App 格式 v1

`.aosapp` 是 UTF-8 JSON。每個套件含固定 ID、版本、雙語名稱、欄位與動作。範例見 [計數器](apps/counter.aosapp) 與 [記事本](apps/notebook.aosapp)。

| 欄位 | 可用動作 |
| --- | --- |
| `number` | `set`、`add`、`clear` |
| `text` | `set`、`clear` |
| `list` | `append`、`pop`、`clear` |

動作以 `target` 引用欄位。值可以是常數，或以 `$input` 取得使用者輸入。C 桌面負責繪圖與編輯，Rust 執行器驗證套件、套用動作並保存結果。操作以安裝狀態為前提。每個套件可定義最多 12 個欄位與 12 個動作，程式庫可翻頁。不同內容使用相同 ID 時會顯示錯誤，避免覆寫既有 App。

## 從原始碼建置

建置工具為 Rust 1.90 以上、Cargo、Clang、支援 PE/COFF 的 LLD、NASM 與 FFmpeg。QEMU 及 OVMF/AAVMF 用於開機驗證。FFmpeg 也供語音輸入使用。Linux 主機的套件匯入視窗使用 Zenity，macOS 使用系統檔案選擇器。可透過 `CC`、`LD_LLD` 與 `NASM` 指定工具。

```sh
./build.sh
cargo run --locked --release --bin voice-assets
./run.sh --arch ARM64
```

`./build.sh X64` 或 `./build.sh ARM64` 可個別建置。產物及雜湊寫入 `dist/`。字型、碼表與驅動資料的來源列於 [第三方資料](assets/NOTICE.txt)。本專案建置、測試與執行使用 C、組合語言、Rust 與 shell。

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
