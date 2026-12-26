# AgenticOS 技術手冊

[返回專案首頁](README.md)

AgenticOS 在 X64 與 ARM64 Linux 上啟動單一工作區的 Agent 桌面。Rust 服務負責對話、Responses API 和 App 管理，原生 C 桌面接收觸控、滑鼠與鍵盤。P10 由內部 eMMC 啟動，板上的 Rust 服務透過 Wi-Fi 連線。USB 可供維護及救援。

P10 實機驗收時，Mac 已偵測到平板的 USB 資料裝置移除。平板在這段期間以 `wlan0` 為預設路由，透過 llmproxy 收到 `P10-WIFI-OK`。之後平板自動重新開啟 USB，Mac 也重新登入了維護主控台。

## Linux 核心版本

x64 與 ARM64 優先採用可通過相容性測試的新版核心。兩種架構共用發行策略。安裝與 OTA 從已驗章的套件庫取得核心，ISO 開機使用媒體內配對的核心、initramfs 與模組。更新核心前須驗證 UEFI 開機、儲存、網路、圖形輸出及用到的外部驅動。ISO、已安裝系統與隔離客體的版本可分別查看。

目前兩種架構的標準 ISO 均由 `6.18.66-0-lts` 開機，OTA 核心套件為 `6.18.66-r0`。Chrome 與 WebView 封裝會重新向 Alpine 穩定套件庫取得客體核心及配對模組。P10 實體開機使用板級映像，升級需另驗證面板、觸控、Wi-Fi、eMMC 與 USB 救援。[Linux 維護版本](https://www.kernel.org/category/releases.html) · [Alpine 安裝媒體](https://www.alpinelinux.org/downloads/) · [P10 板級驗證](ota/README.md#原生-webview-核心組態)

標準 ISO 可用 `scripts/refresh-installer-kernel.sh` 取得 Alpine 穩定套件庫的新版核心。工具以 Alpine `update-kernel` 一起重建 initramfs、簽章模組映像及 ARM64 裝置樹，再搭配原 ISO 的圖形安裝精靈、開機選單和離線套件庫封裝。指定新的核心套件目錄時會向套件庫解析版本，已建置的目錄可供同架構後續封裝重用。[Alpine 開機媒體配方](https://github.com/alpinelinux/aports/blob/3.24-stable/scripts/mkimg.base.sh)

```sh
./scripts/refresh-installer-kernel.sh ARM64 dist/AgenticOS-ARM64-standard.iso \
  build/host/installer/arm64-boot dist/AgenticOS-ARM64-standard-kernel-refresh.iso
```

ARM64 與 x64 的 `6.18.66-0-lts` 測試 ISO 已在 QEMU 從 UEFI 開到圖形安裝精靈。ARM64 使用 HVF 與虛擬光碟，x64 從虛擬 USB 儲存裝置開機。兩版的模組映像均通過驗章並掛載，VirtIO 網卡取得 DHCP 租約，精靈辨識出空白 NVMe 磁碟。ARM64 映像比原版增加 64 KiB，x64 增加 1 MiB。

### 在桌面開啟網頁

在 Chrome 用滑鼠中鍵點選一般連結，可保留目前頁面並在背景開新分頁。左鍵拖曳期間不傳送中鍵，滾輪捲動維持原有操作。

在已解鎖的 Linux 桌面執行 `agenticos --browser-open https://www.rust-lang.org/`。若網址包含查詢參數，可透過 `agenticos --browser-open --stdin` 從標準輸入讀取單一網址。僅接受 HTTP 或 HTTPS，網址正規化前後皆不得超過 4095 位元組，且不得包含帳密。

本機 Agent 和 MCP 可呼叫 `desktop_browser_open`，參數為 `{"url":"https://www.rust-lang.org/"}`。工具以桌面帳號送出請求。回傳 `{"accepted":true}` 表示桌面已收下網址，網路連線與網頁載入仍由 Chrome 處理。若未收到確認，先查看桌面，避免重複開分頁。

執行 `agenticos --browser-status` 查看工作階段，附加 `--json` 或呼叫無參數的 MCP 工具 `desktop_browser_status` 可取得相同資料。查詢不會啟動瀏覽器，也不會讀取網址、頁面標題或帳號。

開啟網址後，可執行 `agenticos --browser-status --wait --json` 或呼叫無參數 MCP 工具 `desktop_browser_wait`。只在同一應用處於 `starting` 時等待首張畫面，約五秒後回報最後狀態。已關閉、失敗或切換應用時直接回傳當前應用與狀態。桌面鎖定會結束查詢並回報錯誤。請同時檢查 `app` 和 `state`，收到畫面仍無法確認個別網站已載入，請勿因等待超時自動重送網址。

| 欄位 | 意義 |
| --- | --- |
| `app` | Chrome、Netflix 或 Spotify。工作階段關閉時為 `null`。 |
| `state` | `closed` 已關閉、`starting` 啟動中、`streaming` 已收到畫面、`closing` 關閉中、`failed` 連線失敗。 |
| `url_channel` | 目前的 Chrome 工作階段是否有開啟網址的通道。關閉狀態仍可透過開啟網址啟動 Chrome。 |
| `width`、`height` | 桌面收到的畫面寬高，以像素為單位。未收到畫面時為 `null`。 |

瀏覽器工具列也可能構成第一張畫面。判斷網站是否成功載入時，還要核對網頁回應和內容。

### WebView 與 Chrome 三平台實測

測試用本機頁面核對首次可操作畫格，送出點擊後核對畫面變色。原生測試將套件內的 Debian 根檔案系統放進 Bubblewrap 沙箱，保留瀏覽器的內容沙箱。x64 使用 Local_NVidia 實機的 `6.18.66-0-lts`，ARM64 使用 HVF 虛擬機內的同版核心，兩者都直接啟動原生瀏覽器程序。P10 使用 eMMC 上的 3.18.120 板級核心及目前部署的 TCG 相容模式。

| 環境 | WebView 可操作首幀／點擊更新 | Chrome 開頁完成／點擊更新 |
| --- | ---: | ---: |
| x64 實機，原生沙箱 | 273 毫秒／26 毫秒 | 654 毫秒／16 毫秒 |
| x64 實機，正式啟動器使用 KVM | 1,014 毫秒／23 毫秒 | 1,506 毫秒／16 毫秒 |
| ARM64 HVF，原生沙箱 | 1,890 毫秒／62 毫秒 | 3,246 毫秒／48 毫秒 |
| P10 實機，TCG 相容模式 | 111.815 秒／6.536 秒 | 256.164 秒／1.403 秒 |

x64 為三次執行的中位數，使用同一批套件內的 WPE WebKit `2.54.3` 與 Chrome `158.0.8127.88` 比較原生和 KVM。在同一台 x64 實機，另用 Google 簽章套件庫的 Chrome `158.0.8127.107` 驗證原生啟動，開頁與點擊更新中位數分別為 657 和 17 毫秒。ARM64 為 `158.0.8127.107` 候選包的一次測量。P10 為目前安裝版本的一次測量。

這組數字涵蓋本機頁面與畫面更新，測試沙箱未掛入 GPU。P10 實機缺少 user、PID、IPC 與 UTS 命名空間，新版核心需先完成板級移植。[P10 板級驗證](ota/README.md#原生-webview-核心組態)

標準套件的 WebView 啟動器可用 FUSE 唯讀掛載既有的 `web.ext4`，在 Bubblewrap 與 WebKit 內容沙箱內執行。桌面啟動時會嘗試載入 FUSE 核心模組。具備使用權限時，沙箱可存取 DRM render 節點。原生沙箱建立失敗時會切回 KVM 或 TCG，維持舊核心的相容性。x64 和 ARM64 的 6.18.66 測試映像均已通過正式啟動器的開頁、點擊及結束後回收。ARM64 HVF 兩輪的可操作首幀為 3.20 至 3.46 秒，點擊至更新為 66 至 76 毫秒。x64 以 TCG 虛擬機檢查功能，實體主機的效能與 GPU 路徑仍待驗證。

Chrome 原生啟動沿用唯讀應用程式映像，保留 Chromium 的內容沙箱，並以 slirp4netns 提供獨立的網路命名空間。首次原生啟動時，會將狀態正常的舊 `profile.ext4` 複製到私有設定目錄，保留舊映像。之後原生 Chrome 直接使用目錄，QEMU 客體則透過 virtio-9p 使用同一份資料。啟動器持有排他鎖到工作階段結束，並在換模式前清除前次暫留的 Chromium 工作階段連結。缺少原生能力且尚未移轉的 P10 仍沿用 ext4 設定磁碟。[QEMU 共用檔案系統](https://www.qemu.org/docs/master/system/invocation.html) · [slirp4netns](https://github.com/rootless-containers/slirp4netns)

ARM64 用實際 Chrome 在原生與 6.18.66 客體間交替開啟同一份測試設定檔，兩邊所寫的 Cookie 與網站本機儲存都保留下來。以正式客體啟動腳本新增的書籤，切回原生後也能讀到，Cookie 資料庫通過 SQLite `integrity_check`。x64 與 ARM64 的 6.18.66 測試映像已使用正式原生啟動器連到本機 HTTP 服務、繪製頁面與回應點擊。x64 使用 TCG 模擬 CPU，實機效能與 GPU 加速仍待驗證。[SQLite WAL](https://www.sqlite.org/wal.html)

有未存文件的 WebView 編輯器在讀寫期間會保留關閉要求，完成後由編輯器確認是否存檔。若送出確認要求滿 3 秒仍無回覆，再按一次視窗關閉鍵可開啟原生對話框。預設選擇「取消」，按 Esc 回到編輯器，「重試」會重新詢問編輯器。「強制結束」會遺失未存的變更，文件讀寫期間無法使用這項操作。

桌面關閉 WebView 通道後，以非阻塞方式回收啟動器。每個程序有各自的 750 毫秒清理時間，逾時才終止該程序群組。最多同時追蹤 8 個待回收程序，額滿時暫停啟動新客體，釋出位置後可重開。熄屏時的事件等待也會依最近的清理期限縮短。

WebView 從唯讀映像啟動、Chrome 已有共用設定檔時，直接建立正式沙箱，由同一啟動器檢查映像與主機能力。WebView 的診斷指令與 Chrome 首次移轉仍會探測。等待 FUSE 與 Chrome 網路就緒時會立即檢查，接著在約 10、25、50 毫秒再檢查，之後每 50 毫秒檢查一次。沙箱尚未建立時仍可切回相容客體。

以 Linux 6.18.66 在 ARM64 HVF 交錯啟動舊版和新版各五次，排除前兩次暖機後，WebView 可操作首幀中位數從 1,812 到 1,831 毫秒，點擊更新均為 72 毫秒。Chrome 測試頁開啟中位數從 2,889 到 2,798 毫秒，點擊更新從 18 到 29 毫秒。兩個版本的逐次耗時範圍互有重疊，整體加速幅度仍待更多樣本確認。x64 在 TCG 虛擬機通過兩版的原生沙箱、開頁、點擊與關閉回收測試。兩種架構的新版 Chrome 另經 slirp4netns 開啟測試系統的本機 HTTP 頁面並完成點擊。P10 驗證了相容啟動與設定檔路徑，實機未重測。

Chrome 接收端只在已收齊的 RFB 區塊改變畫素時通知桌面，並持續要求下一批更新。在 ARM64 與 x64 的 Linux socketpair 測試中，連續送出 120 張相同的 960 × 520 畫格，重繪通知由 120 次降至零。接收這批重複畫格的中位數由 21 毫秒增至約 30 毫秒，平均每張增加約 0.08 毫秒。逐張變更畫素的測試維持每張一次通知。分段測試也核對了 RRE、Hextile 和 CopyRect 的重複區塊，以及資料通道等待期間的重繪行為。

Chrome 預設開啟 Google。首次啟動會為新設定檔和仍沿用英文預設值的設定檔填入 17 個語言項目，保留自訂清單。之後可在 `chrome://settings/languages` 調整。Linux 工作階段在 `/dev/shm` 可寫且可用容量至少 128 MiB 時使用共用記憶體，容量不足時改用暫存檔。

Chrome 縮小視窗後，接收端立即釋放超過新畫布容量的解碼暫存區，避免整幀交換後沿用過大的容量紀錄。ARM64 與 x64 的 Linux 測試依序送入 192 × 96、96 × 96、192 × 96 三種尺寸的畫面，每次更新兩幀並逐列核對。單色背景擦除測試中，原先會刷新 48 個畫素的一列縮至 1 個畫素，跨 14 列的窄線則從每列 48 個縮至 8 個。

Local_NVidia 的獨立 Chrome 設定檔測試以 `agenticos-browser` 帳號執行，確認滾輪、右鍵選單、拖曳選字、四語剪貼簿及頁面縮放重排。這次 Chrome 與 Xvnc 開啟 AMD 的 `renderD128`，核心的 `drm-engine-gfx` 記錄到 Chrome 繪圖時間。桌面 Vulkan 合成與 DRM/KMS 輸出使用 RTX 4060 Ti。瀏覽器與桌面之間仍經過 RFB，不能據此推斷整條路徑都留在 GPU 上。

Chrome 在同一批更新中略過未變動的矩形。分段接收的合併等待從 48 降到 16 毫秒，後續中途通知至少相隔 100 毫秒。Linux ARM64 離線測試五輪，從開始到第一次、第二次通知的中位數分別從 50、304 毫秒降至 17、120 毫秒。這項測試量測接收端通知延遲，無法推算實機 FPS。

另以啟動、捲動和分區更新的錄製資料回放，118 批畫面逐批雜湊一致。九輪測試每輪回放 15 次，捲動資料每次回放的接收執行緒 CPU 時間中位數從 6.04 增至 6.19 毫秒，未觀察到捲動加速。

Chrome 候選封裝使用 Debian 13 的 TigerVNC 1.15。Xvnc 可透過 DRI3 將 DRM render node 交給 Chromium。每個工作階段向 Xvnc 要求裝置描述符並核對實際節點，確認後才讓 Chrome 依自身的相容性設定選擇 GPU。節點無法交接時，依序試用其他可讀寫裝置，最後回退到軟體繪製。無 render node 的客體直接從軟體模式啟動。[TigerVNC 發行說明](https://github.com/TigerVNC/tigervnc/releases/tag/v1.14.0) · [Xvnc 的 DRI3 選項](https://tigervnc.org/doc/Xvnc.html)

在 Local_NVidia 的 `6.18.66-0-lts` 上，以 Bubblewrap 啟動候選 Chrome `158.0.8127.107`。分別驗證了 AMD Radeon 與 GeForce RTX 4060 Ti 的 WebGL 繪圖。只掛入 NVIDIA 節點時，瀏覽器回報的渲染器是 `ANGLE (Mesa, NV196, OpenGL 4.3)`。測試頁從點擊到畫面更新的單次結果為 AMD 15 毫秒、Nouveau 28 毫秒、軟體模式 16 毫秒。兩種 GPU 工作階段均出現 GLX 更新率查詢警告，仍可開頁與點擊。[Nouveau 晶片代號](https://nouveau.freedesktop.org/CodeNames.html#nv190-family-ada-lovelace)

x64、ARM64 與 P10 相容客體也均開出本機測試頁。這次建置的 x64 與 ARM64 ext4 映像分別比前版測試映像少 11 與 18 MiB。

Linux 7.3.7 保留在內部測試。Alpine Edge 的 `7.3.7-1-virt` 已在 x64 與 ARM64 QEMU 客體驗證 WebView 點擊與 Chrome 網頁繪製。兩種架構的 `7.3.7-1-lts` 標準 ISO 均在 QEMU 驗證 UEFI、圖形安裝精靈、模組映像驗章與掛載、NVMe 和 DHCP。實體主機的原生驅動相容性仍待驗證。[Linux 發行狀態](https://www.kernel.org/) · [Alpine Edge 核心套件](https://pkgs.alpinelinux.org/package/edge/main/aarch64/linux-lts)

可設定 `AGENTICOS_INSTALLER_APK_MIRROR`，以本機套件鏡像重建核心。目錄保留 Alpine 套件庫的 `main/<架構>` 及 `community/<架構>` 結構，含官方簽章的 `APKINDEX.tar.gz` 與所需 APK。建置工具使用目標架構的 Alpine 公鑰，並在關閉網路的容器內安裝核心套件。交叉建置仍可用主機原生工具執行壓縮。

### x64 Windows 相容性試驗

以 AgenticOS 的 `6.18.66-0-lts` 核心與 Alpine 3.24.4 啟動 x64 虛擬機，在無網路的 Bubblewrap 工作階段執行 GE-Proton 11-16。Steam Linux Runtime 4 提供 32 位元和 64 位元 glibc，以及上游啟動器使用的 Python。測試帳號以唯讀方式掛入程式，將 Windows 設定及輸出寫到獨立資料夾。32 位元和 64 位元測試程式均寫出成功標記並結束。64 位元 Win32 測試視窗也在私有的 Xvfb 工作階段顯示，收到滑鼠點擊後寫出另一筆標記並結束。[GE-Proton 11-16](https://github.com/GloriousEggroll/proton-ge-custom/releases/tag/GE-Proton11-16) · [Steam Linux Runtime 4 測試套件](https://repo.steampowered.com/steamrt4/images/4.0.20261007.263973/)

這組相容套件的下載量約 871 MiB，解壓後約 2.46 GiB。試驗使用軟體顯示，重跑時均可開啟視窗，但自動點擊的結果仍不穩定。原生桌面整合先擱置，部署仍需接上一般 Windows 視窗的輸入與生命週期，並在實機驗證容器內的 Vulkan 驅動和 DirectX 相容性。[Valve 圖形驅動整合設計](https://github.com/ValveSoftware/steam-runtime/blob/master/doc/possible-designs.md) · [DXVK 驅動需求](https://github.com/doitsujin/dxvk/wiki/Driver-support)

## 從原始碼開始

首次簽出後，先執行 `./scripts/prepare-source-assets.sh`，再依下方步驟建置。準備資源需要 Node.js、C 編譯器、pkg-config、Cairo、FreeType、FFmpeg、curl、shasum 與 patch。腳本會依固定版本和 SHA-256 下載字型、碼表與第三方依賴，並產生提示音、開機動畫和測試映像。

## 開機動畫

macOS、iPadOS、Linux 桌面和 X64、ARM64 UEFI 映像共用 AgenticOS 的雙斜框開機動畫。向量圖稿以 2880 × 1800 重新繪製為 36 幀，每秒 20 幀，長 1.8 秒。播放器依面板的像素尺寸等比例置中，並套用裝置的旋轉設定。Apple App 在等待 Linux 桌面就緒時，用同一個播放器按目前視窗的實體像素顯示動畫。執行資源準備腳本後，可在 `assets/boot/agenticos.gif` 預覽動畫。[動畫產生器](scripts/art/boot-mark.c)

P10 從 eMMC 重新開機實測，Linux 核心啟動後第 1.95 秒顯示動畫，送出全部 36 幀，第 3.94 秒顯示桌面。從面板另擷取了六張不同時刻的畫面，核對圖案、顏色與橫向位置。

更換美術時，更新 `assets/boot/agenticos.gif` 並重新建置目標架構。建置工具透過 FFmpeg 解碼 GIF，將首幀及後續有變化的區域以同色像素段編入執行檔。Linux 安裝包也會將原始 GIF 放在 `/opt/agenticos/agenticos-boot.gif`。

Linux 組譯輸入包含動畫資料的 SHA-256，資料更新時會重新組譯。桌面建置會比對嵌入資料與本次產物，播放器也會檢查動畫大小、畫格範圍、像素段長度和色碼。無效畫格會結束動畫並繼續進入桌面。ARM64 與 x64 已用共用快取驗證資源更新，P10 已從內部儲存開機核對開機動畫及桌面首幀。

## 桌面與應用程式

### 暫存快取的開發規範

系統的 [RAM Disk 暫存快取](docs/ram-cache.md) 僅供可重建的資料及短期交換使用。**OS 有權隨時清除快取內容，應用程式不得假設檔案會持續存在。** 每次開啟都必須處理檔案已消失的情況，必要時重新產生或向來源重新取得。交換雙方應約定接收完成的時點，避免依賴固定路徑或保留期限。

建立者應在使用或交接完成後立即關閉並移除暫存檔，取消、逾時或發生錯誤時也應執行清理。只清理自己建立的項目，不得將使用者原始檔、未儲存的工作或唯一副本放進快取。

Linux 桌面的[UART 串列埠工具](apps/uart/README.md)可連接串列裝置或建立虛擬迴路。Agent 可用 `uart_ports` 列舉裝置，終端機可用 `agenticos --uart session` 收發資料。

桌面 Agent 的對話列「⋯」與滑鼠右鍵會開啟同一份選單。方向鍵可移動，Enter 執行，Esc 關閉。使用者與助理氣泡右下方可複製該則原文，包含 Markdown 標記。工具列的複製按鈕仍複製最近一則完整回覆。

桌面 Agent 頂端的模型選單會依對談或圖片生成模式切換。使用本地對話供應商時，清單取自與 Web 相同的 `--reply-profile`，只列出已安裝的模型。選取模型只改變待送出的設定，送出時會再確認模型仍可用。若需要切換，沿用站台的 `agenticos-local-ai installed --existing` 健康檢查與失敗還原流程，不會自動下載。切換成功後站台上的其他使用者也會使用新啟用的本地對話模型。

圖片模型選單會檢查引擎、模型權重、編碼器及 VAE。明確指定的圖片模型使用草稿中的 `--model`，選「自動」會移除此參數。指令改圖模型只在改圖草稿中列出，選取時會移除不適用的 `--strength`，保留來源、種子與描述。模式選單的「圖片生成」與 Web 共用 `/generate`。有本地對話模型時，可根據目前對話最近六張生成圖的描述選擇參考圖；也可用 `@1` 明確指定上一張。新對話的「文生圖」捷徑維持直接生成。

桌面頂端顯示目前對談模型。思維強度選單只列出供應商提供的選項，預設自動。手動選擇隨當次提問傳遞，不改寫訊息內容或網頁工作階段的設定。若送出前切換模型，已失效的選項會回到自動。生圖與改圖使用獨立的尺寸及重繪參數。

桌面 Agent 的圖片尺寸選單分為「標準」與「高解析」，各有正方形、三種橫向及三種直向比例，標示比例與最長邊像素。改圖另可選「自動」，並可分別勾選保留人臉、保留姿勢。取消保留人臉也會移除草稿中的 `--face-box`。切換尺寸時保留來源路徑、模型、種子、重繪強度和描述。方向鍵會跳過分組標題，Enter 套用，Esc 取消。

Linux 桌面依 framebuffer 尺寸設定畫布。1280 × 720、1280 × 800 與 1920 × 1080 可使用原生像素。超過 1920 × 1200 畫布範圍時會等比例縮放。P10 的 1920 × 1200 面板沿用 960 × 600 觸控介面。VirtualBox 的 USB Tablet 使用絕對座標，支援滑鼠移動、點擊與拖曳。

左上系統選單依序列出「傳統桌面」、「對話模式」、「助理模式」。傳統桌面顯示桌布、檔案、應用程式、垃圾桶圖示和 Dock。對話模式提供語音與臨時對話，助理模式提供對話紀錄、草稿與工具執行紀錄。滑鼠雙擊、觸控點一下圖示，或用 Tab 選取後按 Enter，即可開啟。視窗可在桌布上操作，點桌布空白處的右鍵選單可更換圖片或純色。重開後沿用上次選擇。舊存檔中的桌面模式會對應至助理模式。

縮小的視窗收進桌面右下角的「儲物櫃」。點選圖示展開清單，再選視窗即可還原。清單開啟後可用方向鍵和 Enter 操作，或按 Esc 收合。縮小動畫在啟用「減少動態效果」時略過。

桌面模式也列出登入使用者的 `XDG_DESKTOP_DIR`，預設路徑為 `~/Desktop`。桌面右鍵可開啟或重新整理資料夾，首次明確開啟時才建立尚未存在的目錄。終端機可用 `agenticos --files desktop-directory` 查詢路徑，加 `--create` 可建立。資料夾有變更時，Linux 透過 inotify 通知桌面更新畫面。相容層則在桌面可見時核對目錄時間與 inode，變更後才重新讀取。

「系統設定 → 螢幕 → 主題」和桌面右鍵選單皆可進入主題設定。完整主題一起套用「繪圖配色」及「素材」，也可分別選擇。主題預覽會顯示桌面佈局。繪圖配色控制色彩、窗框、視窗控制按鈕和 Dock 造型。素材會一併切換預設桌布、圖示與桌面佈局。

- **經典操作**使用明亮藍灰色窗框、白底面板與底部 Dock，桌面捷徑和狀態小工具分欄排列。
- **工作效率**使用深石板色、藍色重點線、緊湊的列表及底部工作列。計畫、檔案與活動監視器可從狀態列開啟。
- **美術設計**使用暖白面板、陶土色選取狀態、較大的圓角和置中的視窗標題。桌面將小工具與素材捷徑分列兩側。
- **極客生活**使用暗青底色、亮青角標與窄邊框，右側保留 Dock。寬畫面上方排列狀態與操作卡片。

視窗、卡片和桌面小工具共用主題色票與內緣高光。小工具使用桌面時鐘、連線狀態、電池或音量、計畫狀態與剪貼簿筆數。Agent 輸入欄沿用目前對話草稿。拖曳卡片到另一張卡片即可調整顯示順序。點右上角的 × 移除，可從主題設定重新開啟。排列和顯示狀態隨登入帳號保存。Linux WebView 與 Apple WebView 共用控制項樣式、圖示與鍵盤焦點外觀。

內建 Web 應用使用主題強調色作為按鈕底色時，文字取自 `--aos-on-accent`。Linux WebView 在支援 `contrast-color()` 時由引擎選擇黑字或白字，其餘情況使用 `linux/theme.def` 定義的前景色。沒有注入主題的頁面保留原本的預設配色。合併試算內嵌的子頁也要使用相同的變數。

建置後可執行 `node tests/theme_accent_smoke.cjs <agenticos執行檔> [截圖目錄]`。測試從主程式讀取打包的應用，檢查固定白字的樣式，並以 C 編譯器產生四套實際主題，在 Chromium 和 WebKit 驗證推論報表的「複製比較表」按鈕。預設及停用自動對比色的相容配色，文字與底色的對比度都必須達 4.5∶1。

原生桌面的 Rust 模組 `desktop_policy` 依扣除 Dock 後的可用範圍計算視窗初始位置、最小尺寸和 Widget 網格。網路面板靠右、檔案視窗置中。網格同時供繪製與指標命中判定。各素材有自己的小工具預設順序，經典操作以時鐘開頭、工作效率以計畫開頭、美術設計以最近檔案開頭、極客生活以網路開頭。`agenticos --theme status --json` 的 `order` 顯示使用者覆寫的順序，`effective_order` 顯示套用素材後的完整順序。`agenticos --theme order default` 恢復隨素材排列，保留已隱藏的小工具。

UEFI 核心桌面和 Linux 桌面共用 Rust 訊息派送器。Linux 的核心桌面、視窗與 Widget 在同一個桌面程序透過 `kernel/messages.h` 發布及訂閱狀態變更。模式、視窗、狀態列、主題、Widget 配置和應用程式內容各有獨立的通知類型。每次繪製前由主迴圈派送快照，同一類型的異動位元會合併。訂閱者從元件讀取最新狀態，處理通知時新發布的訊息留給下一輪。視窗開啟、關閉等操作仍由對應元件執行，通知在狀態變更後送出。

加入接收端時，在 `kernel/desktop.c` 的 `deliver_desktop_messages` 訂閱表登記回呼、主題及項目遮罩。派送器只把訂閱與異動的交集傳給回呼。要接收該主題的所有項目，可指定 `UINT64_MAX`。新增狀態來源時，在狀態更新後呼叫 `desktop_message_publish`，傳入主題和有變動的項目位元。在專案根目錄執行 `rustc --edition 2024 --test linux/desktop_policy/lib.rs -o build/desktop-policy-tests && build/desktop-policy-tests`，可驗證派送順序、訂閱篩選、桌面配置與網路取樣。

剪貼簿歷史視窗訂閱項目異動，Widget 訂閱筆數與啟用狀態。釘選、取消釘選或重排既有項目時，只有可見的歷史視窗需要更新。計畫活動開始或結束時，計畫 Widget 與狀態列共用同一筆通知。狀態列優先重畫受影響的圖示，相鄰區段合併。超出繪圖區段容量時改畫整條狀態列。

Wi-Fi 服務以原子更名更新的狀態和訊號檔，由桌面監看目錄通知。狀態列、網路小工具和連線面板共用快照。閒置時每 15 秒補取訊號、顯示網路設定時每 2 秒補取。連線或路由異動優先更新。未提供目錄通知時，連線狀態另以 2 秒間隔檢查。

Dock 設成「依主題」時會隨繪圖風格改變位置。自訂位置與大小會保存。桌面捷徑與小工具共用同一組繪製和觸控範圍。窄視窗或大字體會切換成緊湊桌面。小工具沿用系統狀態列資料，點選即可開啟對應的系統面板。

四款動態桌布分別描繪晨光下的藍色山脊、帶有琥珀反光的靛色摺面、粉彩紙張上的枝葉，以及沿青色電路移動的光點。Linux 軟體繪製、Vulkan 和 Apple Metal 使用同一套圖案和動畫週期。素材也包含應用程式圖示。應用程式庫、快速搜尋、Dock、視窗切換器和儲物櫃依同一個 App ID 取用圖示。未有專屬圖示的 App 會用名稱首字與代號衍生的色彩顯示。自行選定的桌布保留在桌布設定內，選「還原」會顯示目前素材的預設桌布。原生桌面與 WebView 共讀 `linux/theme.def` 和 `linux/theme-presets.def`。[Tech Rifle 桌面配置](https://www.youtube.com/watch?v=QepIVwhin4I) · [Rainmeter 小工具套組](https://docs.rainmeter.net/manual/skins/) · [Windhawk 工作列樣式](https://windhawk.net/mods/windows-11-taskbar-styler) · [DeviantArt 桌面素材社群](https://www.deviantart.com/customizers-world)

新環境使用「經典操作」，預設開啟半透明、陰影與磨砂玻璃。開啟磨砂玻璃會一起開啟半透明，關閉半透明也會關閉磨砂玻璃。半透明作用於狀態列、系統選單、Dock、小工具、視窗標題列與視窗清單。磨砂玻璃由 Vulkan 或 Metal 濾波及混色。陰影使用 GPU 產生的小型圓角遮罩，按半徑快取並重複使用。舊圖形工作程序或無硬體加速時改用軟體計算。

選擇儲存在登入帳號的 `~/.local/state/agenticos/theme`。終端機可用 `agenticos --theme list` 查看代號，`agenticos --theme status --json` 查詢目前組合，`agenticos --theme apply midnight` 套用整組。`agenticos --theme drawing studio` 只調整繪圖配色，`agenticos --theme assets classic` 只調整素材，`agenticos --theme effect glass on` 開啟磨砂玻璃。特效代號為 `translucency`、`shadow`、`glass`，切換主題後仍會保留各自的開關設定。

在「系統設定 → 滑鼠」可調整指標速度及自然捲動，設定會立即套用並保存。預設速度為 100%，範圍為 25% 至 300%，每次調整 25 個百分點。速度適用於相對座標的滑鼠，觸控與 VirtualBox USB Tablet 依裝置回報的絕對座標定位。自然捲動調整本機垂直滾輪方向。[macOS 滑鼠設定](https://support.apple.com/guide/mac-help/mouse-settings-mh29222/mac) · [Linux 輸入事件](https://www.kernel.org/doc/html/latest/input/event-codes.html)

從已解鎖的桌面帳號執行 `agenticos --mouse --json` 可查詢設定，`agenticos --mouse speed 125` 可調整速度，`agenticos --mouse scroll natural` 可開啟自然捲動，`agenticos --mouse reset` 可恢復預設值。Agent 可用唯讀工具 `cli.desktop_mouse_settings` 查詢。

在「系統設定 → 語言與輸入 → 滑鼠鍵」可用實體鍵盤控制指標。也可以從滑鼠設定的鍵盤圖示開啟，或按 Ctrl+Super+F6 切換開關。預設關閉，配置與開關會保存。按住移動指標的按鍵會逐漸加速。拖曳時按放開鍵可完成操作。停用、鎖定、熄屏或移除用於拖曳的鍵盤會取消拖曳。[macOS 滑鼠鍵](https://support.apple.com/guide/mac-help/use-your-keyboard-like-a-mouse-mh27469/mac) · [Windows 滑鼠鍵](https://support.microsoft.com/en-us/accessibility/windows/use-mouse-keys-to-move-the-mouse-pointer)

| 操作 | 數字鍵盤 | 精簡鍵盤 |
| --- | --- | --- |
| 向左上、上、右上移動 | `7`、`8`、`9` | `7`、`8`、`9` |
| 向左、右移動 | `4`、`6` | `U`、`O` |
| 向左下、下、右下移動 | `1`、`2`、`3` | `J`、`K`、`L` |
| 點按、開啟右鍵選單 | `5`、`−` | `I`、`P` |
| 開始拖曳、放開 | `0`、`.` | `M`、`.` |

數字鍵盤的 `+` 可以雙擊。使用精簡鍵盤配置時，先按 Ctrl+Super+F6 暫停滑鼠鍵，再以這些按鍵輸入文字。終端機可用 `agenticos --mouse-keys on`、`off`、`layout keypad` 或 `layout compact` 設定，`--json` 可讀取狀態。Agent 可用唯讀工具 `cli.desktop_mouse_keys` 取得相同資訊。

在「系統設定 → 語言與輸入 → 鍵盤 → 按鍵重複」可選擇裝置預設、自訂或關閉。自訂可設定按下後等待 250 至 2,000 毫秒，再以每秒 5 至 30 次重複。這套計時適用於原生桌面及系統 WebView 的實體鍵盤文字輸入、編輯與方向鍵導覽。桌面鎖定、熄屏、切換焦點或移除鍵盤時會結束正在進行的重複。裝置預設沿用 evdev 的重複事件。Chrome 和遠端連線視窗沿用各自的鍵盤行為。[macOS 按鍵重複設定](https://support.apple.com/en-hk/guide/mac-help/mchl0311bdb4/27/mac/27)

「系統設定 → 語言與輸入 → 鍵盤 → 慢速鍵」可忽略實體鍵盤的短按。預設關閉，接受延遲為 300 毫秒，可從 100 調到 1,000 毫秒。開啟後要按住設定的時間，文字鍵、方向鍵和修飾鍵才會受理。自訂按鍵重複從受理後重新計時，裝置重複事件也只在受理後傳遞。鎖定、熄屏、切換視窗或移除鍵盤時，待受理的輸入會取消。螢幕鍵盤與音量、電源鍵仍可直接操作。瀏覽器和遠端視窗收到已受理的本機實體按鍵。[macOS 慢速鍵](https://support.apple.com/en-sg/guide/mac-help/mchlp2264/26/mac/26) · [Windows 篩選鍵](https://support.microsoft.com/en-gb/accessibility/windows/make-your-mouse-keyboard-and-other-input-devices-easier-to-use)

在終端機執行 `agenticos --slow-keys --json` 可查詢 `enabled` 和 `delay_ms`。用 `on`、`off` 切換，或用 `set 400` 調整延遲。Agent 可查找「慢速鍵」並呼叫唯讀工具 `cli.desktop_slow_keys`，取得同樣的設定。

「系統設定 → 語言與輸入 → 鍵盤 → 防連按」可忽略同一把實體鍵盤快速重按的同一個鍵。從前一次有效按鍵放開起算，預設間隔為 300 毫秒，可設為 100 至 1,000 毫秒。功能預設關閉，設定獨立保存。按住同一鍵產生的自動重複沿用既有設定，其他鍵以及其他鍵盤可照常輸入。與慢速鍵一起啟用時，通過重按間隔的輸入仍須達到慢速鍵的按住時間。[Windows 篩選鍵](https://support.microsoft.com/en-us/windows/experience/backup-recovery/windows-backup-settings-catalog) · [GNOME 防連按](https://help.gnome.org/gnome-help/a11y-bouncekeys.html)

執行 `agenticos --bounce-keys --json` 可查詢狀態。用 `on`、`off` 切換，或用 `set 400` 調整間隔。Agent 可透過唯讀工具 `cli.desktop_bounce_keys` 取得同一份設定。

在「系統設定 → 語言與輸入 → 鍵盤 → 暫留按鍵」開啟後，可先按下並放開 Ctrl、Alt 或 Super，再按下一個鍵完成快捷鍵。可逐一暫留多個修飾鍵。再點按同一修飾鍵會鎖定，第三次點按或按 Esc 解除。鍵盤圖示的藍點表示已有暫留鍵，橙點表示有鎖定鍵。切換視窗、進出鎖定畫面或移除輸入裝置會清除暫留狀態，同時按住快捷鍵仍可照常操作。功能預設關閉。[Windows 暫留按鍵設定](https://support.microsoft.com/en-us/windows/experience/backup-recovery/windows-backup-settings-catalog)

「暫留 Shift 鍵」可獨立開啟，預設保留 Shift 單按切換輸入法。加入暫留後可從鍵盤選單切換輸入法。終端機可用 `agenticos --sticky-keys on`、`off` 或 `shift on`，加上 `--json` 可查詢。Agent 可透過唯讀工具 `cli.desktop_sticky_keys` 讀取設定。

從已解鎖的桌面帳號執行 `agenticos --key-repeat --json` 可查詢，`agenticos --key-repeat custom 500 20` 可設定 500 毫秒與每秒 20 次，`device`、`off` 可切換模式。設定會保存，自訂值可留供下次使用。Agent 可用唯讀工具 `cli.desktop_key_repeat` 查詢。

P10 可用實體音量鍵調整喇叭音量。按鍵時會短暫顯示音量條與百分比，點右上喇叭圖示可調整音量或靜音。點右上螢幕圖示，可點選或拖曳亮度條，在 1% 至 100% 之間即時調整背光。放開滑桿、用鍵盤調整或由 CLI 設定時，成功寫入背光的百分比會存到 `/etc/agenticos/brightness.conf`。下次啟動桌面時，系統在開機動畫前依驅動目前的亮度範圍還原設定。點「關閉螢幕」或短按電源鍵即可熄屏，再按電源鍵會恢復熄屏前的亮度。螢幕關閉期間暫停桌面動畫，背景服務繼續運作。

音量與亮度視窗中的藍框標出目前控制項。滑桿取得焦點時，方向鍵以 5 個百分點調整，Home／End 調至最低或最高。音量視窗可用 Tab 切到喇叭按鈕，再按空白鍵或 Enter 切換靜音。解除靜音會恢復先前音量。沒有背光控制的裝置可用 Tab 瀏覽螢幕視窗的其他操作。

在已解鎖的桌面，`agenticos --device-levels --json` 可讀取目前的音量、靜音與亮度。可用 `agenticos --device-levels volume 40`、`agenticos --device-levels brightness 65`、`agenticos --device-levels mute` 與 `agenticos --device-levels unmute` 操作同一套控制。背光等待驅動寫入時，回覆會標示 `brightness_pending`。Agent 可用唯讀工具 `cli.desktop_device_levels` 查詢，裝置尚未提供對應控制時會回報空值。

在「系統設定 → 裝置 → 音訊裝置」可分別為輸入與輸出選擇 ALSA 硬體裝置，也可從音量面板的音訊圖示開啟。列表顯示裝置名稱及聲卡 ID，接上或拔除裝置時更新。偏好設在 `/etc/agenticos/audio-devices`，聲卡編號改變後仍透過 ID 尋找。裝置斷開時使用自動路由，重新偵測到後會在下一次錄音、語音播放或新開啟的媒體播放套用。P10 內建麥克風維持只在錄音期間開啟。音量鍵控制所選輸出聲卡提供的硬體音量。藍牙音箱等由音訊伺服器提供的路由可透過自動選擇沿用。 [ALSA 的 PCM 介面](https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html)

在「音訊裝置」點波形圖示或按 F6，可開啟「3D 空間音訊與 HRTF 測試」。以滑鼠拖曳旋轉、滾輪縮放，或選擇頂視角、正視角和聆聽視角。點選 3D 喇叭可直接試聽。戴上耳機，可用定位噪訊、掃頻或脈衝逐一比較八個聲道，也可以切換 KEMAR 標準耳廓與大耳廓。右側由實際的脈衝響應算出雙耳頻率曲線、時間差和音量差。WebView 優先用 WebGL 繪製場景，無法取得 WebGL 時由 Canvas 投影相同場景。 [MDN WebGL 最佳實務](https://developer.mozilla.org/en-US/docs/Web/API/WebGL_API/WebGL_best_practices)

Rust 以 48 kHz、64 幀分段 FFT 處理七個方向的實測響應。低頻聲道走 120 Hz 四階 Linkwitz–Riley 低通，輸出以雙耳共用的預看增益保留左右耳已建立的比例。`agenticos --audio-spatial test bl large > 左後.wav` 可匯出測試音。`agenticos --audio-spatial filter standard` 可從標準輸入接收 FL、FR、FC、LFE、BL、BR、SL、SR 排列的交錯 f32le PCM，向標準輸出送出雙耳 PCM。 [MIT KEMAR 原始量測](https://sound.media.mit.edu/resources/KEMAR.html) · [即時分段卷積](https://publications.rwth-aachen.de/record/466561)

`agenticos-monitor audio-devices --json` 會列出裝置、偏好和連接狀態。可用 `sudo agenticos-monitor audio-devices set output CARD:DEV` 儲存輸出偏好，將 `output` 換為 `input` 可設定輸入，將 `CARD:DEV` 換為 `auto` 則恢復自動選擇。Agent 可透過唯讀工具 `cli.audio_devices` 查詢。查詢與儲存設定都不會開啟麥克風。

在音訊裝置視窗中，按 M 切換靜音，按加減鍵調整音量，按 Page Up 或 Page Down 翻頁。拖曳音量滑桿時預覽百分比，放開後套用。

音訊裝置列表中的勾號表示路由選項，右側標記顯示硬體端點已開啟的串流數，包含暫停中的串流。使用自動選擇時，可觀察哪個端點出現綠色標記。「未知」表示無法讀取狀態。視窗可見時約每秒查詢一次畫面中的端點，短暫的播放可能落在兩次取樣之間。

播放或錄音時可重複執行 `agenticos-monitor audio-devices --json`，或讓 Agent 呼叫 `cli.audio_devices`。兩者都回報下列欄位。

| 欄位 | 判讀方式 |
| --- | --- |
| `output.mode`、`input.mode` | `automatic` 表示自動選擇，`preferred` 表示偏好裝置在列，`fallback` 表示偏好裝置已斷開，新串流改用自動選擇。 |
| `devices[].pcm.open_substreams` | 硬體端目前開啟的串流數，0 表示閒置，`null` 表示無法查詢。開啟的串流也可能暫停或等待資料。 |
| `devices[].pcm.streams` | 核心提供詳細 PCM 資訊時列出狀態、聲道數、取樣率（Hz）和格式。缺少權限、核心未提供資訊或兩次取樣不一致時為 `null`。 |
| `virtual_output.channels` | HRTF 虛擬裝置的輸入聲道數。雙耳處理後的實體輸出可為雙聲道，無法單憑這兩個數字判定影片音軌。 |

CLI 與 Agent 每次查詢會共用同一張聲卡的控制節點。若熱插拔期間偵測到同一索引的聲卡 ID 已變更，該次串流數與明細均顯示為 `null`。

[Linux ALSA 控制介面](https://codebrowser.dev/linux/linux/sound/core/pcm_native.c.html#236)提供開啟數量，[PCM 狀態與硬體參數](https://codebrowser.dev/linux/linux/sound/core/pcm.c.html#372)則取決於核心是否啟用 `CONFIG_SND_VERBOSE_PROCFS`。

「音訊裝置 → 輸出裝置」的耳機空間音訊可選擇關閉、標準耳廓或大耳廓，F7 可依序切換。啟用時系統註冊 `AgenticOS HRTF 7.1`，並自動將它設為 ALSA 預設播放裝置。輸出裝置清單用來選擇最後收到雙耳音訊的實體裝置。使用預設 ALSA 裝置的程式會在下次開啟播放串流時套用變更。關閉後恢復原本的預設路由。CLI 使用 `sudo agenticos-monitor audio-devices set spatial <off|standard|large>`，`audio-devices --json` 顯示目前模式和虛擬裝置。也可用 `aplay -L` 查看 `agenticos_spatial_7_1`。 [ALSA PCM 設定](https://www.alsa-project.org/alsa-doc/alsa-lib/pcm_plugins.html)

系統虛擬裝置將 48 kHz 的多聲道 PCM 送入同一套 Rust HRTF，再把雙耳輸出送往實體裝置。原生媒體播放器沿用預設 ALSA 播放裝置並依音軌聲道配置輸出。喇叭測試介面可獨立比較兩種耳廓模型，將已處理的測試音直接送到所選的實體裝置。 [mpv 聲道選項](https://mpv.io/manual/stable/#options-audio-channels)

在 3D 測試的「播放路徑」選擇「系統 HRTF 7.1」，可把逐喇叭測試訊號或多聲道樣品原樣送入虛擬裝置。量測圖使用系統正在啟用的耳廓。選回「耳廓比較」即可在介面中自行選擇模型。終端機可用 `agenticos --audio-spatial play-system-test sl` 逐個驗證喇叭，也可用 `agenticos --audio-spatial play-system-sample voice` 播放 7.1 口述識別樣品。系統模式需先從「音訊裝置」啟用耳機空間音訊。

啟用 HRTF 時，ALSA 每次開啟新串流都會依聲卡 ID 重新查找選定的實體輸出。拔掉 USB 裝置後，新串流改走系統的自動輸出。接回同一張聲卡後，下一次播放會恢復偏好的輸出，設定中的 HRTF 模式及虛擬 7.1 裝置會持續使用。桌面的裝置清單會同步顯示連線狀態，終端機可用 `agenticos-monitor audio-devices --json` 查看。 [ALSA PCM 載入介面](https://www.alsa-project.org/alsa-doc/alsa-lib/group___p_c_m.html)

在「系統設定 → 螢幕 → 系統字型大小」可選自動，或以滑桿在 50% 至 400% 之間每次調整 5 個百分點。拖曳期間會更新預覽，放開後套用並保存。滑桿聚焦時，可用方向鍵調整，Home／End 可跳至 50%／400%。對話文字會依字級重新換行。固定尺寸的標籤與單行輸入欄會依可用空間調整字級，保留視窗控制與輸入游標。

自動字級使用套用平板像素密度後的輸出尺寸。桌面畫布達到上限時，2K 和 4K 仍各自使用對應字級。依長邊與短邊同時達到的最高門檻，3840 × 2160 使用 150%，2560 × 1440 使用 130%，2048 × 1080 使用 125%，1600 × 900 使用 120%，1200 × 760 使用 110%，其餘使用 100%。P10 的 1920 × 1200 面板依雙倍像素密度仍使用 100%。

在「系統設定 → 螢幕 → 閒置設定」可選擇閒置 1、5、10、15、30 分鐘後熄屏，或選「永不」。原有安裝預設為「永不」，修改後會保存。選擇「自動熄屏時鎖定螢幕」會在熄屏前使用本機帳號鎖定。喚醒後以既有的登入密碼解鎖。鎖定失敗時螢幕保持開啟，設定頁會顯示原因。原生播放器的影片視窗可見時會暫停計時，播放停止後重新計時。可用鍵盤、滑鼠或觸控喚醒自動熄屏的桌面。[macOS 鎖定螢幕設定](https://support.apple.com/en-am/guide/mac-help/mh11784/27/mac/27) · [Windows 螢幕逾時設定](https://support.microsoft.com/en-us/windows/experience/power-battery/power-settings-in-windows-11)

在已解鎖的桌面，用 `agenticos --screen-idle set 5 --lock` 設定五分鐘及自動鎖定，或用 `agenticos --screen-idle set off` 關閉計時。用 `agenticos --screen-idle --json` 查詢目前設定。Agent 可用 `cli.screen_idle` 讀取相同狀態。

在「閒置設定 → 保持螢幕開啟」可暫停閒置熄屏 30 分鐘、1 小時或直到手動關閉。快速啟動也可搜尋「保持螢幕開啟」。時間到期後重新開始閒置計時。手動鎖定、關閉螢幕或重啟桌面會結束這次保持開啟，原有閒置偏好會照常使用。[Windows PowerToys Awake](https://learn.microsoft.com/windows/powertoys/awake)

終端機可用 `agenticos --keep-awake for 45` 指定分鐘，或用 `agenticos --keep-awake run -- make` 在命令執行期間暫停熄屏。可同時有多個命令。執行結束、啟動命令失敗或連線中斷時會撤回各自的要求。「恢復閒置計時」及 `agenticos --keep-awake off` 可撤回全部保持開啟的要求，執行中的命令會繼續。原有的影片播放仍可暫停閒置熄屏。`agenticos --keep-awake --json` 和 Agent 的 `cli.keep_awake` 都會回報當前模式、剩餘秒數、命令要求數及是否生效。

在「系統設定 → 螢幕 → 色彩濾鏡」可選灰階、色彩反相或灰階反相，也可關閉。選擇立即套用，重新開機後會保留。桌面解鎖時，按 Ctrl+Super+C 可在關閉與上次選用的濾鏡之間切換，Super 為 Windows 鍵或 Command。濾鏡套用到整個桌面的輸出，螢幕擷取也會記錄當下看到的色彩。[Windows 色彩篩選](https://support.microsoft.com/en-us/accessibility/windows/use-color-filters-in-windows) · [macOS 顯示色彩](https://support.apple.com/en-euro/guide/mac-help/mchl11ddd4b3/27/mac/27)

從桌面帳號執行 `agenticos --display-color set grayscale`、`set invert`、`set grayscale-invert` 或 `set off` 可調整模式，`toggle` 可切換，`--json` 可讀取目前模式及快捷鍵偏好。Agent 可使用唯讀工具 `cli.display_color_filter` 取得相同資料。新版繪圖服務在 Vulkan 取樣後套用濾鏡，保留面板格式與反鋸齒。較舊的服務在每色頻 8 位元的面板上沿用 Vulkan 合成，再由桌面轉換色彩。其他色深可使用軟體合成。

在「系統設定 → 螢幕 → 夜間暖色」可手動開關，並用滑鼠或觸控拖曳暖色強度。鍵盤可用 Tab 選取滑桿，再用方向鍵調整。預設關閉，強度為 50%。拖曳時即時更新畫面，放開才儲存。夜間暖色在色彩濾鏡之後作用，也會反映在螢幕擷取與面板取色結果。新版 Vulkan 工作者與軟體繪圖使用同一套整數運算。終端機可執行 `agenticos --night-light on`、`off`、`set 1..100` 或 `--json`，開關與強度分別儲存。[Windows 夜間光線](https://support.microsoft.com/en-us/windows/hardware/display-graphics/change-display-brightness-and-color-in-windows)

開啟「每日排程」後，夜間暖色依本機時間運作，預設時段是 22:00 至翌日 07:00。用時間旁的按鈕調整，再點儲存圖示。時段可跨午夜，開始與結束時間須不同。手動切換上方的夜間暖色開關會停用排程，已設定的時段會保留。[macOS 自訂 Night Shift 時段](https://support.apple.com/en-la/102191)

終端機可執行 `agenticos --night-light schedule 22:00 07:00` 設定並啟用每日排程。以 `schedule off` 暫停，或用 `schedule on` 恢復已儲存的時段。`--json` 會一併列出實際暖色狀態、強度與排程。Agent 可用唯讀工具 `cli.display_night_light` 查詢相同資料。

在「系統設定 → 螢幕 → 放大鏡」可選擇 2×、3× 或 4×。用滑鼠指向或觸碰想看的位置，放大的畫面會顯示在另一側，輸入位置維持原本的桌面座標。Ctrl+Super+M 切換放大鏡，Ctrl+Super+= 與 Ctrl+Super+− 調整倍率。設定在當次桌面工作階段保留，螢幕鎖定時暫時隱藏。[Windows 放大鏡檢視方式](https://support.microsoft.com/en-us/accessibility/windows/magnifier/chapter-2-choosing-view) · [macOS 螢幕縮放](https://support.apple.com/en-ae/guide/mac-help/mchl779716b8/mac)

放大鏡取樣已合成的面板像素，因此瀏覽器、原生視窗、光球和色彩濾鏡都會出現在放大窗。相容的 Vulkan 工作程序執行雙線性放大。常見的 32 位元 RGB888 與 BGR888 面板可依列距直接填寫 Vulkan 的共享輸入，BGR888 在寫入時交換紅藍色頻。RGB565、24 位元與其他支援的真彩色配置，也會從有列距的面板讀取，在寫入共享輸入時轉成 RGB888。這些格式各省去一份每個來源像素四位元組的中間緩衝區。RGB565 與 BGR565 使用整數乘法和位移還原色頻，在 ARM64 NEON 與 x86_64 每批平行轉換 8 個像素。24 位元面板在 ARM64 NEON 與支援 SSSE3 的 x86_64 每批讀取 48 位元組，轉為 16 個像素。未滿一批的尾端或沒有對應指令的處理器使用逐點轉換，不需在列尾填充。軟體路徑採最近鄰取樣。放大窗和來源位於不同區域，暫存只需保留一列放大結果，重複的列直接複製。若無法配置暫存，會直接逐列寫入面板。繪圖服務恢復後，第一次直接上傳成功就會釋放軟體放大留下的取樣緩衝區。移動或關閉放大窗時，只補畫受影響的面板區域。

終端機支援 `agenticos --magnifier set 3`、`set off`、`toggle` 和 `--json`。Agent 可透過唯讀工具 `cli.display_magnifier` 查詢狀態與倍率。

在「系統設定 → 螢幕 → 動態效果」可選「減少動態效果」。光球、語音波形和原生等待圖示會保持靜止，錄音狀態、載入提示及進度數值仍會更新。選擇會在重新開機後保留，搜尋「減少動態效果」可直接進入設定。從已解鎖的桌面帳號可用 `agenticos --display-motion set on` 或 `set off` 調整，`--json` 會回傳 `reduced`。Agent 可用唯讀工具 `cli.display_motion` 查詢。[macOS 動態效果設定](https://support.apple.com/en-gb/guide/mac-help/mchlc03f57a1/27/mac/27)

在電源視窗選擇「立即關機」或「重新啟動」後，桌面會立即顯示置中的等待動畫和動作說明。桌面確認等待畫面已提交至面板後，再交由系統關閉服務與卸載磁碟。等待期間會保留畫面並防止重複操作。若命令失敗，桌面會回到電源選項並顯示錯誤。安裝精靈完成後的重新啟動也使用同一流程。

從「系統設定 → 裝置 → 電源模式」或電池視窗的電源圖示開啟設定。選取模式後點「套用」並輸入本機管理員密碼。可用方向鍵選取、Enter 套用，或按 F5 重新查詢。畫面會標記目前模式，讀取及套用期間會顯示等待動畫。這類設定在 Windows 的電源與電池、以及 macOS 的電池或能源設定中也可找到。[Windows 電源模式](https://support.microsoft.com/en-us/windows/experience/change-the-power-mode-for-your-windows-pc) · [macOS 電源模式](https://support.apple.com/en-euro/101613)

系統優先列出各韌體處理器共通的模式。韌體未提供控制時，顯示上線 CPU 調頻策略共同支援的原生選項，例如 `schedutil`。畫面會註明來源，並提示各項策略目前是否使用不同模式。若核心無法套用全部變更，服務會嘗試回復本次已寫入的值，並重新讀取狀態。設定直接套用至運作中的核心，重開機後由韌體與驅動程式決定目前模式。[Linux 韌體模式](https://docs.kernel.org/userspace-api/sysfs-platform_profile.html) · [Linux CPUFreq 策略](https://docs.kernel.org/admin-guide/pm/cpufreq.html)

用 `agenticos-monitor power-profile --json` 查目前模式、可用選項及來源。以管理員權限執行 `agenticos-monitor power-profile set cpu schedutil` 可在支援的電腦套用 CPU 調頻策略。韌體模式使用 `set platform` 加上清單中的模式識別碼。Agent 可透過唯讀工具 `cli.power_profile` 查詢同一份資料。用 `agenticos --settings power-profile` 可直接開啟設定視窗。

左上系統選單可開啟設定、終端機、計畫與活動監視器。助理模式與傳統桌面的 Dock 預設靠左，可用滑鼠或觸控開啟檔案、應用程式庫、Google Chrome、終端機及計畫。右側半透明狀態列以圖示呈現網路、電量、帳號、用量與輸入狀態，時鐘顯示時、分。點圖示可查詢詳細資料。在視窗右上角可最大化、縮小或關閉，縮小的視窗可從畫面底部還原。Apps 頁支援安裝、開啟和卸載套件。

桌面上方的圖示可開啟對話、應用程式、主控台及工具執行紀錄。將滑鼠停在快捷圖示上，可依系統語言查看操作名稱。狀態列、Dock、工具視窗和最小化視窗的還原按鈕使用一致的提示樣式。檔案選擇器開啟時，原視窗右上角只顯示關閉按鈕，其他操作由選擇器接收。

系統工具的常用操作集中在視窗內容上方。檔案開啟與資訊位於路徑列下方，終端機的搜尋與匯出位於分頁列下方，計畫控制與列印動作位於清單上方。快捷圖示沿用系統語言的提示。表單確認、作業進度與播放器控制仍依各自的操作情境呈現。

在系統檔案選擇器，Tab 和 Shift+Tab 可依序切換目錄按鈕、路徑、檔名、檔案清單、隱藏檔切換、取消及確認。焦點以藍色外框顯示。Ctrl+L 可直接編輯路徑。在清單內用方向鍵或 Page Up／Page Down 瀏覽，Enter 進入資料夾或開啟檔案，多選時用空白鍵勾選。若要選用目前反白的資料夾，將焦點移到「選擇資料夾」再按 Enter 或空白鍵。Esc 可離開輸入欄或關閉選擇器。

系統設定的四組卡片可用方向鍵移動焦點，Tab／Shift+Tab 依分類順序切換項目，Home／End 跳到第一個或最後一個項目。按 Enter 或空白鍵開啟設定頁，Esc 關閉卡片視窗。畫面較矮時，仍可用滾輪、觸控拖曳或捲軸瀏覽四組卡片。搜尋欄固定在頂端，鍵盤切換焦點時會捲到選取的設定項目。捲軸在停止操作後自動隱藏。

在已解鎖的 Linux 桌面，執行 `agenticos --settings` 可開啟系統設定。`agenticos --settings display` 可直接開啟螢幕設定，`agenticos --settings list --json` 可列出對應的分類、頁面 ID 和目前語言的頁名。Agent 可透過工具搜尋找到 `cli.desktop_settings` 並查閱同一份頁面清單。

在系統設定點「搜尋系統設定」，或按 Ctrl+F、Command+F 或 Ctrl+E，可用名稱或關鍵字查找設定。結果顯示目前語言的頁名與分類，點選或按方向鍵及 Enter 即可開啟。例如搜尋「亮度」會開啟螢幕設定，搜尋「自動鎖定」「色彩濾鏡」或「放大鏡」可直接進入對應的螢幕子頁。搜尋在本機即時完成。[macOS 系統設定搜尋](https://support.apple.com/en-euro/guide/mac-help/mchl8d10839d/mac) · [Windows 設定搜尋](https://support.microsoft.com/en-us/accessibility/windows/understand-and-explore-windows-settings)

終端機可執行 `agenticos --settings search '放大鏡' --json` 查詢頁面 ID，再用 `agenticos --settings magnifier` 開啟。Agent 的唯讀工具 `cli.find_settings` 使用同一索引，輸入欄位為 `query`。

在「系統設定 → 語言與輸入 → 鍵盤」可切換輸入方式、按鍵重複、慢速鍵、防連按、暫留按鍵與鍵盤快捷鍵分頁。Ctrl+Tab 可切換到下一個分頁，Ctrl+Shift+Tab 切到上一個分頁。F6 可在分頁列與內容間移動焦點。系統設定搜尋及既有的 `agenticos --settings slow-keys` 等指令會直接開啟對應分頁。

從「系統選單 → 桌面與紀錄 → 鍵盤快捷鍵」或按 Ctrl+Super+F1 也可直接開啟鍵盤視窗的快捷鍵分頁。可依操作、應用程式或按鍵組合搜尋。清單會顯示目前語言的操作與分類。按 Enter 或點複製圖示可複製按鍵組合。Super 對應 Windows 鍵或 Command 鍵。[macOS 快捷鍵](https://support.apple.com/en-us/102650) · [Windows 快捷鍵](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows)

在已解鎖的 Linux 桌面，可用 `agenticos --shortcuts` 列出快捷鍵，用 `agenticos --shortcuts search 'Ctrl+F' --json` 查詢同一組按鍵在各應用程式的用途。Agent 可透過 `cli.find_keyboard_shortcuts` 使用相同索引，輸入為 `query`。

在「系統設定 → 系統 → 預設開啟程式」輸入副檔名，例如 `.md`，即可查詢目前的程式偏好或還原系統預設。若要指定應用程式，選擇該類型的任一檔案，系統會讀取檔案來判斷相容的程式。終端機可用 `agenticos --settings default-apps` 開啟同一頁，或執行 `agenticos --files default-app-extension .md --json` 查詢，將 `--json` 改成 `system` 即可還原。Agent 的唯讀工具 `cli.host_default_app` 只需指定 `extension`。這些操作沿用原有的副檔名設定，適用於目前的桌面帳號。[Windows 預設應用程式](https://support.microsoft.com/en-us/windows/apps/change-default-apps-in-windows) · [macOS 檔案開啟程式](https://support.apple.com/en-bh/guide/mac-help/mh35597/mac)

在「系統設定 → 系統 → 啟動應用程式」可為檔案、應用程式庫、Chrome、文字編輯器、計算機、日期與時間和活動監視器分別開關。預設全部關閉。開機後，桌面會在第一個畫面呈現、螢幕可操作時套用一次。若啟動時螢幕已鎖定，會等到解鎖。桌面服務在同一次開機內重啟時不再開啟這批視窗。[Apple 登入項目](https://support.apple.com/guide/mac-help/open-items-automatically-when-you-log-in-mh15189/mac) · [Windows 啟動應用程式](https://support.microsoft.com/en-us/windows/experience/startup-boot/configure-startup-applications-in-windows)

在已解鎖的桌面執行 `agenticos --settings startup-apps` 可直接開啟設定頁，`agenticos --startup-apps --json` 回傳應用程式 ID、名稱、開關及設定是否有效。`agenticos --startup-apps set files on` 會為下次開機啟用檔案管理員，`off` 可停用。Agent 的 `cli.desktop_startup_apps` 使用同一份唯讀清單。

原生工具視窗的快捷操作採用同一套圖示和提示。檔案管理員的頁尾可開啟、更名、新增、查看資訊及處理壓縮檔。活動監視器可用圖示切換程序樹、查看磁碟健康度，或開啟掛載位置。螢幕擷取的儲存位置與複製圖片、螢幕設定的四項快捷操作、安裝精靈的語言與 AI 供應商入口，以及播放器的加入佇列與離開全螢幕也採用同一設計。

應用程式清單可用圖示開啟已安裝的程式、釘選到 Dock 或取消釘選。藍牙視窗的電源、搜尋和停止搜尋，以及網路詳細狀態中的診斷入口都可點圖示。檔案管理員可用快捷圖示開啟搜尋、從垃圾桶返回資料夾、跳至十六進位偏移量、預覽、管理標籤、比較檔案及複製校驗值。影片生成也可用圖示檢查設定、估算記憶體和開啟成果所在資料夾。安裝、卸載、套用變更及確認刪除使用文字說明操作。

檔案管理員的目錄樹、磁碟側欄與用量排行，以及活動監視器的程序樹，都會在操作圖示上顯示提示。檔案管理員和系統選擇器的隱藏檔圖示會依狀態提示顯示或取消顯示。電池健康與播放器的頻譜、波形、合併顯示及流動色彩可點圖示開啟，播放器全螢幕沿用相同控制項。

開發工具以圖示切換編譯器和範例。螢幕鍵盤的剪貼簿記錄、複製和貼上圖示依目前輸入狀態顯示，滑鼠提示會出現在鍵盤上方。通知橫幅的關閉圖示也會顯示提示。關閉橫幅後，通知中心的紀錄會保留。

Dock 設定以方向圖示切換四個邊緣，卡片上方顯示目前位置。視窗切換器和截圖浮層的關閉圖示可顯示操作提示。截圖倒數卡片接收範圍內的點擊，避免觸發後方視窗的操作。

從左上系統選單或「快速搜尋」開啟「字元檢視器」，也可按 Ctrl+Super+Space，Super 為 Windows 鍵或 Command。可瀏覽數學、箭頭、貨幣、標點、圖形和字母。點選字元可查看 Unicode 碼位與標準名稱。按 Enter 或點複製圖示，再到需要的輸入欄按 Ctrl+V。Tab 可在搜尋欄、分類及結果間切換，方向鍵可選擇項目。搜尋查找常用符號的名稱與別名，例如「根號」，也能依完整 Unicode 名稱、單一字元或 `U+221A` 直接查詢。字形預覽依已安裝的系統字型顯示。 [Apple 特殊字元操作](https://support.apple.com/en-in/guide/pages/tanec2c2fdfd/mac) · [Windows 字元對應表](https://support.microsoft.com/en-us/word/insert-ascii-or-unicode-latin-based-symbols-and-characters)

字元檢視器在分類名稱放不下時會改用符號，將指標停在按鈕上可查看完整名稱。查詢失敗時可點右上角的重新整理按鈕或按 F5 重試。字元檢視器和剪貼簿記錄的搜尋欄右側都能清除搜尋文字，保留原有資料。

終端機可使用 `agenticos --characters --category math` 列出數學符號，或以 `agenticos --characters U+221A --json` 查指定碼位。`agenticos --characters --open` 會開啟 Linux 桌面的字元檢視器。Agent 可用唯讀工具 `cli.unicode_character`，傳入同樣的 `query` 查詢。桌面與命令列的字元名稱使用內嵌 Unicode 17.0 資料，可離線查詢。 [Unicode 字元資料庫](https://www.unicode.org/ucd/) · [Unicode 名稱索引實作](https://docs.rs/unicode_names2/4.0.0/unicode_names2/)

從系統選單或「快速搜尋」可開啟原生「計算機」。支援觸控按鍵、實體鍵盤及數字鍵盤，可在輸入欄編輯完整算式。按 Enter 求值，Ctrl+C 複製結果，Ctrl+V 貼上算式。依標準運算順序處理括號、四則、次方、平方根及科學記號。`%` 將前一個值除以 100。原生視窗由系統桌面合成器繪製，計算以本機 Rust 程序執行，可離線使用。[macOS 算式與運算順序](https://support.apple.com/en-tm/guide/calculator/calcf964141e/mac)

終端機可用 `agenticos --calculate 'sqrt(81) + 2^3'` 取得 `17`，加 `--json` 可同時讀取顯示結果與數值。`agenticos --calculate --open` 可從 Linux 桌面帳號開啟視窗。Agent 與背景計畫使用 `cli.calculate` 的 `expression` 參數。運算使用浮點數，一般以 15 位有效數字顯示，接近浮點數上限時可保留更多位數供續算。

計算機的「程式設計」分頁同時顯示十、十六、八、二進位。點結果列可切換輸入進位，點該列的複製圖示可複製帶進位前綴的結果。預設使用 64 位元無號整數，可選 8、16、32 或 64 位元和有號模式。位元運算使用 `&`、`|`、`^`、`~`、`<<`、`>>`，`%` 表示餘數。有號模式以二補數解讀十進位、除法和右移。結果超過位寬時保留低位元，超出位寬的輸入常數或位移量會提示錯誤。切換回標準分頁可繼續原有的算式。[Windows 計算機模式](https://support.microsoft.com/en-us/windows/apps/use-the-calculator-in-windows)

Agent 和背景計畫可透過 `cli.calculate_integer` 執行相同運算。範例參數為 `{"expression":"0xFC >> 1","bits":"8","base":"10","signed":"true"}`，回傳的 `decimal` 是字串 `"-2"`。四種進位的結果皆為字串，可保留完整的 64 位元。

腳本可執行 `agenticos --calculate --programmer --bits 8 --signed --json -- '0xFC >> 1'`，取得十進位 `-2` 及同一數值的 `FE`、`376` 和 `11111110`。`--base 2|8|10|16` 設定無前綴數字的進位，`0x`、`0o`、`0b` 可指定個別數字的進位。JSON 的四種進位值以字串回傳，保留完整的 64 位元精確度。

計算機的「工程」分頁可用左右箭頭或 Page Up、Page Down 循環切換基本函數、三角函數、反三角函數和對數與指數。三角函數列的 DEG 代表角度，RAD 代表弧度。按下可切換之後插入的函數，既有算式與歷史紀錄維持原單位。已有結果時按函數鍵可直接續算。

終端機與 Agent 使用相同的算式語法。`sin`、`cos`、`tan`、`asin`、`acos`、`atan` 使用弧度，在名稱後加 `d` 即使用角度。`ln`、`log`、`log2` 分別使用自然底數、10 和 2，`exp(x)` 計算 e 的 x 次方。例如 `agenticos --calculate --json -- 'acosd(0)+log2(8)'` 得到 93，Agent 可將 `{"expression":"acosd(0)+log2(8)"}` 傳給 `cli.calculate`。

計算機的換算頁可用左右箭頭按鈕或 Page Up、Page Down 翻頁，保留目前的算式或結果。點選換算後，歷史紀錄會保留可重新執行的算式。終端機可執行 `agenticos --calculate --json -- 'convert(1+2,GiB,MiB)'`，Agent 可將同一算式傳給 `calculate` 的 `expression`，兩者都得到 3072。可用單位見 `--calculate --help`。單位區分大小寫，GB 使用十進位，GiB 使用二進位，galUS 表示美制液量加侖，kmh 和 mps 分別表示公里／小時和公尺／秒。

鍵盤可用 Tab 或 Shift+Tab 切換計算機分頁。程式設計模式中，F2 循環切換位寬，F3 切換是否為有號整數，F5 到 F8 依序切換十、十六、八、二進位。

左上角系統選單可直接開啟系統設定、切換模式、快速搜尋或開啟電源視窗。其餘功能收在「桌面與紀錄」、「應用程式與工具」及「系統管理」子選單。點分類或按右方向鍵展開，點子選單首列或按左方向鍵返回。F10 可開關選單。上下方向鍵可逐項選擇，Page Up／Page Down 可換頁，Home／End 可跳到首尾，Enter 執行選取的項目。Esc 從子選單回到第一層，再按一次關閉選單。選單超過可視範圍時，可用滾輪、觸控滑動或拖曳滑塊，鍵盤焦點也會自動捲入畫面。[Microsoft 鍵盤操作指南](https://learn.microsoft.com/en-us/windows/apps/design/input/keyboard-interactions) · [Apple 捲動檢視指南](https://developer.apple.com/design/human-interface-guidelines/scroll-views)

「小畫家」位於媒體類別，可用滑鼠或觸控畫筆、擦除、畫形狀及填色，也可復原和重做。透過系統檔案選擇器開啟 PNG、JPEG、BMP、GIF 或 WebP，再儲存成 PNG。超過 1,024 × 768 的圖片會等比例縮入畫布。

「系統選單 → 應用程式 → 郵件」與 `agenticos --mail` 都會開啟內建郵件。郵件列出 IMAP 郵件夾，提供夾內搜尋、較早郵件分頁、已讀狀態切換和純文字閱讀。撰寫與回覆可填入多位收件者，確認後才會透過 SMTP 寄出。附件一律經過系統檔案選擇器，單次寄送最多四個檔案，合計 8 MiB，單封下載上限為 12 MiB。郵件密語、憑證和附件路徑由桌面專用管道交給 Rust 處理。 [郵件帳號與服務授權](docs/accounts.md) · [IMAP 協定](https://datatracker.ietf.org/doc/html/rfc9051)

在「快速搜尋」用 F6 勾選多個系統工具，藍色數字表示群組順序。點數字左側的上箭頭或選取該列按 Shift+F6，可把該視窗移到首位，其餘視窗維持相對順序。點數字或再按 F6 可取消勾選。切換關鍵字仍會保留順序。按 F7 左右並排兩個視窗時，第一個在左側。按 F8 上下並排時，第一個在上方。終端機的 `agenticos --windows arrange` 與 MCP 的 `desktop_arrange_group` 按傳入的視窗 ID 順序排列。

從左上系統選單選「快速搜尋」，或按 Alt+Space、Super+Space 開啟。可依檔名、App 名稱與識別碼，或系統工具的常用詞搜尋。用方向鍵或 Tab 選擇，按 Enter 或點選開啟。找到檔案或資料夾後，按 Shift+Enter 或點右側「在資料夾中顯示」圖示，會在檔案管理員的新分頁載入命中項目所在頁並選取該項目。這與終端機 `agenticos --reveal 路徑` 共用定位流程。按 Esc 關閉。輸入沿用目前的系統輸入法及 Ctrl+C、Ctrl+V。[Apple Spotlight 快捷鍵](https://support.apple.com/en-euro/guide/mac-help/mh26783/mac) · [Windows 搜尋](https://support.microsoft.com/en-gb/windows/experience/storage-filemanagement/find-your-files-and-apps-in-windows?nochrome=true)

系統工具在桌面即時比對，已安裝的 App 由本機套件服務比對。檔名查詢在背景逐筆回傳個人資料夾內的可見項目，最多顯示十六筆，查詢時間上限為八秒。等待時顯示動畫，輸入變動或關閉後會取消舊檔案查詢。搜尋限定檔名，略過隱藏項目，符號連結可列為結果。搜尋詞只供本機查詢。終端機用 `agenticos --files search-home 關鍵字` 或 `--files search-home-json 關鍵字` 取得相同範圍的結果，Agent 可在 `cli.host_name_search` 將 `path` 設為 `~`。這個唯讀工具沿用桌面帳號及檔案管理員的搜尋服務，並回報結果是否截斷或逾時。

在「應用程式庫」可把已安裝的程式「釘選到 Dock」，最多六個。按程式圖示可直接開啟，或把已開啟的視窗帶到前方。滑鼠移到圖示上會顯示程式名稱。在程式庫按「從 Dock 移除」可解除釘選，卸載程式時也會清掉捷徑。鍵盤可用方向鍵選擇程式，再按 Ctrl+D 或 Command+D 切換釘選。

用滑鼠或觸控在 Dock 的釘選區拖曳應用程式，藍線會標出插入位置。放到翻頁箭頭可移至相鄰的隱藏項目。按 Esc 或把捷徑拖出 Dock 後放開可取消。也可在應用程式庫選取已釘選的程式，按 Ctrl+Shift+←／→（或 Command+Shift+←／→）將它提前或延後一格。順序會保存至下次登入。[macOS Dock 排列](https://support.apple.com/en-ge/guide/mac-help/-mh35859/mac)

在已解鎖的桌面執行 `agenticos --dock --json` 可查詢釘選順序，用 `agenticos --dock move studio.counter before system.solid` 可將計數器放到 3D 檢視器之前。Agent 可用唯讀工具 `cli.desktop_dock` 查閱順序及應用程式 ID。

點 Dock 的齒輪，或從「系統設定 → 裝置 → Dock」選擇畫面上、下、左、右四邊。拖曳「圖示大小」滑桿可在 16 至 64 px 之間調整 Dock 與桌面捷徑。捷徑的名稱框依圖示大小和文字寬度置中排列。重新開機後會沿用設定。邊緣空間不足時，可按箭頭或使用滾輪看其餘捷徑。浮動、還原、貼齊及最大化的視窗都會留出 Dock 的空間。變更解析度或 Dock 位置時，系統會將已開啟的視窗調整到目前的工作區。[macOS Dock 設定](https://support.apple.com/en-gb/guide/mac-help/mchlp1119/mac)

按住 Alt 並連按 Tab，可依最近使用順序選擇開啟的視窗，放開 Alt 時切換。加按 Shift 可反向選擇，按 Esc 可取消。左上系統選單的「切換視窗」或 Ctrl+Alt+Tab 可開啟常駐選單，使用滑鼠、觸控或方向鍵與 Enter 選擇。選取已最小化的項目會還原原視窗。切換器顯示視窗名稱與圖示，由桌面既有的繪圖流程合成。[Windows 視窗切換快捷鍵](https://support.microsoft.com/en-us/windows/hardware/input-devices/windows-keyboard-tips-and-tricks)

從左上系統選單選「顯示桌面」，或按 Ctrl+Super+D（Super 為 Windows 鍵或 Command），即可暫時隱藏對話與應用程式視窗，顯示桌布、Dock 與狀態列。選「還原視窗」、按 Esc 或再按一次快捷鍵，可回到原本的排列與焦點。已最小化的視窗依原狀保留。從 Dock 或視窗切換器選取程式時，會回到視窗並將該程式帶到前方。[Apple 顯示桌面的操作](https://support.apple.com/guide/mac-help/view-open-windows-spaces-mission-control-mh35798/mac)

在「系統設定 → 裝置 → 螢幕 → 桌布」可選擇純色或開啟本機圖片。圖片可等比例填滿螢幕，或完整顯示並用純色補齊留白。設定頁會預覽目前的桌布。支援 PNG、JPEG、WebP、BMP 及 GIF 靜態畫格。[Apple 桌布設定](https://support.apple.com/guide/mac-help/choose-your-desktop-picture-mchlp3013/mac) · [Windows 背景配置](https://support.microsoft.com/en-us/windows/experience/personalization/change-the-desktop-background-in-windows)

可用 `agenticos --wallpaper image ~/Pictures/picture.jpg fit` 設定圖片，以 `layout fill` 改用填滿、`color '#25483a'` 改用純色、`default` 還原預設色彩、`status --json` 查詢目前設定。按下圖示或執行 `agenticos --wallpaper open` 可進入桌布設定，`agenticos --wallpaper show` 則顯示桌面。設定按登入帳號保存在 `~/.local/state/agenticos/wallpaper`。圖片匯入後使用長邊最長 1920 像素的 JPEG，原始圖片可移到其他位置。圖片在背景讀取，桌面可沿用 Vulkan 合成的影像圖層。離開桌面與預覽後，會釋放解碼像素。

「桌布」設定的「播放動態桌布」開關預設開啟，獨立於「減少動態效果」。它控制三套內建桌布，以及自行選擇的影片和動態 GIF。設定儲存在登入帳號下，終端機可用 `agenticos --wallpaper motion on` 或 `off` 修改。

Linux 傳統桌面的內建程序桌布會在本機輸入時暫緩更新相位。輸入停止約 150 毫秒後，動畫從原相位接續。動畫使用較小的桌布取樣緩衝區，螢幕與視窗仍以原輸出解析度合成。DRM/KMS 大面積更新會在區域接近時合併矩形，分散區域各自保留裁切並共用一次 Vulkan 提交。

內建桌布由 Vulkan 或 Metal 產生 384 × 216 畫格，工作台的暖光與水色光帶在藍霧中移動，工作室用光影移過山形，午夜霓虹用光脈衝移過地平線和透視網格。共用一個保留圖層，硬體路徑每秒約 12 幀，軟體路徑約 8 幀。可見視窗遮住超過一半、離開桌面、熄屏或鎖定時暫停更新。

桌布工具列的播放圖示可選本機影片或動態 GIF，也可用 `agenticos --wallpaper video ~/Videos/wallpaper.mp4 fill`。設定會保留原始檔案路徑。Linux 優先嘗試硬體解碼，另有軟體備援。Apple App 使用 AVFoundation 解碼影片、ImageIO 解碼 GIF，再以 Metal 縮放。影片靜音循環，最高 24 FPS。暫停時會關閉解碼程序並保留最後一幀，回到可播放狀態後重新開始播放。

用滑鼠或觸控拖曳標題列到螢幕左、右邊緣，看到外框後放開，即可把視窗並排。拖到頂端可最大化。也可按 Ctrl+Super（Windows 鍵或 Command）加左、右方向鍵貼齊，加上方向鍵最大化，加下方向鍵還原。點視窗的還原按鈕可回到原尺寸與位置。左右貼齊使用 Dock 之外的工作區，視窗的最小尺寸須能放入半屏。[Windows 視窗貼齊](https://support.microsoft.com/en-us/windows/experience/snap-your-windows)

拖曳標題列到四角，或從標題列右鍵選「排列視窗」，即可把視窗貼齊至一個角落。Ctrl+Super+1、2、3、4 依序對應左上、右上、左下、右下。四個位置會隨解析度和 Dock 位置重新計算。若工作區無法容納視窗的最小尺寸，該位置會停用。還原時會回到原本的浮動尺寸與位置。[macOS 視窗排列](https://support.apple.com/guide/mac-help/tile-app-windows-mchlef287e5d/27/mac/27)

在「排列視窗」也可選「上半部」或「下半部」，快捷鍵為 Ctrl+Super+Shift+↑ 或 ↓。點「兩個視窗左右並排」或「兩個視窗上下並排」會列出目前虛擬桌面上能放入另一側的應用程式視窗，包括已最小化的視窗。挑選後會一次排列兩個視窗，並保留第一個視窗的焦點。按 Esc 可取消選擇。並排會沿用目前的分隔線，必要時調整到兩側都能容納的最接近位置。[Windows Snap Assist](https://support.microsoft.com/en-us/windows/experience/snap-your-windows#snap-assist)

相鄰的貼齊視窗之間會顯示分隔線把手。拖曳時會顯示預覽線，放開後同時調整兩側的視窗，按 Esc 可取消。選取其中一個視窗後，也可按 Ctrl+Super+Alt 加方向鍵調整分隔線，加按 Shift 可逐像素微調。四角排列共用同一組水平與垂直分隔線，調整會停在所有貼齊視窗的最小尺寸。[Windows 調整貼齊視窗](https://support.microsoft.com/en-us/windows/experience/snap-your-windows)

「系統選單 → 虛擬桌面」或 Super+Tab 可新增、切換及關閉桌面，最多八個。在視窗標題按右鍵後選「移至虛擬桌面」，可將視窗移到指定位置並留在目前桌面。按 Ctrl+Super+Page Up／Page Down 可切換相鄰桌面，加按 Shift 可把目前視窗移到相鄰桌面。關閉桌面時，原視窗會移到相鄰桌面，應用程式可繼續執行。 [macOS 空間管理](https://support.apple.com/en-ie/guide/mac-help/mh14112/27/mac/27) · [Windows 多桌面](https://support.microsoft.com/en-us/windows/experience/how-to-multitask-in-windows)

按 Super+Tab 開啟虛擬桌面選單後，按 1 至 8 可直接切換到已存在的桌面。按 Shift 加編號會移動目前視窗，使用者留在原桌面。Ctrl+Super+N 會建立並切換到新桌面，Ctrl+Super+Shift+N 會將目前視窗移至新背景桌面。Ctrl+Super+W 會關閉目前桌面並將視窗併入相鄰桌面，最後一個桌面會保留。

每個虛擬桌面有自己的視窗、貼齊比例與全螢幕狀態。Alt+Tab 和最小化視窗清單只列目前桌面的視窗。從 Dock 開啟另一個桌面上的既有視窗會切過去。網路、音量等系統面板可跨桌面使用。虛擬桌面的配置保留在本次登入工作階段。

在已解鎖的桌面，可執行 `agenticos --windows desktop list --json` 查詢目前桌面與各桌面的視窗，用 `new` 建立並切換、`switch 2` 切換、`close 2` 關閉，或用 `move terminal 2` 移動。這些操作都接在 `agenticos --windows desktop` 後面。以 `focused` 代替視窗 ID 可移動目前聚焦的視窗。

在視窗標題列按右鍵，或用手指長按約半秒後放開，即可開啟選單，移動、縮放、最大化或還原、最小化與關閉視窗。鍵盤按 Alt+F7 移動、Alt+F8 縮放。方向鍵每次調整 16 個桌面像素，按住 Shift 可逐像素微調。縮放時每個軸的第一個方向鍵會選擇該軸的邊，再用同軸的方向鍵調整。外框和尺寸提示會更新，按 Enter 才提交位置或尺寸，按 Esc 或點一下畫面可取消。貼齊或最大化的視窗以還原尺寸預覽，提交後才改為浮動視窗。[GNOME 視窗移動與縮放快捷鍵](https://help.gnome.org/gnome-help/shell-windows-states.html)

按 Shift+F10 可開啟目前原生視窗的標題列選單。檔案管理員的左側欄取得焦點時，會開啟該項目的選單。用上下方向鍵選擇、Enter 執行，或按 Esc 關閉。選到「排列視窗」時，可按右方向鍵開啟子選單。F10 仍可開啟系統選單。[Windows 鍵盤快捷鍵](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows)

按 Alt+F4 可關閉目前作用中的視窗，與點選標題列的關閉圖示相同。文字編輯器會先詢問如何處理未儲存的變更。檔案選擇器位於前景時，快捷鍵會關閉選擇器，回到原先的視窗。[Windows 鍵盤快捷鍵](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows)

點終端機、檔案管理員、活動監視器等應用程式視窗標題列上的圖釘，即可切換「永遠置頂」。也可從標題列選單操作，或按 Ctrl+Super+T，Super 為 Windows 鍵或 Command。置頂時圖釘會變藍，視窗切換器也會加上圖示。鍵盤焦點可切換至其他視窗。多個置頂視窗重疊時，最近操作的置頂視窗在最上方。檔案選擇器與系統對話框仍可顯示在置頂視窗上方。最小化後還原會保留設定，關閉視窗後清除。[Microsoft Windows PowerToys 永遠置頂](https://learn.microsoft.com/en-us/windows/powertoys/always-on-top)

在系統選單的工作區中選「最小化其他視窗」，或按 `Ctrl+Super+Home`，可保留焦點視窗並最小化目前桌面的其他應用程式。再按一次或選「還原其他視窗」會還原這批視窗。原先已最小化、手動重新開啟、已移往其他桌面或已關閉的視窗不參與還原。視窗位置與置頂偏好保留。

終端機用 `agenticos --windows minimize-others terminal --json` 或 `agenticos --windows restore-others terminal --json`。MCP 的 `desktop_window_action` 使用同名操作及視窗 ID，例如 `{"id":"terminal","action":"minimize-others"}`。指定 ID 必須仍在前景且可管理，回傳的 `changed` 陣列列出有變動的視窗。重複同一操作不會反轉狀態。

從桌面帳號執行 `agenticos --windows list` 可取得已開啟且可置頂的視窗 ID。執行 `agenticos --windows list --all --json` 可查到所有開啟的原生視窗，包括設定與對話框，並取得 `pinned`、`minimized` 和 `active` 狀態。Agent 可透過 `cli.desktop_windows` 唯讀查詢同一份完整清單。用 `agenticos --windows pin terminal` 或 `agenticos --windows unpin terminal` 可操作可置頂的視窗。

`agenticos --windows focus settings` 可切換到已開啟的系統設定視窗，並還原最小化狀態。`agenticos --windows minimize settings` 可將它最小化並保留原有尺寸與排列。兩者都可加 `--json` 讀取操作後的視窗清單。鍵盤焦點離開目前視窗時，會結束尚未確認的輸入法組字。切換到有檔案選擇器的視窗時，鍵盤焦點會交給選擇器。

`agenticos --windows geometry settings --json` 可取得已開啟的系統設定視窗的位置、寬高和排列方式。執行 `agenticos --windows tile terminal top-left` 可將終端機貼齊左上角。支援左右及上下半部、四角、最大化及還原浮動。CLI 調整單一視窗時，鍵盤焦點維持在原視窗。用 `agenticos --windows pair columns terminal files --json` 可將終端機放在左側、檔案管理員放在右側。改用 `rows` 可上下並排。兩個視窗都通過工作區尺寸檢查後才套用。

`agenticos --windows split columns 60 --json` 可將左右欄的分隔線移至可用工作區的 60% 位置，`rows` 則調整上下列。回傳的 `position` 是調整後在桌面工作區座標中的邏輯像素，實際位置會受視窗最小尺寸限制。

在左上系統選單或按 Shift+Command+5 開啟「螢幕擷取」。可立即擷取，或設定 3、5、10 秒倒數，再選全螢幕、目前視窗或區域。區域擷取在拖曳完成後開始倒數。倒數時仍可操作其他視窗或展開選單，可按 Esc 或點「取消」。Print Screen、Shift+Command+3 和 Alt+Print Screen 可立即擷取，Shift+Command+4 可直接選取區域。鎖定、熄屏或關機會取消尚未擷取的請求。[macOS 螢幕擷取](https://support.apple.com/en-euro/guide/mac-help/mh26782/27/mac/27) · [Windows 剪取工具](https://support.microsoft.com/en-us/windows/apps/use-snipping-tool-to-capture-screenshots)

在同一個視窗的「螢幕錄影」列，可選全螢幕或拖曳區域，並沿用倒數和儲存位置。錄影中會顯示經過時間與停止圖示，也可按 Super+Shift+6 結束。鎖定、熄屏或桌面畫面尺寸變更時會停止擷取，儲存已錄下的畫格。完成後可播放、開啟所在目錄或複製路徑。預設儲存為 `~/Videos/Recordings/Screen-recording_*.mkv`。

終端機可在已解鎖的桌面帳號執行 `agenticos --screen-record --select --output ~/demo.mkv`，或用 `--area X,Y,寬,高` 指定桌面座標。另一個終端機可用 `agenticos --screen-record stop` 結束，錄影命令在檔案完整寫入後回傳路徑。同名檔案會保留原內容。

錄影從合成後的面板取得像素，最高約 15 FPS。支援 DMA-BUF 唯讀映射時，錄影會在翻轉完成後直接擷取正在顯示的畫格，並保留 DRM/KMS 直出。畫格尚未就緒會等下一次桌面更新。若驅動無法讀回，該段錄影繼續從 framebuffer 擷取。橫向上限為 1280 × 720，直向上限為 720 × 1280，均保留長寬比例。背景以 MJPEG 編碼成靜音 Matroska 影片，使用畫格時間戳記保留靜止區段。桌面只持有一幀待寫資料，背景編碼較慢時會略過中間的更新。[Matroska 規格](https://www.rfc-editor.org/rfc/rfc9559.html) · [Motion JPEG 映射](https://www.matroska.org/technical/codec_specs.html#v_mjpeg)

從系統選單或「快速搜尋」開啟「螢幕取色器」，按視窗上方的「開始取色」會顯示指標附近 7 × 7 個放大的桌面像素。點選螢幕或按 Enter 確認中心色值。方向鍵可移動一個桌面像素，按住 Shift 可移動十個。Esc 或右鍵可取消。結果視窗顯示 HEX、RGB 和桌面座標，複製圖示可選格式，Ctrl+C 複製 HEX。取樣讀自已合成的面板，包含顯示濾鏡的效果，取樣時會隱藏滑鼠游標。終端機可用 `agenticos --color-meter --open` 開啟視窗，或用 `agenticos --color-meter --json` 讀取最後一次確認的色值。色值在桌面程序的記憶體保存。[macOS 數位測色計](https://support.apple.com/en-ca/guide/digital-color-meter/welcome/mac) · [Windows PowerToys 取色器](https://learn.microsoft.com/windows/powertoys/color-picker)

截圖依面板方向及解析度存成 PNG，預設放在桌面帳號的 `~/Pictures/Screenshots`。在面板選「儲存位置」可改用其他資料夾，選「預設」即可復原。位置設定適用本次圖形工作階段。完成後可開啟圖片、在小畫家編輯、開啟所在位置或複製檔案路徑。

按畫筆圖示可將截圖交給小畫家。若畫布已有未儲存的修改，會先詢問是否捨棄。超過 1024 × 768 的圖片會依比例縮入畫布，儲存標註時建立新的 PNG，原始截圖保有擷取尺寸。小畫家無法啟動時會開啟圖片預覽。也可從檔案管理員選「開啟方式 → 小畫家」，或執行 `agenticos --open-with paint 圖片.png`。[Windows 剪取工具的圖片編輯](https://support.microsoft.com/en-gb/windows/apps/use-snipping-tool-to-capture-screenshots)

在面板啟用「複製圖片」後，可把全螢幕、視窗或區域截圖直接送到剪貼簿，支援原有倒數。按 Ctrl+Print Screen 可直接複製全螢幕，Ctrl+Alt+Print Screen 可複製目前視窗，Ctrl+Shift+Command+4 可選取區域後複製。選取「儲存位置」可切回 PNG 檔案。剪貼簿截圖不會建立檔案，可在小畫家貼上，或在檔案管理員以原始像素尺寸貼成 PNG。圖片超過剪貼簿上限時會保留既有剪貼簿內容。[macOS 的剪貼簿截圖](https://support.apple.com/en-euro/guide/mac-help/mh26782/mac)

從同一桌面帳號執行 `agenticos --screenshot` 可擷取全螢幕，`--window` 擷取目前視窗，`--area X,Y,寬,高` 則使用從螢幕左上起算的桌面邏輯像素。加上 `--output 檔案.png` 可指定完整目的檔名，省略時沿用面板的儲存位置。加上 `--clipboard` 可直接複製圖片。檔案模式會等待 PNG 寫入完成並輸出路徑，剪貼簿模式以結束狀態回報結果。已存在的檔案會保留，超出螢幕的區域、鎖定或熄屏時的要求會回報失敗。

點右上角藍牙圖示，或從「系統設定」開啟「藍牙」。先讓鍵盤或滑鼠進入配對模式，點「搜尋裝置」，選取名稱後點「配對」。若鍵盤要求輸入畫面上的數字，請在該鍵盤輸入後按 Enter。裝置詳細資料可用來連線、中斷連線或移除配對。

X64 與 ARM64 桌面共用相同的藍牙介面與 Rust 服務協定。一般 Linux 需啟用系統 D-Bus 及 BlueZ 的 `bluetoothd`。P10 的板級服務將 Qualcomm 控制器連到隔離的 BlueZ 客體，再把鍵鼠事件送入桌面的 Linux 輸入層。配對金鑰保存在獨立資料碟，更新客體時會保留。已配對周邊且藍牙開啟時，服務會保持可連線。沒有配對或連線時，關閉視窗後會釋放客體記憶體。

桌面的裝置與監控查詢採用逐筆回呼。藍牙視窗可在控制器啟動時先點搜尋或取消。BlueZ 發現裝置時，桌面依裝置 ID 新增一列。名稱、連線或配對狀態變動時更新原列，服務移除裝置時也會同步移除該列。搜尋期間即可點選裝置，重新整理時也能接收其他裝置的事件。

藍牙視窗用 Tab／Shift+Tab 在電源、搜尋、重新整理、清單及配對控制項之間移動。用上下方向鍵選裝置，Home／End 跳到首尾，Page Up／Page Down 移動一個可視範圍。Enter 或空白鍵執行目前藍框標示的操作。清單也可用滾輪與捲軸瀏覽，捲軸閒置時會隱藏。搜尋結果依裝置識別碼保留選取。系統要求核對配對碼或移除配對時，焦點預設放在拒絕或取消。可在配對碼欄位直接使用數字鍵盤。[Windows 鍵盤操作指南](https://learn.microsoft.com/en-us/windows/apps/design/accessibility/keyboard-accessibility)

點狀態列的網路圖示可查看 Wi-Fi、有線網路與系統 DNS。Wi-Fi 已連線時優先顯示訊號圖示，其餘時間顯示網路線，離線時加上斜線。介面卡片的「詳細內容」可查看位址、閘道與無線訊號。

Wi-Fi 設定可用 Tab／Shift+Tab 切換狀態圖示、SSID、密碼、連線按鈕與附近網路清單。清單支援上下鍵、Home／End、Page Up／Page Down、滑鼠滾輪和閒置時自動隱藏的捲軸。按 Enter 選取基地台後移至密碼欄位。掃描重新整理時依 SSID 保留選取。修改 SSID 會清除前一個名稱所填寫的密碼。[Windows 鍵盤操作指南](https://learn.microsoft.com/en-us/windows/apps/design/accessibility/keyboard-accessibility)

網路視窗的「已儲存網路」會列出這台裝置保存的 Wi-Fi。選擇網路後，可用原設定重新連線，或確認後忘記該網路。加入新網路會保留其他 SSID 的設定，重載失敗時會恢復上一份設定檔。x64、ARM64 與 P10 共用 Wi-Fi 服務。清單只顯示 SSID，不包含金鑰。[macOS 已知網路管理](https://support.apple.com/en-ca/102480)

在已儲存網路中，Tab 可移至返回、清單、連線和忘記網路。按 Delete 可開啟忘記網路的確認畫面，起始焦點為「取消」。

系統管理員可用 `/opt/agenticos/agenticos-wifi-profile --saved --json` 讀取清單，以 `--connect-saved SSID` 重新連線，或以 `--forget-saved SSID --yes` 移除指定設定。SSID 含空白時可用引號。CLI 回報設定是否已套用，實際連線及取得 IP 的結果可在網路視窗查看。[wpa_supplicant 控制介面](https://w1.fi/wpa_supplicant/devel/ctrl_iface_page.html)

系統介面依使用者的任務將相關控制或讀值放在同一張卡片，以圓角、細邊框與留白區隔分類。有下一層資料時，摘要卡片在右下角提供「詳細內容」，詳細頁可返回。WebView App 可使用 `article.aos-card`，以原生 `details` 與第一個子元素 `summary` 展開細節。導向其他頁面時，使用卡片頁尾內的連結，並在無障礙名稱中帶入分類名稱。

Wi-Fi 設定頁開啟時訂閱 `wpa_supplicant` 的基地台新增、移除與掃描完成事件，並讀取基地台快取。相同 SSID 的多個基地台合併顯示。開啟硬體資訊時，每找到一台裝置便可檢視，後續讀到的驅動與韌體版本會補到原列。活動監視器逐筆接收本機讀值、IPMI 感測器以及 Redfish 各頁資源。關窗會釋放該視窗的訂閱或查詢程序。

桌面以同一款 20 像素反鋸齒圓環表示等待。搜尋藍牙和 Wi-Fi、讀取硬體與監控資料、開啟 Apps、等待 Agent 回覆或瀏覽器首個畫面時，圓環會出現在對應操作旁。搜尋期間仍可操作已出現的結果。完成、取消或出錯時移除圓環。縮小視窗、完全遮住圓環或熄屏時，系統暫停該動畫的畫格排程。可見時以每秒 30 格為目標，只更新變動區域。有 Vulkan 的桌面會一併更新雙線性取樣的相鄰像素與半透明狀態列。P10 同時繪製三個分散的圓環時，每幀由掃描單一大矩形的 7.81 毫秒降至 5.36 毫秒，與完整 GPU 合成逐像素相同。

原生桌面與 WebView 共用按鈕強調色、選取底色、焦點框、圓角和圓環尺寸。系統的色彩與尺寸定義在 `linux/theme.def`，內建計算機也使用這些設定。Web App 使用一般 HTML 控制項即可取得預設樣式。主要按鈕可加上 `aos-primary`。時間未知的作業可放置 `<progress aria-label="正在載入"></progress>`，有進度數值時則指定 `value` 和 `max`。等待說明應跟隨 App 語言。WebKit 在本機 App 的頂層文件套用樣式，App 可覆寫內容區的外觀。[WebKit 樣式表介面](https://webkitgtk.org/reference/webkit2gtk/2.36.6/webkit2gtk-4.0-WebKitUserContent.html)

開啟「減少動態效果」後，內建 WebView 會同步 WPE WebKit 的 `prefers-reduced-motion` 偏好。本機 App 的頂層文件可用 CSS 媒體查詢和 `matchMedia` 的 `change` 事件調整動畫。切換設定後，已開啟的文件會在同一頁面更新，系統等待圓環會停止旋轉並保留靜態提示，關閉此偏好後恢復每圈 0.96 秒的動畫。標有 hidden 的進度條和卡片頁尾不佔版面，隱藏進度條也不啟動等待動畫。桌面與 WebView 連線時會確認引擎是否支援這項設定。[WPE WebKit 平台偏好](https://wpewebkit.org/blog/2026-09-16-wpewebkit-2.54.html)

「應用程式庫」左側最上方是預設的「已安裝」，預設隱藏沒有介面的項目與內建開發工具。開啟左下角的「顯示系統工具」即可在已安裝清單中搜尋和瀏覽這些項目。開關只影響這個分類，不會卸載工具或停用 CLI、MCP。接著是生產力、工具程式、開發工具、影音、遊戲與其他分類。最下方的「全部應用程式」可瀏覽已安裝與可安裝的項目。用 ←／→ 切換分類，↑／↓ 選取應用程式，Enter 安裝或開啟。右側清單支援滾輪、Page Up／Page Down 和自動隱藏的捲軸。匯入、安裝、卸載與固定到 Dock 都沿用目前分類。

點搜尋欄或按 Ctrl+F，可在目前分類依套件 ID 或任一語言的名稱篩選。多個關鍵字可用空格分開，大小寫皆可。按 Enter 或 ↓ 可把焦點移回清單。終端機可用 `agenticos --apps --query 五子棋 --all --json` 查閱套件 ID、版次、分類及安裝狀態。預設查詢已安裝項目，`--offset` 可查下一批。Agent 可透過 `desktop.search_apps` 查同一份程式庫，每次最多回傳 40 筆。[Mac App Store 的搜尋與分類](https://support.apple.com/guide/app-store/get-apps-and-safari-extensions-fir9b2ea074e/3.0/mac/27)

「遊戲」收錄五子棋、圍棋和踩地雷。五子棋可選 11×11、13×13、15×15，五顆以上連線獲勝。圍棋可選 9×9、13×13、19×19，支援提子、禁止自殺與重複局面。連續兩次停一手後按面積計分，白棋貼 6.5 目。踩地雷可選 9×9、12×12、16×16，難度決定地雷密度。第一格與周圍安全，可切換標記模式。變更尺寸會開始新局。三款都可用滑鼠、觸控或鍵盤方向鍵和 Enter 操作。[Gomocup 規則](https://gomocup.org/detail-information/) · [圍棋面積與重複局面規則](https://tromp.github.io/go.html)

五子棋和圍棋的「對手」可選「同機雙人」「入門」「進階」與「系統 AI」。雙人模式由黑白雙方輪流操作，按「悔棋」可撤回一手。改由電腦對弈後，白棋交給電腦，悔棋則回到上次黑棋行動前。中途切換會保留盤面，舊對手遲來的落子會被忽略。系統 AI 模式會把棋盤和合法候選點送到目前設定的供應商。桌面在背景等候數字落點，回覆無效或逾時時改用本機棋力。模型請求不帶工具，也不寫入 Agent 對話紀錄。WebView 使用帶回覆的訊息通道，主機只接受內建棋類與原版 SDK 範例的落子請求。[WebKit 訊息處理介面](https://github.com/WebKit/WebKit/blob/main/Source/WebKit/UIProcess/API/glib/WebKitUserContentManager.h.in)

「系統設定 → 系統 → 開發工具 → 範例」可開啟 Hello World、WebView、系統 AI 與 CLI skill 四組程式碼。範例安裝在 `/opt/agenticos/sdk/samples`。Hello World 提供 C 和 Rust 版本，兩個 WebView 範例可從應用程式匯入。CLI skill 包含 `SKILL.md` 與可執行的檔案統計範例。可先複製到個人資料夾再修改。

「應用程式 → 生產力 → 文件編輯器」以 WebView 編輯 UTF-8 檔案，單檔上限 512 KiB。HTML 在隔離畫面預覽內嵌版面，Markdown 支援表格、核取清單與註腳，JSON 可格式化預覽，常見程式碼可套用語法著色。開啟及另存沿用系統檔案選擇器。儲存時檢查磁碟上的版本並保留既有 BOM 與換行格式。

簡報可用 Ctrl 或 ⌘ 點選多個物件，觸控操作可在「物件格式」開啟「多選」。單選對齊投影片，多選對齊選取範圍的邊緣或中心。選取三個以上物件後，↔ 與 ↕ 可依原位置排序並平均分配物件間的空隙。空間不足時保留原位置。拖曳選取物件或按方向鍵可整組移動，按住 Shift 搭配方向鍵可加大步距。一次復原可還原整批位置。CLI 與 MCP 可用 `office_read` 取得 `slide_geometry`，再以同一份 `revision` 將各物件的 `part、id、x、y、w、h`（EMU）一起傳入 `office_update` 的 `slide_objects`。

「應用程式 → 生產力 → Agentic Office」集中新增與開啟 Word 文件（.docx）、Excel 活頁簿（.xlsx）與 PowerPoint 簡報（.pptx）。也可以從應用程式庫或 Dock 分別啟動文件、試算表、簡報編輯器，或在檔案管理員直接開檔。三款編輯器採用「檔案、常用、檢視」頁籤。Ctrl+N 新增同類型檔案，Ctrl+O 開啟。Ctrl+S 儲存原檔，首次儲存時選擇位置。Ctrl+Shift+S 另存新檔。若其他程式已變更原檔，儲存時會提示版本衝突，並保留畫面上的編輯內容。

三款編輯器都能從「檔案 → 匯出 PDF」選擇新檔名。按匯出按鈕右側的箭頭，可輸入單頁或多段頁碼，例如 `1, 3-5, 8`，對話框會即時顯示選取頁數。頁碼依序排列，不能重複或重疊，也可使用全形逗號或頓號分隔。頁碼從 1 起算，最大為 99999。試算表依列印分頁計算。指定範圍時會先以 Poppler 核對輸出頁數，頁數不符便取消寫入。系統會先在暫存資料夾套用目前的編輯，再以本機 LibreOffice Writer、Impress 或 Calc 產生 PDF。簡報預設略過隱藏投影片，試算表會重算公式。匯出不會改變原始文件、已開啟的路徑或復原紀錄。PDF 限 64 MiB，目的地已存在時會拒絕寫入。若缺少元件，請依 README 的安裝指令補齊。

```sh
agenticos --office pdf "$HOME/report.docx" "$HOME/report.pdf"
agenticos --office pdf "$HOME/slides.pptx" "$HOME/slides.pdf"
printf '%s' '{"pdf_pages":"1,3-5,8"}' | agenticos --office pdf "$HOME/slides.pptx" "$HOME/selection.pdf" --stdin
agenticos --spreadsheet pdf "$HOME/budget.xlsx" "$HOME/budget.pdf"
```

本機 Agent 可使用 `office_pdf` 或 `spreadsheet_pdf`。輸入 `path`、`output` 皆為絕對路徑。直接匯出時 `request` 填 JSON 字串 `{}`，指定頁碼時填 `{"pdf_pages":"1,3-5,8"}`，含修改時傳入讀取所得的 `revision` 及與另存相同的編輯內容。CLI 在目的地後加 `--stdin` 可讀取同一份請求。成功回傳 `exported` 與 PDF 的版本。下次儲存原檔時仍須使用原檔的版本。

簡報可在「檢視」選「從頭放映」（F5）或「從目前頁放映」（Shift+F5）。放映會填滿編輯器視窗，採用目前草稿的靜態預覽，並從第一張畫面出現時開始計時。方向鍵、Page Up、Page Down 可翻頁，空白鍵或點擊畫面可前進，Home 與 End 可跳到首尾。按 B 或句點切換黑屏，移動滑鼠可叫出控制列。按 Esc 結束後回到原先的編輯頁，不會自動存檔。每次放映最多暫存三張，結束後釋放。PowerPoint 的物件動畫、轉場和內嵌影音不會播放。

從第 31 版開始，放映時直接輸入數字，或點控制列的頁碼後輸入目標頁，再按 Enter 跳轉。頁碼從 1 開始。輸入期間自動換頁會暫停，按 Esc 可取消並保留剩餘時間，再按一次才會結束放映。超出簡報頁數時會停留在原頁。放映頁碼與編輯頁碼互相獨立。

在支援指定頁碼的桌面與 WebView 上，放映中執行 `agenticos --slide-show goto 12` 可跳到第 12 張。MCP 使用 `desktop_slide_jump` 並傳入 `{"page":"12"}`。頁碼是 1 至 999999 的整數字串，不加前置零。回覆只確認派送，無法確認實際頁碼，請勿自動重送。

放映控制列預設為「手動」。選擇 3、5、10、15、30 或 60 秒即可自動換頁。倒數從該頁圖片載入後開始，按 P 暫停或繼續。黑屏或切到背景時會保留剩餘秒數，手動翻頁則重新計時。預設停在最後一頁，按 L 或點選 ↻ 可在末頁停留指定秒數後回到第一頁。只有一頁時不會重複載入。結束放映後，間隔與循環選項會重設，不寫入簡報檔。

在簡報排序檢視中，多選至少兩張投影片後按「反轉所選」，只會反轉選取位置上的投影片。例如，選第 2、4 頁可互換兩頁，保留第 3 頁。CLI 和 MCP 可帶入目前的 `revision` 與 `"slide_step":{"pages":[2,4],"direction":"reverse"}`。若另有 `slide_order` 草稿，頁碼依草稿排列計算。

多選後按「標題 ↑」或「標題 ↓」，可依標題自然排序 2 至 10000 個選取位置。CLI 及 MCP 沿用 `slide_step.pages`，方向為 `title_asc` 或 `title_desc`。與連續範圍排序共用標題擷取及數字比對，只讀取所選頁的標題。相同標題按目前排列保留先後，無文字頁固定排在所選位置末端。未選頁不移動，回傳的 `slide_order` 可直接作為下一次預覽或儲存的草稿。

在簡報編輯器選擇起始頁，填入「從本頁起張數」後按「反轉順序」，即可倒排連續兩張以上的投影片。可以接著移動或反轉其他區段，按「還原順序」會取消本次尚未儲存的排序。若有文字修改或新增頁面，請先儲存再排序。

用 `agenticos --office read 簡報.pptx` 取得 `revision`，再透過 `--stdin` 傳入該版本及 `"slide_reverse":{"start":2,"count":3}`，可將第 2 到 4 頁改為第 4、3、2 頁。CLI 和 MCP 的 `office_read`、`office_save` 與 `office_update` 共用這個參數。每次只能選擇反轉、移動或完整排列其中一種。排序只調整播放清單，保留各頁的媒體及備忘稿。

在已解鎖的 Linux 桌面上，請先開啟簡報並讓簡報視窗位於前景。使用 `agenticos --slide-show 動作` 或本機 MCP 的 `desktop_slide_show`，每次傳入一個 `action` 字串。需要支援放映控制的桌面與 WebView，並使用第 30 版或更新的內建簡報編輯器。

| 操作 | 動作 |
| --- | --- |
| 從頭或從目前頁開始 | `start`、`current` |
| 按頁碼前進、後退、首張、末張 | `next`、`previous`、`first`、`last` |
| 依放映瀏覽紀錄返回、前進 | `back`、`forward` |
| 設定換頁間隔或回到手動 | `3s`、`5s`、`10s`、`15s`、`30s`、`60s`、`manual` |
| 暫停或繼續自動換頁 | `pause`、`resume` |
| 黑屏、白屏或恢復畫面 | `black`、`white`、`reveal` |
| 雷射筆、畫筆或一般指標 | `laser`、`pen`、`pointer` |
| 選色並開啟手寫標註 | `pen-red`、`pen-blue`、`pen-green`、`pen-yellow`、`pen-white`、`pen-black` |
| 復原、重做或清除本頁筆跡 | `undoink`、`redoink`、`clearink` |
| 循環或停在末張 | `loop`、`once` |
| 結束放映並返回原編輯頁 | `end` |

第 38 版起，放映時按 I 或點選畫筆即可在投影片上書寫。畫筆開啟期間會暫停自動換頁，按 I 關閉後繼續原本的倒數。按 Z 復原本頁最後一筆，按 E 清除本頁，按 R 改用雷射筆。黑白屏會暫時隱藏標註，翻回原頁可繼續書寫。筆跡在本次放映中依頁保存，合計最多十萬個取樣點，退出放映即清除。原始簡報及匯出的 PDF 都不含這些筆跡。

放映時按 I 開啟畫筆後，可在工具列選色。每筆保留自己的顏色，翻頁或切換工具會沿用最近的選擇，結束放映後清空。

在支援畫筆指令的桌面和 WebView 上，可用 `agenticos --slide-show pen` 開啟畫筆。MCP 可透過 `desktop_slide_show` 傳入 `{"action":"undoink"}` 復原本頁最後一筆。

第 43 版簡報編輯器支援用工具列的 ↩、↪ 或鍵盤的 `[`、`]` 依瀏覽紀錄切換。例如從第 3 張跳到第 20 張後，`agenticos --slide-show back` 會回到第 3 張，`forward` 再到第 20 張。返回後改看其他頁會清除原有的前進紀錄。每次放映只在記憶體保留最近 100 筆已載入的頁碼，結束放映即清除。CLI 和 MCP 需搭配支援瀏覽紀錄的 WebView。

例如放映中可執行 `agenticos --slide-show 10s`，再用 `agenticos --slide-show loop` 開啟循環。MCP 傳入 `{"action":"pause"}` 可暫停自動換頁。除開始放映外，其餘動作僅在放映期間生效。收到 `dispatched: true` 代表桌面已派送，頁面可能仍在載入或已離開放映模式。請核對畫面，未確認前避免重送相對翻頁指令。這些操作不會儲存文件。

在「常用」頁籤可於文件末端新增段落，或於簡報末端新增投影片。簡報也可按 Ctrl+M，新增後可直接輸入文字。儲存前可復原或重做新增操作。成功儲存後，仍可復原最後一次新增之後所做的文字編輯。

文件與簡報可選取文字，在「常用」按「英數轉半形」或「英數轉全形」。試算表可選取矩形範圍，從「文字整理」選擇同一操作。只會轉換 A 到 Z、a 到 z 及 0 到 9 和對應的全形字元，保留空白、標點、假名與中文。試算表只整理文字常數，保留前導零並略過公式、數字及布林值。

Linux CLI 與本機 MCP 的 Office 讀取、另存或更新操作沿用原檔的 `revision`。文件及簡報傳入 `edits` 項目，例如 `{"part":1,"id":"body/1","before":"ＡＢＣ１２３","width":"halfwidth"}`，其中 `part`、`id`、`before` 依讀取結果填入。轉換範圍為整個文字區塊，保留原始文字節點和樣式。試算表可用 `"text_transform":{"sheet":0,"row":1,"column":1,"bottom":10,"right":2,"mode":"fullwidth"}` 轉換第一張工作表的 A1 至 B10。兩者都接受 `halfwidth` 與 `fullwidth`。

文件及簡報可選取文字，再按「常用」的「切換大小寫」或 `Shift+F3`。混合大小寫或小寫會轉成大寫，全大寫則轉為小寫。轉換沿用各字的格式並保留選取範圍。部分字元轉換後會展開，例如 `ß` 會變成 `SS`，要還原原字請用「復原」。

文件及簡報在「常用」提供「螢光筆」。選取文字後點選筆形按鈕，再選標示顏色。只有游標時，新標示會套用至之後輸入的文字。「沿用樣式」移除直接標示，保留字色、字級、底線及段落底紋。Esc 取消操作。格式刷與格式貼上也可帶入標示。

CLI 與 Agent 透過 `office_read` 讀取 `marks[].highlight`。以 `office_save` 或 `office_update` 傳入 `edits[].marks`，例如 `[{"start":1,"end":3,"highlight":"#FFFF00"}]` 會將第 2 至第 3 個 Unicode 碼點標成黃色。填 `inherit` 可清除直接標示，省略欄位保留原設定。支援的色碼如下。

| 色系 | 色碼 |
| --- | --- |
| 亮色 | `#FFFF00`、`#00FF00`、`#00FFFF`、`#FF00FF`、`#0000FF`、`#FF0000` |
| 深色 | `#000080`、`#008080`、`#008000`、`#800080`、`#800000`、`#808000` |
| 灰階 | `#808080`、`#C0C0C0`、`#000000`、`#FFFFFF` |

這組色票採用 [Word 的標示色名稱](https://learn.microsoft.com/en-us/dotnet/api/documentformat.openxml.wordprocessing.highlightcolorvalues?view=openxml-3.0.1)，在簡報中寫入 [DrawingML 標示元素](https://learn.microsoft.com/en-us/dotnet/api/documentformat.openxml.drawing.highlight?view=openxml-3.0.1)。簡報內其他自訂色、主題色與色彩轉換不會當成標準色票讀取或複製。未修改標示的範圍保留原始設定。驗證範例見 `tests/office_highlight_smoke.py`。

文件及簡報在「常用」提供「文字顏色」。選取文字後點選 A 下方帶色條的按鈕，選擇 24 個色票之一，或輸入六位十六進位色碼（例如 `#2563EB`）再按「套用」。未選取文字時，新顏色會用於之後輸入的文字。按「沿用樣式」移除固定色，按 Esc 取消。格式刷和有格式貼上會帶入固定色。「清除文字效果」保留字級與文字顏色。

CLI 與 Agent 使用 `office_read` 查看區塊內的 `marks[].fontColor`。透過 `office_save` 或 `office_update` 將 `edits[].marks` 設為 `[{"start":1,"end":3,"fontColor":"#2563EB"}]`，即可替第 2 至第 3 個 Unicode 碼點上色。填 `inherit` 移除該範圍的直接字色，省略則保留原設定。原檔的主題色、漸層及色彩轉換不會當作固定 RGB 回傳或複製。請以文件預覽確認這些顏色。手動指定固定色將取代所選區段的主題色或填滿效果，存檔後改回繼承不會重建原本的主題設定。

文件及簡報可在「常用」的字級欄輸入 1 至 400 點，按 Enter 套用到選取文字或接下來的輸入。Word 文件以半點為單位，PowerPoint 簡報可以輸入到小數兩位。按「還原字級」移除直接設定，沿用樣式或母片。「混合」表示選取範圍內的直接字級不同。「繼承」表示沒有讀到支援範圍內的直接字級，實際外觀以文件預覽為準。清除文字效果會保留字級。貼上有格式文字時會帶入字級，從簡報貼到文件時四捨五入至最接近的半點。

CLI 和 Agent 可從 `office_read` 回傳的區塊 `marks` 讀取直接設定的 `fontSize`。透過 `office_save` 或 `office_update` 將 `edits[].marks` 設為 `[{"start":1,"end":3,"fontSize":16.5}]`，即可調整第 2 至第 3 個 Unicode 碼點。使用 0 可回復繼承，省略欄位保留原設定。修改 DOCX 字級會同步設定一般和複雜文字的字級。範例見 `tests/office_font_size_smoke.py`。

文件及簡報可在「常用」點選「格式刷」，再用滑鼠拖選目標文字，或選取後按 Enter。連按兩下格式刷或按住 Shift 點選可連續套用，按 Esc 取消。格式刷取選取範圍第一字或游標處的直接字級、固定字色、標準螢光筆顏色、粗體、斜體、底線、刪除線及上下標，可跨段落或投影片使用。它保留目標文字和段落對齊，不會更動剪貼簿。開啟另一份檔案或新增文件時會解除格式刷。

Agent 若要跨檔套用相同文字效果，可透過 `office_read` 讀取來源區塊的 `marks`，以來源位置所在的格式區間取得效果。以目標的 `revision`、`part`、`id` 及相同的 `before`、`text` 呼叫 `office_save` 另存。例中將粗體帶底線的上標套用到目標第 2 至第 3 個 Unicode 碼點，保留其餘文字和段落對齊。將 `edits[].marks` 設為 `[{"start":1,"end":3,"bold":true,"italic":false,"underline":true,"strike":false,"baseline":"superscript"}]`。若來源無效果，布林欄位都填 `false`，上下標填 `"normal"`。省略欄位會保留目標的原設定。完整 CLI 範例見 `tests/office_format_painter_smoke.py`。

文件及簡報的「常用」工具列支援段落靠左（Ctrl+L）、置中（Ctrl+E）、靠右（Ctrl+R）與左右對齊（Ctrl+J），也可使用 Command 修飾鍵。對齊套用到目前段落，保留文字選取。「沿用樣式對齊」只移除目前段落的直接對齊設定。「清除文字效果」可一次取消所選文字的粗體、斜體、底線、刪除線、上標及下標，保留段落對齊。沒有選取文字時，只影響接下來輸入的文字。未指定對齊時沿用樣式或母片，請以文件預覽核對最終版面。遇到尚不支援的特殊對齊時，按鈕會停用。

CLI 和 Agent 可從可編輯區塊取得直接設定的 `alignment`。以 `{"part":1,"id":"body/1","before":"摘要","text":"摘要","alignment":"center"}` 為例，將此項目放入 `edits` 並帶上來源 `revision`，即可只改段落對齊。支援 `left`、`center`、`right`、`justify`，傳入 `inherit` 可清除直接對齊。DOCX 也可保留依書寫方向決定的 `start` 和 `end`。省略欄位保留原設定。引擎只修改 Word 的段落屬性或 PowerPoint 的段落對齊屬性，保留既有項目符號、縮排和文字格式。

文件及簡報可以在「常用」按粗體、斜體、底線、刪除線、上標或下標。選取部分文字時只套用到選取範圍，只有游標時則套用到接著輸入的文字。按鈕會顯示選取內容是否包含混合格式。使用 Ctrl+B、Ctrl+I、Ctrl+U。Ctrl+5 切換刪除線，Ctrl+= 切換下標，Ctrl+Shift+= 切換上標，支援 Command 的環境可改用 Command 鍵。編輯區可立即核對段落的字元格式，整頁預覽則呈現文件版面。[Microsoft Word 快速鍵](https://support.microsoft.com/en-us/accessibility/word/keyboard-shortcuts-in-word)

文件與簡報可在文字區塊內使用 Ctrl+C、Ctrl+X 和 Ctrl+V，跨 DOCX 與 PPTX 貼上時保留粗體、斜體、底線、刪除線與上下標。跨檔貼上會保留上下標類型，不複製自訂偏移量。按 Ctrl+Shift+V 只取文字，沿用插入位置的格式。支援 Command 的環境也可使用對應按鍵。剪下會先等桌面確認複製成功。同一段文字即使只有格式不同也能貼上並復原。單一文字區塊以 UTF-8 計算最多 8,192 位元組，不能插入跨段換行。

CLI 和 Agent 可在 `edits[].marks` 傳入 `{"start":1,"end":4,"strike":true}`，將第 2 至第 4 個 Unicode 碼點加上刪除線。設成 false 可取消，省略就保留原設定。讀取時單線和雙線均回報為啟用，新增刪除線時使用單線。底線可以與刪除線同時使用。

在同一個範圍物件加入 `baseline` 可設定字元位置。`superscript` 為上標，`subscript` 為下標，`normal` 可回復一般位置。上標和下標互斥，省略欄位會保留原設定。

桌面剪貼簿會為文件和簡報保留一份共用的字元格式資料，依 Unicode 碼點記錄樣式。試算表使用獨立的格線資料。切換到另一種編輯器、一般文字程式或剪貼簿歷史時，只會取得純文字。取代或清空剪貼簿時會清除上一份格式資料。

本機 CLI 與 Agent 沿用 Office 的讀取、另存及寫回介面。可編輯的文字區塊會以 `marks` 表示格式範圍。每筆編輯也接受 `marks`，可指定 `bold`、`italic`、`underline`。底線開啟時採用單底線，關閉時明確取消繼承的底線，省略時保留原有線型與顏色。例如文字為「甲😀乙」時，`[{"start":1,"end":2,"bold":true}]` 只會將中間的 emoji 設為粗體。範圍以修改後文字的 Unicode 碼點從 0 起算，不含結尾。多個範圍依序套用，省略的屬性保留，`false` 可取消指定格式。

標題旁的快速存取工具列在每個頁籤都提供儲存、復原與重做。Ctrl+Z 復原，Ctrl+Y 或 Ctrl+Shift+Z 重做。在支援 Command 的 WebView 也可用 Command+Z 和 Command+Shift+Z。每次完成一個文字區塊或儲存格的編輯會記成一步，最多保留最近 100 步。切換段落、投影片或工作表後仍可回到該位置。儲存與另存之後可以繼續復原。開啟其他文件會開始新的歷程。終端機可用 `agenticos --shortcuts search office --json`，Agent 可用 `cli.find_keyboard_shortcuts` 以 `office` 查詢。維護編輯器 JS 時，執行 `node scripts/bundle-office-editors.cjs` 更新內嵌腳本。[Microsoft Office 的復原與重做](https://support.microsoft.com/en-us/office/foundations-experiences/undo-redo-or-repeat-an-action)

試算表可點公式列左邊的位址欄，或按 Ctrl+G、F5，輸入 `B7`、`$A$2:C9` 或 `'年度 報表'!M29:Q40`，按 Enter 移至該處。按 Esc 取消。表名中的單引號寫成兩個單引號。位址不限大小寫，兩端顛倒時會整理為左上至右下。隱藏工作表不可移入。選取跨頁範圍後只載入左上角所在頁，複製與填滿仍受原有大小限制。

`--spreadsheet read` 與 `spreadsheet_read` 可傳入 `{"go_to":"報表!B2:D8"}`，取得該頁的儲存格與 `selection`（sheet、row、column、bottom、right）。位址未指定表名時採用 `sheet` 或第一張可見工作表。可附上草稿與 revision，不可同時指定 row、column、搜尋、複製、貼上、填滿或寫入操作。

位址欄也可輸入 Excel 已定義的名稱，例如 `Sales` 或 `'年度 報表'!Sales`。只有指向可見工作表單一絕對儲存格或矩形的名稱可供定位。指定表名時用該表的名稱作用域，否則用目前工作表。區域名稱會優先於活頁簿名稱，即使區域名稱無法定位，也不會改跳同名的全域範圍。隱藏名稱、內建列印範圍、相對參照、多區域、外部連結與動態公式不列入選單。

焦點在儲存格時，Ctrl+方向鍵會移到連續資料的邊界。若起點或相鄰格空白，則移到該方向下一個有內容的儲存格。沒有後續資料時移到工作表邊界。Ctrl+Home 回到 A1，Ctrl+End 前往最後有內容的列和欄交會處，空表回到 A1。按住 Shift 可從原本的錨點延伸選取。這些操作也接受 Command 修飾鍵。只有格式的空格不算資料，回傳空字串的公式仍算資料。

CLI 和 Agent 的試算表讀取請求可使用 `{"sheet":0,"row":28,"column":12,"navigate":"right"}`。方向支援 `up`、`down`、`left`、`right`、`home`、`end`。回傳目標所在頁面與 `selection`。可搭配版本識別碼及未儲存的工作表與儲存格修改，僅限讀取可見工作表。連續導覽時，下一次的起點請使用 `selection.row` 與 `selection.column`。

按一下列號或欄名可選取整列或整欄。按住 Shift 再點另一個標題可延伸範圍。焦點在儲存格時，Shift+空白鍵選取整列，Ctrl+空白鍵選取整欄，Ctrl+A 或左上角按鈕選取整張工作表。按 Esc 回到單一儲存格。完整範圍的統計會包含目前畫面之外的內容，僅繪製當頁。整列、整欄與整張工作表選取時不提供填滿、剪貼簿操作或整批清除。請縮小選取範圍後再操作。

位址欄和 CLI 的 `go_to` 可輸入 `B:D`、`2:5` 或 `'年度報表'!$B:$D`，支援反向選取。完整邊界會出現在 `selection`，可直接傳入下次讀取的 `summary_range`。單獨輸入名稱仍依原有命名範圍查詢。

在試算表拖曳選取多格、按住 Shift 延伸選取，或從位址欄跳到矩形範圍後，底部狀態列會顯示平均、計數、加總、數值筆數、最小值、最大值、標準差、變異數、四分位數與高百分位數。點選任一統計按鈕即可複製原始數值，不含標籤或千分位符號，並保留選區。計數包含文字、布林值、錯誤和公式，略過空白儲存格。只有實際數值與數值公式結果納入數值統計。純文字編號不會轉成數字。若無數值，介面只顯示計數與數值筆數。游標回到單一儲存格時清除統計。

CLI 與 Agent 可在試算表讀取請求中傳入 `{"summary_range":{"sheet":0,"row":1,"column":1,"bottom":10,"right":2}}` 統計 A1 到 B10。工作表從 0 起算，列欄從 1 起算。可附上原有的 `revision`、`sheet_ops` 和 `edits` 計算草稿，不會寫檔。回傳 `revision`、`selection` 與 `summary`，內含非空格數 `count`、數值筆數 `numbers`、加總 `sum`、平均 `average`、最小值 `min` 與最大值 `max`。沒有數值時加總為 0，平均與極值為 null。同一層的 `quartiles.q1`、`quartiles.median`、`quartiles.q3` 對應選區下方的 `Q1`、`MEDIAN`、`Q3`，可點選複製。依 `QUARTILE.INC` 計算第 25、50、75 百分位數，落在兩筆之間時線性內插。只有一筆數值時三者相同，沒有數值時均為 null。計算僅暫存選區中的數值，以順位分割取代完整排序。同一層的 `deviation.population` 和 `deviation.sample` 分別是母體與樣本標準差。只計入數值與公式的數值結果，分別至少需要一筆及兩筆，筆數不足或結果超出範圍時為 null。選區下方可點選 `STDEV.P` 或 `STDEV.S` 複製未經顯示取捨的結果。統計僅走訪範圍內有資料的列及儲存格，可跨頁或指定整張可見工作表，不傳送儲存格內容。

要查看較高的延遲或訂單金額，選取資料後點選 `P90`、`P95`、`P99` 即可複製第 90、95、99 百分位數。以 1、3、5 為例，第 95 百分位數落在 3 和 5 之間，內插結果是 4.8。按住 Shift 點選 `P95` 可複製 `=PERCENTILE.INC('銷售'!$B$1:$B$10,0.95)` 這類跨表公式。CLI 和 MCP 的 `summary_range` 回傳 `percentiles.p90`、`percentiles.p95`、`percentiles.p99`。只有一筆數值時三者都等於該值，沒有數值時三者均為 null。

選區中的數值若涵蓋整個母體，點選 `VAR.P` 可複製母體變異數。若資料是樣本，點選 `VAR.S` 可複製樣本變異數。例如 1、3、5 的平均為 3，離均差平方和為 8，母體變異數為 8/3，樣本變異數為 4。CLI 與 MCP 分別回傳 `variance.population` 和 `variance.sample`。兩者都排除文字與空白，只含一筆數值時母體變異數是 0，樣本變異數為 null。沒有數值或結果溢位時，對應欄位為 null，介面不顯示該項。

點選統計按鈕會複製數值。按住 Shift 再點選可複製公式，例如 `=SUM('銷售'!$B$1:$B$10)`。貼到同一活頁簿的另一張工作表時，公式仍指向原選區，來源變更後會重新計算。請貼在來源範圍外，以免循環參照。若來源含錯誤值，公式會依各函數的規則處理，結果可能與略過錯誤的數值摘要不同。

`agenticos --spreadsheet read` 和本機 MCP 的 `spreadsheet_read` 會隨 `summary_range` 回傳 `formulas`。其中 `count` 使用 COUNTA，`numbers` 使用 COUNT。`formulas.blanks` 使用 COUNTBLANK，結果放在頂層 `blanks`，保留原有 `summary` 結構。回傳空字串的公式同時計入 COUNTA 和 COUNTBLANK。統計以 64 位元整數計算選區面積，扣除非空白格，整張表也只走訪已儲存的格子。選區含數值時另提供 `sum`、`average`、`min`、`max`、`population`、`p90`、`p95`、`p99`、`q1`、`median` 和 `q3`，至少兩筆數值才有 `sample`。變異數可以計算時會提供 `var_p` 或 `var_s` 公式，例如 `=VAR.S('銷售'!$B$1:$B$10)`。可將公式直接用作目標儲存格的 `edits[].input`。

工作表有可用名稱時，位址欄旁會顯示「命名範圍」選單。CLI 與 Agent 的讀取請求可使用 `{"sheet":0,"include_names":true}`。回傳的 `named_ranges` 依名稱排序，每筆含 `name`、`scope`（全域為 null，區域為工作表索引）與 `selection`（實際目標座標）。清單每頁最多 256 筆，`more_names` 為 true 時可翻頁，也可直接用 `{"go_to":"Sales"}` 定位清單以外的名稱。更名工作表後，草稿與另存檔均使用更新後的參照。

名稱超過 256 筆時，F3 與名稱管理員會顯示翻頁按鈕，輸入部分名稱即可查詢所有頁面。位址欄下拉選單保留前 256 筆。查詢會套用現有工作表草稿，保留正在編輯的公式，不會因搜尋提交儲存格。

CLI 與 Agent 可使用 `{"sheet":0,"name_search":{"query":"sales"}}` 單獨讀取名稱清單，省略 `query` 即列出全部。搜尋依名稱比對，不分大小寫。同名時採用工作表區域定義。若 `more_names` 為 true，在相同查詢的 `name_search.after` 傳入 `next_name`，並帶回相同的外層 `revision`、工作表索引及草稿。變更查詢或草稿後應從第一頁開始。此操作不回傳儲存格內容，不可與頁面座標、移至、複製、填滿、取代或寫檔合併。

選取儲存格後，按 Ctrl+G 或 F5 到位址欄，輸入新名稱再按 Enter。名稱管理員會帶入名稱與選取範圍，再按 Enter 確認或 Esc 取消。輸入既有名稱會直接跳轉，查找不受下拉清單筆數限制。疑似超出範圍的位址如 XFE1 仍會提示錯誤。

CLI 與 Agent 可在試算表讀取請求傳入 `{"go_to":"季度合計","suggest_name":true}`。找到時回傳原有頁面與選取範圍。未找到且符合候選條件時，只回傳 `{"suggested_name":"季度合計"}`，不寫入檔案。建立時仍會檢查表格名稱衝突、作用域和活頁簿保護。省略 `suggest_name` 時，未找到名稱仍回傳錯誤。

在空白儲存格或公式列按 F3，也可在「常用」按「插入名稱」。輸入部分名稱篩選，用上下鍵選擇並核對工作表與範圍，按 Enter 插入，或按 Esc 保留原本的草稿與文字選取。空白格會自動補上等號。在公式中會取代選取文字或插入游標位置，回到公式列後再按 Enter 才確認儲存格。一般數值、文字和以等號開頭的純文字不會啟用此操作。清單可分頁搜尋目前工作表可定位的名稱，僅接受以字母或底線開頭且後續為字母、數字、底線或句點的識別字。Agent 可用 `include_names` 讀取名稱並以 `edits` 提交完整公式。

在「常用」按「名稱管理員」或按 Ctrl+F3，可將選取範圍命名。輸入名稱、選擇活頁簿或目前工作表，再確認參照位置。選擇既有名稱時可改寫參照，或以目前選取範圍取代。刪除需要再次確認，引用該名稱的公式可能出現 `#NAME?`。儲存前可用 Ctrl+Z、Ctrl+Y 復原與重做。儲存後沿用工作表結構操作的歷程分界。管理員支援分頁查詢目前工作表可定位的名稱，無法修改名稱文字、作用域、隱藏名稱、外部連結或動態公式。

終端機及 Agent 可在 `sheet_ops` 依序指定名稱動作。既有檔案需附上讀取所得的 `revision`。可先傳給 `read` 或 `spreadsheet_read` 預覽，再以相同操作傳給儲存或另存介面。以下各列為單一操作。

| 操作 | JSON |
| --- | --- |
| 建立活頁簿名稱 | `{"op":"create_name","name":"Revenue","reference":"報表!B2:B10"}` |
| 修改同名參照 | `{"op":"update_name","name":"Revenue","reference":"報表!B2:B20"}` |
| 刪除活頁簿名稱 | `{"op":"delete_name","name":"Revenue"}` |

若名稱只供特定工作表使用，每次操作都要附上 `scope`，其值是從 0 起算的工作表索引。參照必須包含工作表名稱，寫入時會轉為絕對參照。操作不接受任意公式。儲存時會更新一般公式快取，改動名稱後若一般公式無法求值，會移除過期的快取並要求 Excel 重新計算。受保護的活頁簿結構、重複的名稱與版本衝突會阻止整批寫入。

試算表可按 Ctrl+H，輸入新文字後按「全部取代」，或搜尋後按某一列的「取代」改掉該格第一處相符文字。預設涵蓋所有可見工作表，可勾選「只限目前工作表」。隱藏表不參與搜尋和取代。取代以實際輸入內容為準，不會改寫格式化後的顯示文字或計算結果。只有勾選「包含公式」才會取代公式原文。搜尋可顯示僅符合顯示值的項目，此時該筆取代按鈕停用。文字格保留文字型別，替換成等號開頭的字串也不會執行公式。移除整格文字會清空內容。整批可用 Ctrl+Z、Ctrl+Y 復原或重做。

`--spreadsheet read` 和 `spreadsheet_read` 可使用 `{"search":{"query":"舊","replace_all":"新","only_sheet":0}}`。省略 only_sheet 會掃描所有可見工作表。取代預覽會先檢查受保護工作表、合併範圍與表格欄名、總計列和計算欄，遇到禁止寫入的位置會拒絕整批取代。單筆可改用 `{"search":{"query":"舊","replace_one":{"sheet":0,"row":1,"column":2,"text":"新"}}}`。工作表從 0 起算，列、欄從 1 起算。include_formulas 預設為 false。取代預覽不接受 limit 或 cursor。回傳 count 為變更次數，edits 每格一筆，originals 依相同順序列出先前的輸入。確認結果後將原檔的 revision 和 edits 一併交給 save 或 update。預覽包含草稿時須保留其他未修改的草稿。一次最多 2,048 格，受 512 KiB 請求和每格 8,192 個 UTF-8 位元組限制。

文件及簡報的「全部取代」會以目前的搜尋條件掃描整份文件或所有投影片，包含尚未儲存的草稿。結果清單不必先載入全部分頁。替換字串按原樣寫入，留空即刪除。符合項目彼此不重疊，不重複搜尋剛插入的字串。畫面報告實際變更的筆數。Ctrl+Z 或 Ctrl+Y 一次復原或重做整批。遇到符合的唯讀區塊或超出容量時，整批不套用。

本機 CLI 的 `--office read` 和 Agent 的 `office_read` 可用 `{"search":{"query":"舊名稱","replace_all":"新名稱","case_sensitive":true}}` 預覽全部取代，不可同時傳分頁游標或 limit。核對 count 與 edits 後，將讀取已儲存文件得到的 revision 及 edits 一起送交 save 或 update。若搜尋時另傳草稿修改，結果以草稿為基準，不能直接當成原檔修改。每次最多處理 256 個修改區塊、65,536 筆變更，單一區塊不得超過 8,192 個 UTF-8 位元組，送出修改仍受 512 KiB 請求上限約束。

文件及簡報可用 Ctrl+H 或在「尋找」展開「取代」。輸入搜尋字串和新文字，按「尋找」後在目標結果旁按「取代」。留空會刪除該次符合的文字。點選摘要只會定位。修改留在草稿，可以復原或重做。新文字沿用符合範圍第一個字元的格式。

本機 CLI 的 `--office read`、`save`、`update` 和對應 Agent 工具可在一筆修改中使用 `{"part":1,"id":"body/1","before":"甲😀乙","replace":{"start":3,"end":4,"matched":"乙","text":"丙"}}`。保留原檔 revision。從搜尋結果複製 start、end 和 matched，位置使用 UTF-16，從 0 開始且不含 end。before 取自該段完整原文。每個區塊一次傳一筆，省略同層的 text 和 runLengths。若另附 marks，範圍仍以修改後的 Unicode 碼點計算。

三款編輯器都能從「常用 → 尋找」或 Ctrl+F 搜尋目前檔案。輸入文字後按 Enter，每批顯示 32 筆摘要，選取結果會跳至對應段落、投影片或儲存格。搜尋會納入未儲存的文字，預設忽略大小寫。勾選「區分大小寫」可限定英文字母大小寫。文件與簡報的「全字拼寫須相符」要求前後緊鄰的字元都不是 Unicode 字母、數字或底線，連續漢字也視為同一串。試算表的「符合整個儲存格」要求查詢文字與完整顯示值或輸入內容（含公式）相同。試算表搜尋所有可見工作表的顯示值及公式。CLI 與 Agent 的 Office 讀取工具接受 `{"search":{"query":"關鍵字"}}`。可在 search 內加入布林值 `case_sensitive`，文件及簡報另支援 `whole_word`、`ignore_width` 和 `flexible_spaces`，試算表另支援 `whole_cell`，預設均為 false。變更搜尋選項時須捨棄舊游標重新查詢。回應包含 `revision`、`matches` 與 `next_cursor`。繼續搜尋時沿用同一版本、關鍵字與編輯內容，並將游標傳入 `search.cursor`。每批可用 `search.limit` 指定 1 至 100 筆。[Microsoft Word 尋找操作](https://support.microsoft.com/en-gb/word/find-text-in-a-document) · [Microsoft Excel 尋找操作](https://support.microsoft.com/en-us/excel/get-started/find-or-replace-text-and-numbers-on-a-worksheet)

文件與簡報勾選「彈性空白」後，搜尋 `Q1 報告` 可同時找到使用多個空格、全形空格、不換行空格或定位字元分隔的文字。仍須至少一個水平空白，不會跨行比對。查詢與全部取代共用此選項，CLI 和 MCP 可傳入 `{"search":{"query":"Q1 報告","flexible_spaces":true}}`。

文件與簡報勾選「忽略英數符號全半形」後，搜尋 `ABC-123` 也能找到 `ＡＢＣ－１２３` 或 `AＢC-１２3`。比對範圍是可列印的 ASCII 英數、標點、符號與空格及其全形對應字元，不含假名。搜尋結果保留原文，取代只改動命中範圍，替換文字沿用輸入的字形。CLI 與 MCP 的 `office_read` 可傳入 `{"search":{"query":"ABC-123","ignore_width":true}}`。

試算表提供格線、公式列與工作表分頁。點選分頁旁的「＋」可在尾端新增工作表，雙擊分頁名稱或使用「常用」裡的重新命名指令可改名。Shift+F11 也可新增工作表，分頁取得焦點時按 F2 可改名。[Microsoft 工作表操作說明](https://support.microsoft.com/en-gb/excel/get-started/insert-or-delete-a-worksheet)

更名時，活頁簿內的跨表公式、定義名稱及圖表資料來源會更新。公式裡以雙引號寫入的文字（例如傳給 `INDIRECT` 的位址）會保留原文。工作表名稱須符合 Excel 的命名規則。開啟活頁簿結構保護時，新增或改名會顯示錯誤。儲存前可復原或重做分頁操作，儲存後仍可復原最後一次分頁操作之後的儲存格編輯。[Microsoft 工作表命名規則](https://support.microsoft.com/en-us/excel/rename-a-worksheet)

試算表的「常用」提供「向下填滿」（Ctrl+D）、「向右填滿」（Ctrl+R）、「向上填滿」及「向左填滿」。向上以末列為來源，向左以末欄為來源。只選一列時向上取下方資料，只選一欄時向左取右方資料。選取多列後向下填滿會複製首列，選取多欄後向右填滿會複製首欄。單列向下填滿取上方的資料，單欄向右填滿取左方的資料。公式依目的格調整相對參照，空白來源會清空對應內容。此操作填入值或公式，不複製來源的外觀格式。可一次復原及重做。

XLSX 純文字旁若只有注音顯示設定（`phoneticPr`），可修改儲存格。替換文字時不沿用舊的注音顯示設定。若含實際讀音範圍（`rPh`），仍會阻止覆寫，以免遺失讀音。

本機 `--spreadsheet read`、`save`、`update` 及對應 Agent 工具支援 `{"fill":{"sheet":0,"row":1,"column":1,"bottom":5,"right":2,"direction":"down"}}`。範圍包含兩端，最多 2048 格。`direction` 可用 `down`、`right`、`up` 或 `left`。先套用 sheet_ops 與 edits，再從草稿取來源。讀取時以 filled.changes 回傳變動。既有文件須提供 revision。填滿與貼上、搜尋或複製請分次呼叫。

要延伸等差數列，先在同欄的前兩格輸入 10、15，選取包含這兩格的五格範圍，按住 Shift 點「向下填滿」，結果為 10、15、20、25、30。其餘三個方向也適用。多欄或多列各自計算公差，所有變更可以一次復原。一般點擊仍會複製來源值或公式。

CLI 和 MCP 可傳入 `{"fill":{"sheet":0,"row":1,"column":1,"bottom":5,"right":1,"direction":"down","series":true}}`。沿填滿方向至少選三格，起始兩格須為數值常數。公式、文字、空白或超出可保留精度的數值會讓整批操作失敗。既有檔案須先以 `spreadsheet_read` 取得 `revision`。預覽與寫回都要附上這個版本值，先用 `spreadsheet_read` 檢查 `filled.changes`，再用 `spreadsheet_update` 寫回。

在格線上拖曳或按住 Shift 點選另一格可選取矩形。Shift 加方向鍵可跨頁延伸或縮小範圍，Esc 回到單格。Ctrl+C 複製，Ctrl+X 在剪貼簿確認接收後才清除，Delete 清空範圍。剪下與清空都可整批復原。支援 Command 的環境也可使用 Command+C 和 Command+X。在試算表格線間複製內容時，公式會依目的地平移相對參照，保留以 `$` 鎖定的列或欄。剪下、公式列或外部純文字貼上沿用原文。即使已關閉來源活頁簿，本機剪貼簿仍保留該次複製的型別、公式與計算值。跨活頁簿時，未指定工作表的參照以目的分頁為準。其他應用程式和剪貼簿歷史只取得計算結果的 TSV。替換或清空剪貼簿後，舊的公式和型別資料會釋放。桌面文字剪貼簿上限為 16 KiB。

在試算表格線複製儲存格後，按 Ctrl+Shift+V 或選「常用」裡的「只貼上值」，即可貼上複製當下的計算結果。支援 Command 的環境也可按 Command+Shift+V。數字保留計算值，純文字保留前導零或等號。來源空白會清除目標內容。即使複製後修改來源，已複製的結果也不會重算。若剪貼簿已換成其他程式提供的純文字，會依外部 TSV 規則處理。

在「常用」選擇「轉置貼上」，或於 CLI 與 Agent 的貼上請求加入 `"transpose":true`，即可交換列與欄。例如從 D4 貼上兩列三欄會選取 D4:E6。複製時保留原始 `origin`，公式依每格的原位置與新位置平移，絕對參照保持固定。剪下後請使用一般貼上。外部 TSV 可同時指定 `values_only` 與 `transpose`。

從外部貼入純文字時，可用「只貼上值」或 CLI 與 Agent 的 `paste.values_only:true`，且不傳 `origin`。只辨識 TRUE、FALSE 和不超過 15 位數字的標準十進位數，保留前導零、日期、長編號與公式樣式的文字。一般貼上仍可輸入公式。

CLI 與 Agent 在 `copy_range` 指定 `"include_values":true`，會同時收到原始輸入和計算結果。將回傳的 `values.tsv` 與 `values.origin` 分別放入 `paste.tsv` 與 `paste.origin` 即可只貼上值。這個選項不能與 `display:true` 一起使用。一般複製仍由最外層的 `tsv` 和 `origin` 提供。

CLI 的 `--spreadsheet read` 和 Agent 的 `spreadsheet_read` 可指定 `{"copy_range":{"sheet":0,"row":28,"column":12,"bottom":29,"right":13}}`。兩端都包含在內，最多 2048 格。回傳 revision、rows、columns、tsv，未指定顯示模式時另附來源座標 origin。若範圍內含文字，origin.text 會依照從左到右、由上而下的順序記錄從 0 開始的文字格索引。請原樣保留 origin，避免將編號、日期字串或以等號開頭的文字轉成其他型別。將 tsv 和 origin 一起傳入同一活頁簿的 paste 會調整相對參照。例如來源為 D5，原式 `=C5+$B$1+B$1+$B5`，貼至 E6 會變為 `=D6+$B$1+C$1+$B6`。只傳 tsv 時依一般輸入規則解析，不偏移公式。格線內剪下後貼上會保留文字型別與原公式位置參照。其他程式更新剪貼簿後，先前的型別與位置資訊就會失效。傳入未儲存的 edits、sheet_ops 時一併指定來源版本。需要計算結果及顯示格式時，在 copy_range 裡加入 `"display":true`。

在格線選定起點，使用 Ctrl+V、Command+V 或「常用 → 貼上」可貼入矩形表格。Tab 分欄，換行分列。以雙引號包住含 Tab 或換行的欄位，內部雙引號寫兩次。尾端換行不會清空下一列。空欄會清除該格，等號開頭會當作公式。公式列內貼上保留文字。整批操作可一次復原或重做，包含目前畫面外的儲存格。

本機 CLI 的 `--spreadsheet read`、`save`、`update` 及對應 Agent 工具可在請求加入 `{"paste":{"sheet":0,"row":28,"column":12,"tsv":"12\t30\n合計\t=L28+M28"}}`。既有檔案請同時傳入 revision。先處理工作表操作，再套用 edits，最後貼上。讀取時會回傳 pasted 及變動前後的內容，頁面位置由外層 sheet、row、column 控制。每批最多 2048 格，與其他修改合計最多 2048 筆，請求與貼上前後文字大小各限 512 KiB。欄數不一致或範圍超界時整批拒絕。

方向鍵移動，直接打字可取代儲存格內容，F2 編輯，Tab 切換儲存格。IronCalc 在本機解析活頁簿與計算公式。編輯既有檔案時，系統保留來源封裝，更新涉及的儲存格、支援的公式快取及重算設定。測試涵蓋跨工作表公式、日期、樣式、共用字串、內嵌圖表與 Excel 表格。受保護工作表、表格欄名或總計列等不能安全寫回的變更會顯示錯誤。[IronCalc 0.9.1](https://github.com/ironcalc/IronCalc/releases/tag/v0.9.1)

桌面開啟或新增 DOCX、PPTX 時，`--office-ui read … --stdin` 收到空輸入會在同一次 LibreOffice 工作中讀取文字並產生首頁預覽。預覽轉換失敗仍可編輯文字。一般 CLI 及 MCP 仍由請求的 `preview` 決定是否產生預覽。

試算表使用方向鍵或拖曳選取時，只更新加入或離開選區的可見儲存格和列欄標題。翻頁時若資料區尺寸相同，會沿用表格節點，依新座標更新標題和變動的儲存格。凍結窗格仍依目前可見範圍重新定位。

試算表格線支援 Page Up、Page Down 上下移動 28 列，加 Alt 則左右移動 12 欄。按住 Shift 可跨頁擴選。Ctrl 或 Command 搭配 Page Up、Page Down 可切換至上一張或下一張可見工作表。到達邊界會停止。切換工作表與一般翻頁共用原有的八頁快取，版本、工作表、草稿或結構異動都會改變快取鍵。命名範圍與工作表清單沒有改變時，翻頁會沿用選單項目。

試算表沿同一方向翻頁時，最多預讀三頁，共用一次活頁簿解析和公式計算。CLI 的 `--spreadsheet read` 與 MCP 的 `spreadsheet_read` 可傳 `{"row":29,"column":1,"adjacent_pages":[{"row":57,"column":1}]}`。回覆空間不足時只保留放得下的附加頁。編輯器以檔案版本、工作表、草稿和座標區分快照，重新計算或存檔時清除。只有凍結窗格且操作前沒有待寫入的編輯時，預覽通過保護檢查後直接套用檢視，儲存仍寫回原封裝。

Word 與簡報每批預覽只呼叫一次 `pdfinfo`。引擎最多同時繪製並編碼兩頁，整批共用 10 秒的 PDF 繪製時限。若無法建立額外的執行緒，會依序處理。

桌面開啟既有 DOCX 或 PPTX 時，每個視窗用獨立的匿名記憶體檔保留最近一次成功排版的 PDF，最多 16 MiB，另有 64 位元組的校驗資料。純翻頁仍會檢查原檔版本、封裝與內容摘要，並核對草稿和 PDF 摘要。相符時略過 LibreOffice 啟動與排版。若無法取得快取、資料損壞或超過上限，會沿用正常排版流程。新建、換檔、存檔或關閉視窗時釋放快取。一般 CLI 與 MCP 讀取不依賴桌面視窗。

Word 編輯器會在切換段落批次時，沿用已載入的文件，順序預讀最多三批後續段落。首次開檔維持原有讀取範圍。CLI 的 `--office read` 與 MCP 的 `office_read` 可傳 `{"prefetch_blocks":true}`，主批和 `block_batches` 內各批最多 24 段，共用主回覆的版本與檔名。從最後使用的一批取 `next_offset` 接續讀取，值為 `null` 才代表結尾。引擎會依格式密度、時間與回覆容量縮減預讀。預讀只供 DOCX 段落讀取，請與預覽、搜尋、大綱及統計分開呼叫。

簡報編輯器在切換投影片時，若目標頁尚未載入，會沿跳頁方向一併要求最多三張相鄰投影片的可編輯資料。已快取或正在讀取的頁面會略過。若引擎因回覆大小限制省略附加頁，切到該頁時再讀取。側欄縮圖和一般頁面各保留最多八筆，兩者共用原有的字串容量上限，超額時優先移除較早使用的縮圖。文件版本與草稿內容仍納入快取鍵。

快速瀏覽 DOCX 或 PPTX 時，可在 `--office read` 或 `office_read` 的預覽請求加入 `"preview_max_edge":256`。主頁與附加頁會等比例輸出，最長邊可指定 96 至 920 的整數像素。省略時仍使用 920 × 740 的預覽範圍。縮圖能減少繪圖與傳輸量，首次讀取仍需轉換文件。桌面在同一視窗切換輸出尺寸時可沿用同一份 PDF 快取。簡報側欄會先重用完整頁。引擎支援縮圖時，距目前投影片超過三頁的缺頁以 256 像素載入，縮圖與編輯、放映使用不同快取鍵。遠頁純預覽先沿用已知標題或顯示頁碼，開啟編輯後再更新標題。編輯模式仍載入段落與物件，但快取命中時會略過 PDF 匯出。

在允許 `office_read` 的 MCP 連線上，直接呼叫或透過 `agenticos.call` 都能取得圖片。使用絕對路徑 `path`，將 `{"preview":true,"part":1,"page":1,"preview_pages":[2,3]}` 編碼成 `request` 字串。第一個內容區塊提供文字 JSON，每個 `preview.image_index` 都是對應 PNG 在 `content` 陣列中的索引。主頁在前，附加頁依請求順序排列，請以 `preview.page` 確認實際頁碼。原有的 `structuredContent` 和 CLI 回覆仍包含 `preview.png`。未要求預覽的讀取維持純文字回覆。此功能沿用既有工具允許清單。

Word 在連續翻頁時會沿翻頁方向預讀最多三頁，共用一次 PDF 匯出。CLI 和 MCP 的 `office_read` 可指定 `{"preview":true,"part":1,"page":2,"preview_pages":[3,4,5]}`。DOCX 的 `part` 固定為 1，附加頁僅回傳預覽與文件識別資料，文字段落沿用主回覆。超出頁數或容量時略過附加頁。

桌面首次開啟既有 PPTX 且取得視窗快取時，會在同一次 LibreOffice 工作中預讀第 2 到 4 張投影片。回覆保留各頁的文字、物件與預覽，縮圖進入可見範圍時可直接顯示。若某頁缺少、讀取失敗或回覆超出容量，側欄沿用原本的延遲載入流程。修改草稿後用新的快取鍵讀取。

簡報放映優先沿用已讀取的編輯頁。若桌面引擎支援 `pptx_preview_only`，既有簡報放映缺頁時只要求圖片，並將這些回覆和編輯資料分開快取。退出放映後，編輯和縮圖標題仍取自完整頁面。CLI 和 MCP 讀取既有簡報時可傳 `preview_only=true`、`preview=true`、原檔的 `revision` 及相同的 `part` 與 `page`，只取得預覽和識別資料。

簡報排序檢視將可見區域附近的縮圖分批讀取，每批最多四張共用一次開檔與 PDF 匯出。順序放映時可預讀下一頁。CLI 及 MCP 的 `office_read` 也可傳 `{"preview":true,"part":2,"page":2,"preview_pages":[3,4,5]}`。主頁仍在回覆最外層，`preview_pages` 陣列包含其他成功讀取的投影片，依 `part` 核對。額外頁從首段開始，最多三頁且不可重複或包含主頁。超出頁數、無法渲染或超過回覆容量的額外頁會略過，必要時可改為單頁讀取。

縮圖、放映與翻頁共用當前檔案的預覽。快取鍵含版本、頁碼、段落位置、文字、格式與物件草稿。每個編輯器最多保留 8 筆，鍵與回覆合計至多 4194304 個 JavaScript 字串碼元。開啟其他文件或存檔成功即清空。需要重讀時按「預覽」。寫入前仍由後端核對原件版本。

文件與簡報提供頁面預覽、段落、文字方塊及表格文字編輯。簡報可依投影片編號跳頁。修改既有檔案時，系統在暫存副本定點更新對應的 OOXML 文字，並以 LibreOffice 重開核對。存檔前切頁或預覽也使用同一套讀寫流程，原檔會在按下儲存後才更新。無法安全定位的文字或含簽章的修改會回報錯誤。只修改一般段落文字的測試已比對註腳、頁首、註解、母片、圖表與內嵌檔案。LibreOffice 在獨立的本機工作階段載入檔案，停用文件巨集與外部內容更新，使用 Poppler 產生預覽。發行版將內建的 UNO 批次程式載入該次作業的暫存設定檔，在 LibreOffice 程序內列舉文字區塊，減少跨程序呼叫。以本版原始碼建置的安裝程式會在網路可用時補裝所需元件。使用 0612 安裝媒體或從舊版更新時，請依編輯器的提示補裝。元件備妥後可離線使用。[LibreOffice 的 Office 格式支援](https://help.libreoffice.org/latest/en-US/text/shared/guide/ms_import_export_limitations.html)

終端機使用 `agenticos --spreadsheet` 或 `agenticos --office` 搭配 `read 路徑`、`update 原檔 --stdin`、`save 來源 新檔 --stdin`。讀取會傳回目前內容與檔案版本 `revision`。寫回既有檔案須傳入該版本及 `edits`，確認版本後以原子替換儲存。另存時目的檔名須尚未使用。試算表可傳入 `sheet_ops`，例如 `[{"op":"add","name":"預算"},{"op":"rename","sheet":0,"name":"摘要"}]`。每一項可附上在該項操作前的儲存格 `edits`，請求外層的 `edits` 在所有工作表操作完成後套用。讀取草稿、另存或存回原檔共用相同順序。試算表編輯指定 `sheet`、`row`、`column`、`input`，工作表從 0 起算，列與欄從 1 起算。文件與簡報的 `append` 陣列依序在末端新增段落或投影片。每次可新增最多 256 筆，每筆接受最多 8,192 個 UTF-8 位元組的單行文字，空字串可建立空段落或含空白文字方塊的投影片。讀取時可用 `select_last: true` 定位最後一筆，並可預覽、搜尋尚未儲存的新增內容。寫入時先新增，再套用文字修改。文件與簡報編輯指定 `part`、`id`、`before`、`text`，投影片從 1 起算，區塊可依 `next_offset` 分批讀取。要復原原有的混合字元格式，文件與簡報可將讀取時取得的文字及 `runLengths` 一起傳回。試算表可在寫入時傳 `capture_rich: true`，保留回應 `previous_rich` 中對應儲存格的 `rich_runs`，復原時連同該格原本的 `input` 傳回。新增檔案時，來源分別填 `-`、`docx` 或 `pptx`，版本可填 `null`。Agent 可使用 `cli.spreadsheet_read`、`cli.spreadsheet_update`、`cli.spreadsheet_save`，以及對應的 `cli.office_read`、`cli.office_update`、`cli.office_save`。

「應用程式 → 媒體 → 媒體播放」可開啟本機音樂、影片或直接的 HTTP／HTTPS 串流網址，例如 HLS 播放清單。播放音訊時可選擇 72 欄對數柱狀頻譜、即時波形或疊加顯示。新版播放引擎以 30 FPS 為目標，每幀最多回傳 1,600 個依序排列的波形取樣。小視窗以平均振幅繪製反鋸齒曲線，並保留每個畫素欄的峰值。串流缺少時間戳時，以分析支線的取樣時鐘補齊，讓波形和頻譜保持同步。頻譜使用 10 Hz 到 20 kHz 的常數 Q 轉換，依畫格間隔平滑振幅，微弱訊號至少顯示一個畫素。柱狀頻譜預設固定綠色，開啟流動色彩後會在綠、青、藍、紫、橘、黃之間平滑循環。播放器會記住選擇，零振幅時略過流動色彩的重繪，暫停時凍結色彩並顯示靜態圖，最小化或熄屏後暫停傳送動畫資料。播放音樂或影片時可用全螢幕按鈕或 F11 放大，按 Esc 回到原本視窗。全螢幕控制列會在播放一段時間後隱藏，移動滑鼠或點一下可重新顯示。細緻波形與頻譜每幀使用 1,672 位元組，桌面和播放引擎可與原有 320 點、712 位元組的協定搭配使用。[FastFileViewer](https://github.com/VaderChen/FastFileViewer) · [FFmpeg 常數 Q 轉換](https://ffmpeg.org/ffmpeg-filters.html#showcqt) · [FFmpeg 波形濾鏡](https://ffmpeg.org/ffmpeg-filters.html#showwaves) · [mpv 播放器介面](https://mpv.io/manual/stable/)

媒體播放元件由選用的 `agenticos-media` APK 提供，會一併解析 `mpv-libs` 等相依套件。缺少元件時，可在播放器按「安裝」查看等待動畫及進度。從檔案管理員或 `xdg-open` 開啟的檔案會保留在目前播放器，安裝完成後接著播放。桌面與 `sudo agenticos-media --install` 共用同一個簽章驗證流程，優先採用套件媒體，必要時使用發行站台。可用 `agenticos-media --status` 檢查元件，或用 `sudo agenticos-media --remove` 移除。應用程式套件與原始碼分開下載。[Alpine 套件管理手冊](https://docs.alpinelinux.org/user-handbook/0.1a/Working/apk.html)

媒體視窗在前景且畫面可沿用時，同一輪讀到的音訊分析只用最新一幀重畫頻譜與波形，再由 Vulkan 或軟體合成器更新對應區域。系統選單出現、視窗切換或版面變更時採用完整重繪。以 960 × 600 記憶體桌面在 Linux 容器交錯量測，九輪各取 80 幀，畫布更新的 CPU 時間中位數在 ARM64 由 0.446 降至 0.150 毫秒，x64 由 0.611 降至 0.213 毫秒。此量測涵蓋封包處理與原生畫布重繪，Vulkan 合成與實體螢幕刷新另計。Apple M4 Pro 的 Vulkan 合成以兩種架構擷取的畫布核對三種縮放倍率與四種旋轉方向，共 24 組局部與全幅輸出逐畫素一致。

「開啟檔案」可一次勾選多個檔案，播放器依勾選順序播放。開啟「播放佇列」可加入檔案、切換項目或從清單移除，佇列最多 64 項。播放完成會接續下一項，播放視窗關閉時會清空佇列。Ctrl+L 可開關佇列，Ctrl+←／→ 可切換上一個或下一個項目。[Apple Music 播放佇列](https://support.apple.com/guide/music/queue-your-songs-musb1e6d1c76/mac)

佇列開啟時，按 Ctrl+↑ 或 Ctrl+↓ 可移動選取項目，也可使用清單上方的箭頭。重排會保留正在播放的檔案和進度，即使清單中有重複檔名。

本機 Agent 可用 `cli.desktop_media_fullscreen` 查詢目前桌面是否正在全螢幕顯示播放器，回傳 `{"fullscreen":true}` 或 `{"fullscreen":false}`。進入全螢幕需要播放器已就緒、位於前景且沒有開啟選檔視窗。重複指定同一模式會維持原狀。CLI 的 `on` 和 `off` 也可加上 `--json` 讀取切換後的狀態。

```sh
agenticos --media-queue fullscreen on
agenticos --media-queue fullscreen --json
agenticos --media-queue fullscreen off
```

原生播放器可點喇叭或按 M 切換靜音，取消靜音時恢復上次非零音量。上下鍵每次調整 5 個百分點，佇列開啟時保留選曲操作。`agenticos --media-queue volume --json` 查詢音量，傳入 0 到 100、`mute` 或 `unmute` 可設定。Agent 使用 `cli.desktop_media_volume` 和 `cli.media_set_volume`，例如 `{"volume":"37"}`。桌面確認僅表示已接受設定。這些操作不改動系統總音量，Mac 宿主代播會透過 `volume-v1` 同步 AVPlayer 滑桿及靜音狀態。回報攜帶曲目編號與獨立的音量序號，主機回報前查詢會暫時顯示未就緒。舊版宿主和網頁串流不提供此功能。

使用者要求切換時，Agent 可呼叫 `cli.media_set_fullscreen`，傳入 `{"fullscreen":"on"}` 或 `{"fullscreen":"off"}`。只有 `desktop_acknowledged` 為真且回傳狀態符合要求時，才可回報切換成功。無法確認時先用 `cli.desktop_media_fullscreen` 核對，避免重送。腳本可用 `agenticos --media-queue fullscreen set on --json` 取得桌面回覆，`outcome` 分為 `acknowledged`、`rejected`、`not_dispatched` 與 `outcome_unknown`。

Linux 原生播放器的視覺工具列和 CLI 共用音樂顯示偏好。可選 `cover`（封面）、`spectrum`（頻譜）、`waveform`（波形）或 `both`（頻譜與波形）。色彩循環可獨立開關。切換時會保留播放進度，可在開啟播放器前先設定。

```sh
agenticos --media-queue visual both
agenticos --media-queue visual colors on
agenticos --media-queue visual --json
```

唯讀工具 `desktop_media_visual` 與最後一行傳回相同的偏好，例如 `{"visual":"both","colors":true}`。這項查詢不會開啟播放器。即使播放影片或未播放，仍會回傳音樂偏好。桌面鎖定時無法查詢或更改。

若要同時變更模式和色彩循環，可執行 `agenticos --media-queue visual set waveform on --json`。本機 Agent 可呼叫 `cli.media_set_visual`，傳入 `{"visual":"waveform","colors":"on"}`。任一欄可填 `keep` 以保留桌面收到要求當下的值，兩欄都填 `keep` 會被拒絕。桌面先檢查兩欄，再一次套用。

使用 `set` 的 JSON 輸出時，命令成功輸出回覆後會以狀態碼 0 結束。請檢查 `outcome`。只有 `acknowledged` 表示桌面已套用偏好，回覆中會附上完整的 `visual` 和 `colors`。這項確認不保證偏好已寫入磁碟。`rejected` 表示桌面拒絕，`not_dispatched` 表示未送出。若收到 `outcome_unknown`，先用 `visual --json` 核對目前設定，避免重送。

按佇列上的交叉箭頭或 Ctrl+S 可切換隨機播放。開啟時保留目前曲目與進度，以它為第一項，將其餘項目隨機排列。清單顯示順序不變。上一首、下一首和曲終切換共用這份順序，全部重複時沿用相同順序循環。關閉再開啟隨機播放可重新排列。

```sh
agenticos --media-queue shuffle on
agenticos --media-queue shuffle --json
agenticos --media-queue shuffle off
```

唯讀工具 `desktop_media_shuffle` 和 `shuffle --json` 回傳相同資料。例如 `{"shuffle":true,"order":[2,3,1]}` 表示依畫面清單的第 2、3、1 項播放。相同檔名仍各有一個編號。新增曲目會插入目前位置之後，重排清單時，順序中的編號會隨著位置更新。關閉隨機播放會恢復依清單順序切歌。關閉播放器會重設隨機播放開關。

播放本機檔案時，可按佇列右上方的重複按鈕或 Ctrl+R，依序切換「不重複」、「全部重複」和「單曲重複」。全部重複會在首尾循環，只有一項時會自動重播。單曲重複只影響曲終行為，仍能手動切歌。清空清單會保留設定，關閉播放器後回到不重複。串流與未支援曲終通知的舊宿主無法設定此模式。

```sh
agenticos --media-queue repeat all
agenticos --media-queue repeat --json
agenticos --media-queue repeat one
agenticos --media-queue repeat off
```

本機 Agent 可用唯讀工具 `desktop_media_repeat` 查詢，回傳與 `repeat --json` 一致的結果，例如 `{"repeat":"all"}`。模式屬於本機檔案佇列，不代表正在播放的串流會重播。

Linux 桌面使用者可從終端機操作同一份佇列。以下示範先依序加入兩個本機檔案，再把第二項移到第一位。

```sh
agenticos --media-queue append "開場.flac"
agenticos --media-queue append "主題.mkv"
agenticos --media-queue move 2 1
agenticos --media-queue modes set on all --json
agenticos --media-queue --json
agenticos --media-queue audio --json
```

本機 Agent 可用 `cli.media_set_modes` 同時設定隨機和重複播放。例如 `{"shuffle":"keep","repeat":"one"}` 只啟用單曲重複。隨機模式可用 `on` 或 `off`，重複模式可用 `off`、`all` 或 `one`，任一欄可填 `keep` 保留現況。桌面會先檢查兩欄再一起套用。只有 `desktop_acknowledged` 為真才確認成功，狀態不明時請用 `desktop_media_shuffle` 與 `desktop_media_repeat` 查證。

編號從 1 開始。空佇列加入第一項會開始播放。用 `show` 顯示佇列、`play 編號` 指定曲目、`previous` 或 `next` 切歌。在播放清單按「只保留目前項目」或執行 `agenticos --media-queue keep-current` 可移除其他曲目，保留播放進度、隨機及重複設定。清單沒有目前項目時指令會回報失敗。用 `remove 編號` 移除項目、`clear` 清空清單，原始檔案都會保留。指令成功代表桌面接受操作，實際解碼結果由播放器顯示。

Agent 可透過唯讀工具 `desktop_media_queue` 取得與 `--json` 相同的 `items` 檔名陣列和 `current` 目前編號。未選取時 `current` 為 `null`。回覆不含目錄、串流網址或帳號資料。桌面鎖定時拒絕查詢與修改。

原生 Linux 播放器取得焦點後，按空白鍵或 K 可暫停或繼續，播畢時再按可從頭重播。可定位且片長已知的媒體可用左右鍵倒轉或快轉 5 秒，J 和 L 分別倒轉或快轉 10 秒。主鍵盤的 0 至 9 可跳至 0% 至 90%，例如 5 代表一半。編輯串流網址時仍可正常輸入文字與數字。Ctrl+L 仍開關播放佇列。

支援變速的原生引擎會在一般與全螢幕控制列顯示目前倍速。點選倍率依序加快，到 2× 後再點會回到 0.5×。按 `[` 減速、`]` 加速，每次 0.25×，按 `=` 還原 1×。設定只套用於目前播放項目，暫停時也可調整。唯讀工具 `cli.desktop_media_speed` 和 `speed --json` 回傳引擎確認的倍率 `speed`，無法取得時為 `null`。

Agent 使用 `cli.media_set_playback` 並傳入 `{"action":"pause"}` 或 `{"action":"resume"}`，可暫停或繼續原生播放器。這兩個操作可以重複執行，已播畢時不會從頭重播。終端機可用 `agenticos --media-queue pause --json` 或 `agenticos --media-queue resume --json`。回覆為 `observed` 時，`state` 會是 `paused` 或 `playing`。當播放器仍在緩衝或無法確認結果時，先以 `cli.desktop_media_status` 查詢。桌面鎖定時拒絕操作。新版 JSON 控制需要支援操作識別碼的桌面，原本不帶 `--json` 的指令仍可使用舊版協定。

依使用者要求變速時，Agent 可呼叫 `cli.media_set_speed` 並傳入 `{"speed":"1.25"}`。終端機設定倍率加上 `--json` 時會回傳 `outcome`。只有 `observed` 表示已讀到相符的播放倍率，`accepted` 表示桌面已接受但尚未核對成功。`rejected` 表示桌面拒絕，`not_dispatched` 表示未送出，`outcome_unknown` 表示無法確定是否送達。回讀只接受同一次操作的新狀態。換曲、播畢或另一筆播放狀態與倍速指令都會讓先前的識別碼失效。結果不明時請先查詢目前倍速，避免重送指令。

```sh
agenticos --media-queue status --json
agenticos --media-queue pause --json
agenticos --media-queue seek-ms 7000
agenticos --media-queue speed 1.25 --json
agenticos --media-queue speed --json
agenticos --media-queue skip-ms +5000
agenticos --media-queue skip-ms -2000
agenticos --media-queue seek-percent 50
agenticos --media-queue resume
```

`skip-ms` 接受非零整數毫秒，正值往前播放方向跳轉，負值倒轉。新版引擎直接累加連續操作，舊引擎依桌面最近一次收到的進度計算絕對位置，快速連按時可能合併。腳本或 Agent 遇到連線中斷時先查詢進度，避免重送相對跳轉。`seek-percent` 接受 0 至 100 的整數百分比，100 會跳至片尾，可能觸發下一曲。

`status` 與唯讀工具 `desktop_media_status` 共用桌面的最近播放狀態，回傳 `state`、`media`、`position_ms`、`duration_ms` 和 `seekable`。未取得的時間或媒體類型為 `null`。宿主播放器未回報時間軸時顯示 `external`。桌面鎖定時不能查詢或控制。原生播放器的 `toggle` 等同按一次空白鍵，`seek-ms` 指定從開頭算起的毫秒數，超出片長時拒絕。指令送出後可再次查詢狀態確認結果。

Mac App 內嵌播放器播放本機或外接磁碟檔案時，可用 `agenticos --media-queue status --json` 或 `cli.desktop_media_status` 檢查進度。播放器每 0.75 秒取樣一次，狀態或時間改變才回報。播放時鐘連續三次沒有前進時會顯示 `buffering`，手動暫停則顯示 `paused`。時間軸訊息不含檔名或路徑。舊版宿主和網頁串流仍可能顯示 `external`。

Mac App 也支援上述 `pause` 與 `resume` 指令。桌面以曲目編號和指令序號核對回報，換曲後不採用前一首的確認。支援跳轉的 Mac App 會在取得片長後回報 `seekable` 為 `true`。可使用 `seek-ms`、`seek-time`、`seek-percent`、`skip-ms`，或在桌面播放器使用方向鍵、J、L 和主鍵盤數字鍵。按 Ctrl+G 或點擊工具列的時鐘可輸入時間碼。編輯時數字鍵用來輸入時間，按 Enter 後才送出定位指令。相對跳轉以 Mac 播放器當下的位置計算。若上一筆跳轉仍在進行，連按快轉或倒轉會從上一次指定的目標累加。暫停與繼續立即生效，時間軸等最後一次跳轉完成後，再用最新的指令序號回報實際位置。

Mac App 收到目前項目無法播至結尾的通知時，會顯示播放中斷，並向桌面回報 `failed`。桌面會保留最後確認的進度和片長，尚未取得的時間仍為 `null`。失敗後 `seekable` 為 `false`，不會自動切到下一首。若播放佇列仍有目前曲目，可按媒體 Widget 的「重試」重新開啟，從頭播放。若要回到中斷處，請先記下 `position_ms`，重新開啟後等 `seekable` 恢復為 `true` 再跳轉。

要跳到一半，請執行 `agenticos --media-queue seek-percent 50 --json`，或呼叫本機 MCP 工具 `media_seek_percent`，傳入 `{"percent":"50"}`。參數是 0 至 100 的整數字串，請省略百分號與前導零。桌面依送出時同一首曲目的片長計算目標，取整數毫秒。例如片長 216001 毫秒，50% 對應 108000 毫秒。

確認位置後 CLI 回傳 `outcome: "position"`，MCP 回傳 `observed: true`，兩者都包含 `duration_ms`、`position_ms` 與 `state`。跳到 100% 可能直接播畢或換曲，若尚未取得該曲目的位置，請用 `desktop_media_status` 查詢目前狀態，避免重送。舊版桌面可繼續使用原有的 `seek-percent 50`，不提供這項位置確認。

例如要從第 43 秒檢查播放情形，可執行 `agenticos --media-queue seek-ms 43000 --json`，或呼叫 MCP 工具 `media_seek` 並傳入 `{"position_ms":"43000"}`。CLI 的 `outcome` 為 `position` 或 MCP 的 `observed` 為 `true` 時，可讀取實際的 `position_ms` 和 `state`。若只收到 `accepted` 或結果未確認，先以 `desktop_media_status` 查詢，避免重送。

在 macOS 上執行 `sh apple-app/Scripts/long-media-smoke.sh 300 "/Volumes/外接磁碟/測試目錄"`，可在指定的可寫目錄產生五分鐘 MP3 並以原速驗證輸出幀數、波形及時間軸。加上第三個參數 `compressed` 可測試無法預解碼時改用本機 MP3 副本的路徑。測試播放時會將產生的來源檔改名，驗證播放器能持續使用本機副本。長度至少 46 秒時，另檢查第 43 秒前後的時間軸和音訊幀增量。測試結束會清除自建的暫存檔。


原生播放器在播放引擎完成第一次初始化後才回報就緒。空間音訊、指定輸出裝置與系統音訊橋接仍依原順序優先處理。其餘情形若沒有指定 PipeWire 或 PulseAudio 伺服器，執行目錄也沒有對應的通訊端，播放器直接使用 ALSA 預設裝置。執行 `tests/media_transport_smoke.sh` 時可設定 `MEDIA_STARTUP_ROUNDS=20`，檢查反覆開啟、立即暫停與清空佇列。

自動化腳本與本機 Agent 可呼叫 `agenticos --media-queue pause` 暫停、`agenticos --media-queue resume` 繼續。兩者直接指定播放狀態，同一項目重送相同指令不會反轉狀態。請用 `status --json` 確認狀態已更新。若項目已播畢、仍在載入、由宿主播放，或舊版引擎未宣告支援，桌面會拒絕指令。需要從頭重播時可用 `toggle`。

播放含多條音軌的影片時，可點選檔名右方的音軌按鈕或按 A 循環切換。全螢幕時按鈕位於控制列上方。例如 `2/3 · jpn · 6 ch` 表示目前使用三條音軌中的第二條，語言為日文，來源有六個聲道。播放器依解碼器回報更新選取狀態。語言未標示時顯示「–」。

```sh
agenticos --media-queue tracks --json
agenticos --media-queue track 2
```

唯讀工具 `desktop_media_tracks` 與 `tracks --json` 都回傳 `current` 和 `tracks`。清單列出前 32 條音軌的編號、語言代碼和聲道數。編號從 1 起算，沒有選取時 `current` 為 `null`。這項功能需要新版 Linux 桌面與播放元件。純音訊、宿主播放器或尚未收到清單時回傳空陣列。桌面鎖定時無法查詢或切換。

原生 Linux 播放器讀到字幕軌時，會在檔名右側顯示字幕按鈕。全螢幕時，移動滑鼠即可在控制列上方看見按鈕。點選按鈕或按 S 依序切換字幕，最後一條之後關閉字幕，再按一次從第一條開始。按 A 切換音軌會保留字幕選擇。在串流網址欄輸入時，A 和 S 維持文字輸入功能。

```sh
agenticos --media-queue subtitles --json
agenticos --media-queue subtitle 2
agenticos --media-queue subtitle off
```

唯讀工具 `desktop_media_subtitles` 和 `subtitles --json` 共用桌面回報。清單 `tracks` 最多列出 32 條字幕，每條包含從 1 起算的 `index` 和語言代碼 `language`。語言未標示時為 `null`。關閉字幕或沒有選取時 `current` 為 `null`。若沒有字幕或播放元件未回報清單，`tracks` 為空陣列。查詢和切換都需要解鎖桌面。選取結果以解碼器後續回報為準。

播放時可在「音量」的「輸出裝置」頁查看音訊來源、聲道數、取樣率和播放路徑。原生 Linux 播放器讀取選定音軌在重採樣及空間音訊處理前的資料。即使輸出設定為虛擬 7.1，雙聲道檔案仍會顯示 2 ch。暫停時保留資訊，播放結束或關閉時清除。

解鎖桌面後可用 `agenticos --media-queue audio --json` 或唯讀工具 `desktop_media_audio` 查詢 `source`、`channels`、`sample_rate_hz` 和 `route`。無法取得的欄位回傳 `null`。原生播放器的 `hrtf_device` 表示播放時選用了 HRTF 裝置，無法據此確認實體喇叭出聲。桌面與 `agenticos-media` 均需支援音軌資訊封包才會顯示原生音軌資訊，舊版仍可沿用原播放協定。


影片視窗右下的全螢幕圖示、F11 或 Ctrl+F 可切換全螢幕，Esc 可離開。全螢幕會隱藏視窗和狀態列，保持影片比例，移動滑鼠或點觸畫面可顯示暫停、進度及切換項目的控制。離開時恢復原本的視窗配置及播放位置。全螢幕影片沿用原生圖層合成，控制列隱藏時可重用取樣索引並直接換上下一格。[QuickTime Player 播放操作](https://support.apple.com/guide/quicktime-player/-qtp6cee0761b/mac)

在檔案管理員雙擊或按 Enter 開啟 HTML、Markdown、JSON、常見原始碼與媒體。系統解析符號連結後依檔案格式開啟對應程式。文件編輯器會先確認未儲存的變更。編輯器未安裝或 WebView 尚未支援直接開啟時，改用原生文字編輯器。空白鍵仍可快速預覽，影像與壓縮檔沿用檔案管理員內的檢視。

同一桌面帳號可在終端機用 `xdg-open ./報告.md`、`xdg-open ./影片.mp4` 或 `xdg-open .` 開啟本機項目，也接受本機 `file://` 網址。命令列與檔案管理員共用檔案類型規則。HTTP 和 HTTPS 網址會交給內建 Chrome，在同一份設定檔開新分頁。回傳碼 0 表示桌面已接受要求，後續載入由 Chrome 顯示。其他網址或尚未具備網址通道時，可由發行版另裝的 `/usr/bin/xdg-open` 接手。[freedesktop.org 的 xdg-open 手冊](https://portland.freedesktop.org/doc/xdg-open.html)

網址透過 Chrome 工作階段專用的本機通道傳送。原生沙箱使用唯讀掛入的 FIFO，相容客體使用第二個 VirtIO 序列埠。桌面等候工作階段連線後送出，Chrome 在原有設定檔接收開啟要求。沿用圖形桌面的帳號驗證與鎖定規則。[Chromium 工作階段轉交](https://chromium.googlesource.com/chromium/src.git/%2B/master/chrome/browser/process_singleton_posix.cc) · [QEMU 字元裝置](https://www.qemu.org/docs/master/system/invocation.html)

「應用程式 → Spotify」或 `agenticos --spotify` 開啟 Spotify 官方網頁播放器。Agent 可用 `desktop.open_app` 啟動 `media.spotify`。Spotify 與 Netflix 各有應用程式 ID、登入資料和網站存取範圍。Linux 需要含 `streaming-spotify-v1` 的新版瀏覽器套件。兩者共用桌面影音顯示通道，同一時間只顯示一個服務。完整播放仍取決於登入狀態和服務對內嵌引擎的支援。

「應用程式 → Netflix」及 `agenticos --netflix` 會開啟專用影音 WebView。Rust 驗證影音套件、建立權限為 `0700` 的獨立設定目錄，並鎖定同一份設定檔直到工作階段結束。切換 Chrome 與 Netflix 時，桌面會先結束目前使用同一畫面通道的工作階段，再掛載另一份設定檔。Castlabs Electron 的 `WebContentsView` 直接開啟 Netflix 官網，Chromium 沙箱、HTTPS 和服務本身的 DRM 授權流程在同一視窗中運作。影音引擎來自已核對 SHA-256 的 Castlabs 發行檔。 [netflix-linux 的視窗設計](https://github.com/u61d/netflix-linux/blob/v2.3.0/src/main/managers/WindowManager.js) · [Castlabs DRM 文件](https://github.com/castlabs/electron-releases) · [Electron 沙箱](https://www.electronjs.org/docs/latest/tutorial/sandbox)

瀏覽器套件為 Chrome、Spotify 與 Netflix 提供播放用的私有 PulseAudio 混音器。音訊預設以 48 kHz、雙聲道 S16_LE 從隔離環境傳至 Rust 播放程序，原生沙箱使用 FIFO，QEMU 使用專用 VirtIO 埠。新版套件依實際時間推進 FIFO。播放端沿用系統音訊裝置偏好，持續無聲時會釋放裝置，並以有界批次處理音訊。沙箱只接觸播放資料通道，主機的麥克風與音訊服務仍位於隔離範圍外。 [PulseAudio 模組](https://wiki.freedesktop.org/Software/PulseAudio/Documentation/User/Modules/)

瀏覽器音訊橋接器以完整聲道畫格寫入，每批最多 4096 位元組。啟動播放器後第一次寫入受阻，最多等到啟動後一秒。之後遇到壅塞，每批最多等待 10 毫秒，逾時捨棄該批，避免聲音持續落後。正常讀到串流結尾時會先關閉寫端，留給播放器最多一秒播完尾音。這項等待不適用於強制關閉瀏覽器。直接使用 ALSA 的瀏覽器播放路徑會要求 5 毫秒週期與 100 毫秒緩衝，實際值由裝置協商。

開啟系統耳機空間音訊時，新版瀏覽器套件會送出 48 kHz、S16_LE 的 FL、FR、FC、LFE、BL、BR、SL、SR。PulseAudio 依實際時間推進 FIFO 並保留聲道位置。收到 `AOSPCM2` 檔頭後，主機橋接器改成 ALSA 的聲道順序，交給系統的 HRTF 裝置播放。關閉時及較舊的瀏覽器套件沿用雙聲道傳輸。此版 WebView 的 Media Source Extensions 能力查詢接受 AAC-LC，回報不支援 AC-3 與 E-AC-3。 [PulseAudio 聲道混音](https://wiki.freedesktop.org/www/Software/PulseAudio/Notes/11.0/) · [FIFO 計時](https://github.com/pulseaudio/pulseaudio/blob/v17.0/src/modules/module-pipe-sink.c)

Netflix 的《Test Patterns》包含環繞聲道辨識片段。登入播放後，可在「音訊和字幕」確認是否提供標示 5.1 的音軌。Netflix 官方的電腦 5.1 設定以 Windows 10 以上的 Edge 或 Netflix App 為準，串流畫質需設為中、高或自動。實測 AgenticOS 可開啟測試片介紹頁，播放及音軌確認待登入。 [Test Patterns](https://www.netflix.com/tw-en/title/80018499) · [Netflix 5.1 需求](https://help.netflix.com/en/node/110881) · [Netflix 5.1 疑難排解](https://help.netflix.com/zh-tw/node/14163)

Chrome 擴充套件 New Netflix 1080p 以新版 Cadmium 播放器的修改版恢復 `Ctrl+Alt+Shift+B` 串流選單和 `Ctrl+Alt+Shift+D` 播放統計，並讓播放器請求 5.1。自動選擇功能直接操作 Netflix 的音訊與視訊位元率選單。其重新導向規則依賴 `declarativeNetRequest`，這項 API 未列入 Electron 的支援清單。因此試播時分別核對「音訊和字幕」提供的音軌、瀏覽器實際解碼的聲道，以及 HRTF 裝置接到的聲道。 [Chrome 商店](https://chromewebstore.google.com/detail/new-netflix-1080p/mdlbikciddolbenfkgggdegphnhmnfcg) · [擴充套件原始碼](https://github.com/jangxx/netflix-1080p/tree/v1.34.0) · [Electron 擴充套件支援](https://www.electronjs.org/docs/latest/api/extensions)

應用程式可使用 `agenticos-monitor hardware --ui-events` 接收硬體紀錄，以匯流排及裝置 ID 辨識同一台設備。`agenticos-monitor watch <名稱> --ui-events` 逐行送出 `BEGIN`、帶索引的 `R` 紀錄及 `END`，失敗時送出 `ERR`。同一輪查詢內，相同索引代表同一筆讀值。`--json` 可取得完整結果。

P10 實機冷啟動藍牙時，點右上角圖示後可先按搜尋。三輪實際畫面的中位數為 0.27 秒可按搜尋、9.49 秒顯示第一台附近裝置，前版分別是 10.19 秒與 12.03 秒。控制器就緒的中位數是 8.43 秒。沒有配對或連線時，五輪均在關窗後 8.62–9.69 秒回收藍牙客體，待機只留下約 0.33 MiB RSS 的藍牙閘道。

Chrome 與 WebView App 開啟時會顯示經過的分、秒。連上繪圖服務後，視窗會顯示「正在等候第一個畫面」。Chrome 在首張可顯示的內容到齊前，會把收到的矩形直接寫進畫布。這段時間由桌面計時器更新載入動畫，空白畫格不會觸發整個視窗重繪。可以先縮小視窗繼續對話，載入作業會在背景接續。

前景視窗完全蓋住 Chrome 或 WebView 內容時，桌面會略過被遮住的網頁繪製。客體繼續接收畫格與尺寸通知，移開前景視窗即可顯示最新畫面。視窗縮小或內容被另一個不透明視窗完全蓋住時，桌面也會略過這些內容的重繪。以真實畫面資料在 ARM64 與 x64 重播，Chrome 捲動時引發的整桌重繪由 34 次降至零。WebView 的 30 幀包含 20 次變更，整桌重繪由 20 次降至零，30 幀都收到回覆。只要視窗仍部分露出，兩者照原有頻率顯示。P10 以固定網頁畫格測量桌面重繪，七輪各四十幀，Chrome 被遮住時每幀由 6.63 降至 4.61 毫秒，WebView 由 5.35 降至 4.66 毫秒。部分遮擋、圓角露出、重新顯示與遮擋期間縮放等十一個場景，全畫面逐像素比對一致。

Chrome、Netflix 與 Spotify 在拖動視窗邊緣或分割線時共用桌面縮放。放開後才要求瀏覽器重排。切換尺寸期間暫留上一張可顯示的畫布，直到新畫面就緒或關閉連線，避免重現啟動畫面。Chrome 的 APK 封裝會忽略來源壓縮檔的擁有者，讓影音版本檔和映像一樣由 root 管理。

有 Vulkan 整合式 GPU 時，拖曳前景 Chrome 視窗邊緣可將縮放中的瀏覽器畫格交給桌面圖層合成。桌面在接收鎖內取得快照，接收執行緒可繼續改寫下一張畫格。接收端已提供的變動矩形直接換算到桌面座標；原生透明像素依賴瀏覽器底圖時仍重新繪製。放開視窗邊緣、切換到其他程式或熄屏會釋放暫存。Radeon 8060S 與 RTX 4060 Ti 均驗證了兩種路徑產生相同的 Vulkan 像素。以 420 × 258 的固定來源放大到 960 × 572 瀏覽器內容區，Radeon 全畫面合成約由 0.706 毫秒降至 0.692 毫秒，RTX 約由 4.96 毫秒增至 5.20 毫秒。這組計時涵蓋桌面畫布準備、提交和 GPU 讀回；獨立顯示卡和固定尺寸的差分畫格沿用既有路徑，網頁本身的繪圖仍由瀏覽器執行。

介面提供繁體中文、英文、日文與韓文。狀態列顯示目前語言的圖示，中代表繁體中文、EN 代表英文、あ 代表日文、한 代表韓文。點擊圖示開啟語言選單，系統設定與安裝精靈也使用同一個選單。系統使用 SIL Open Font License 的 Noto Sans、Noto Sans TC、Noto Sans JP 與 Noto Sans KR，依語言選擇漢字字形。開發者僅提供舊版雙語 App 標籤時，其他語言會顯示英文。字型來源與校驗值保存在 assets/fonts/noto 目錄。[Google Fonts 字型原始碼](https://github.com/google/fonts/tree/5026800714d07231937d92eb4cceabf06e05d74e/ofl)

原生桌面可直接量字寬和字形外框，文字進入可見範圍時才產生抗鋸齒點陣圖。P10 以繁中系統字串組成長篇 Markdown，開頭可見區域的排版與繪製時間由 35.72 降至 9.58 毫秒，四語捲動共 68 張畫面逐像素一致。關閉螢幕時會釋放字形點陣圖，保留排版資料供喚醒後使用。

封裝唯讀 ext4 映像時，依檔案系統保留的時間精度重建 Fontconfig 快取。ARM64 的 Chrome 客體與 WebView 客體使用系統工具列出字型時，可直接使用映像內的 15 份與 5 份索引。[Fontconfig 的快取時間檢查](https://chromium.googlesource.com/external/fontconfig/+/refs/heads/master/src/fccache.c#819)

Google Chrome 也會讀取自己的字型索引格式。ARM64、x64 安裝包會在建置時啟動隨附的 Chrome 產生索引，再用全新設定檔渲染中英文，驗證索引命中。Chrome 158 的 15 份索引在 P10 客體磁碟占 336 KiB。之後新增使用者字型或更新系統字型時，Chrome 會重新索引有變動的目錄。[Chrome 客體套件建置程式](linux/browser/font-cache/package)

在 P10 的 eMMC 上，以全新設定檔交錯冷啟動四次，同一 HTTP 頁面可操作的時間中位數從 199.30 秒降至 182.30 秒。QEMU 程序的峰值常駐記憶體中位數從 1,586.34 MiB 降至 1,488.71 MiB。首次點擊到網頁畫面更新則從 6.50 秒變為 7.18 秒。

另以正式安裝器和啟動器在 P10 各冷開一次，兩版使用相同的 100 Hz 核心。從啟動、在網址列開啟本機頁面到可操作，由 235.21 降至 219.33 秒。第一次點擊到變色由 2.10 增至 2.55 秒，兩次均能正常關閉並回收客體。

| 圖形介面 | 桌面與 App 的運作方式 |
| --- | --- |
| 原生 2D | 原生元件與 TrueType 字形產生畫面。Vulkan 計算著色器執行圖層合成、狀態列透明混色、縮放、旋轉與面板色彩轉換。無相容 GPU 時原生桌面可使用 CPU 合成。 |
| 系統 WebView | WPE WebKit 執行 HTML、CSS 和 JavaScript。系統傳入文件與觸控、鍵盤事件，接收共享記憶體或 DMA-BUF 畫格。具備 DRM 與 EGL 的平台可匯入 GPU 紋理，P10 的隔離客體提供像素畫格，由板上的 Adreno 完成桌面合成。 |
| Vulkan 3D | App 透過系統提交有深度與頂點色彩的三角形。GPU 使用圖形管線、深度緩衝區與離屏渲染目標。開啟「3D 檢視器」後可點畫面左右兩側旋轉模型。 |

原生 2D 的局部重繪只上傳著色器會取樣的小區塊，涵蓋雙線性插值與狀態列背景混色所需的相鄰像素。著色器沿用整個面板的座標，支援分數倍率與四個旋轉方向。相容的 16、24、32 位元 framebuffer 均可使用 Vulkan 合成。桌面優先以 Linux 的 `memfd_create` 建立繪圖程序的共享緩衝區，舊核心也可使用 `/run` 暫存檔。

簡易模式的光球動畫與滑鼠移動同時發生時，桌面沿用原畫布，分別更新光球、游標原位置與新位置，以及同一幀變動的等待動畫或輸入游標。以 960 × 600 畫布、1200 × 800 面板座標，在 Apple M4 Pro 交錯量測九輪，每輪各 600 幀。CPU 判定更新範圍的中位數由每幀 126.94 降至 0.41 微秒，計時範圍為區域計算及更新歷史畫布。另以 M4 Pro 的 Vulkan 核對兩種光球樣式、三種縮放及四個旋轉方向，共 96 幀，局部更新與全幅參考逐像素相同，合計提交像素約為全幅的 21%。ARM64 與 x64 Linux 在 QEMU 通過 16、24、32 位元記憶體面板測試。

從狀態列的「螢幕」圖示可查看桌面的邏輯解析度、面板輸出解析度、旋轉方向及色彩深度。繪圖卡片顯示 Vulkan 裝置類型及最近一次桌面更新的實際合成路徑。虛擬機會顯示客體可辨識的虛擬 GPU。較早期的 Vulkan 工作者會顯示裝置名稱與未知類型。桌面套件將 `agenticos` 命令放在 `/usr/local/bin`，同一圖形工作階段可直接執行 `agenticos --display-info` 或加上 `--json`。Agent 可呼叫 `cli.desktop_display` 查詢同一份資料。[Linux Framebuffer API](https://docs.kernel.org/fb/api.html) · [Vulkan 裝置類型](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceType.html)

螢幕設定的「目前更新率」優先取自 framebuffer 所屬 DRM 裝置的作用中 CRTC，依像素時脈及掃描總長度計算。取得實體 vblank 時戳時，桌面以該時戳作為繪圖和光球的排程原點。只有模式時，沿用單調時鐘排程，兩種路徑遇到延遲都跳過已錯過的畫格。板級裝置可使用 framebuffer 的時序或 Qualcomm MDSS 的動態更新率。無法取得時序時，設定顯示 `—`，CLI 的 `output.nominal_refresh_hz` 為 `null`，並採 60 Hz 排程。Local_AMD2-2 和 Local_NVidia 的 HDMI 實機均回報 1920 × 1080、60 Hz。AMD 提供 vblank 時戳，RTX 驅動提供作用中模式。測試涵蓋 16、24、32 位元面板和四個旋轉方向。[Linux DRM 使用者介面](https://docs.kernel.org/6.19/gpu/drm-uapi.html)

CLI 與 Agent 查詢提供合成送出耗時，JSON 欄位為 `composition.last_submit_us`。它記錄最近一次有更新的畫面從確認更新範圍、開始合成，到送出或排入提交佇列的時間。畫面掃出及背景提交完成的時間在此區間之外。查詢沿用桌面已取得的資料。

螢幕設定下方的「合成至送出」趨勢圖由左至右顯示最近 120 次有效送出，虛線標示一個標稱更新週期。時間軸按送出順序排列，靜止時不額外取樣。更新率改變時會清空樣本。執行 `agenticos --display-info --json` 或呼叫本機 MCP `cli.desktop_display` 可取得 `composition.submit_history`。其中 `samples` 是樣本數，`p50_us`、`p95_us` 與 `max_us` 以微秒計。百分位數取排序後排名向上取整的樣本。`over_refresh_period` 計算耗時超過一個更新週期的次數，無更新率時為 `null`。沒有有效樣本或使用舊桌面時會省略整份統計。這些資料不能直接換算成螢幕 FPS 或掉幀數。

「WebView · 桌面累計」卡片在螢幕設定的合成趨勢圖下方。可見數、已連接數、使用 DMA-BUF 的連線數及解碼緩衝區容量取自重繪當下。匯入、拒絕、軟體畫格和其中的差分畫格從桌面程序啟動後累計，關閉視窗不會歸零。解碼容量只加總 WebView 接收端持有的前後畫布和色段表，排除引擎、共用圖像、GPU 記憶體及其他程序。

視窗隱藏兩秒後，若 WebView 接收端持有完整且通過驗證的色段表，並且沒有正在解碼的封包，桌面會解除圖層引用，釋放超過 64 KiB 的解碼畫布。背景輪詢不展開畫面。重新顯示、讀取縮圖或收到下一張軟體畫格時，先從色段表還原畫布，再處理差分。

Chrome 的 RFB 畫面及沒有色段表的 WebView 軟體畫面需要保留原始像素，供下一張差分畫格使用。視窗隱藏兩秒後，桌面會分段處理超過 64 KiB 的畫布，每次最多處理 128 KiB。每 16 個像素檢查一次純色及與前一列重複的內容。相同底色可跨越文字及圖片重用。整段同色時，顏色存放在畫布外的固定欄位，可歸還整段。其餘區段能歸還至少四分之一時，才在原地收納資料，並以 `MADV_DONTNEED` 釋放完全落在畫布內的整頁。系統拒絕時立即還原該段。接收中的畫格和 GPU 直接匯入的 DMA-BUF 不參與此流程。顯示、讀取縮圖或處理下一批像素前，先在原位完整還原。

「顯示設定」的 WebView 和瀏覽器卡片各有一列「背景畫布回收」，顯示當下已歸還的容量、背景原始畫布總容量和回收比例。窄窗僅列回收量和比例。沒有這類畫布時顯示「—」。背景畫布只包含接收端隱藏的原始像素緩衝區，排除以色段保存的影像和 GPU 匯入的畫面。

| 查詢內容 | CLI | 本機 MCP，參數均為 `{}` |
| --- | --- | --- |
| 同一秒的兩類畫面 | `agenticos --render-performance --json` | `desktop_render_performance` |
| 瀏覽器 | `agenticos --browser-performance --json` | `desktop_browser_performance` |
| WebView 與本機對話 | `agenticos --webview-performance --json` | `desktop_webview_performance` |

支援第三版取樣協定時，`hidden_canvas_bytes_start`、`hidden_canvas_bytes_end` 為起訖的背景原始畫布總容量，`reclaimed_canvas_bytes_start`、`reclaimed_canvas_bytes_end` 為當時已歸還且尚未還原的頁面位元組數。視窗恢復後兩者都可能減少。舊版桌面不提供這些欄位。瀏覽器的 `frame_buffer_bytes_end` 與 WebView 的 `decode_buffer_bytes_end` 已扣除歸還的頁面。虛擬位址範圍維持原大小，程序的整體常駐記憶體及顯存須另行量測。

在 NVIDIA 與 AMD2-2 以 `tests/browser_framebuffer_smoke.c --chrome-motion` 和 `tests/webview_receive_smoke.c --live-idle` 推進閒置時鐘。1188 × 650 的 Chrome 動畫畫面從歸還 2,732,032 提升至 2,981,888 位元組，原始容量 3,088,800 位元組。960 × 600 的 WebView 漸層畫面維持歸還 2,150,400 / 2,304,000 位元組。兩站還原及後續局部更新均逐像素一致。以上為特定畫面實測，雜訊畫面可能完全不回收。

以 `tests/idle_canvas_smoke.c` 對照同一張 924 × 652 的工具效能頁面，透過 `mincore` 核對三台的回收量都從 1,982,464 提高到 2,109,440 位元組，原始容量 2,409,792 位元組。舊版為 build 1700 的實作，新版為同色區塊重用與整段回收。每組執行 11 次，各版本在兩台 x86 主機交錯測試六組，在 P10 以 SSH 獨立執行兩組。下表為各組中位數再取中位數，單位為毫秒。執行緒 CPU 時間不含分段之間的等待、排程、合成與螢幕更新。

| 站台 | 舊版背景處理 | 新版背景處理 | 舊版還原 | 新版還原 |
| --- | ---: | ---: | ---: | ---: |
| NVIDIA | 0.533 | 0.174 | 0.161 | 0.179 |
| AMD2-2 | 0.832 | 0.254 | 0.258 | 0.294 |
| P10 | 7.760 | 2.368 | 1.931 | 1.889 |

「顯示設定」底部的 GPU 按鈕可直達顯示卡區塊，再按一次回到頂端。Page Up 和 Page Down 可逐頁瀏覽。桌面只在對應卡片進入可見範圍時查詢 WebView、瀏覽器與顯示卡統計，穩定時每秒取樣一次，讀值未變就不額外要求重繪。顯示卡區塊分列瀏覽器、Xvnc、WebView 應用及本機對話的 DRM 節點。執行 `agenticos --gpu-clients --json` 或呼叫本機 MCP `desktop_gpu_clients`（參數 `{}`）可查詢相同資料。背景取樣只追蹤桌面啟動的工作階段，CLI 結果快取一秒。每列依序顯示 RSS 與其中的匿名記憶體估計量，單位為 MiB，括號內為成功取樣的程序數。窄視窗會把用量移至下一行。CLI 與 MCP 的 `rss_processes` 為程序數，`rss_bytes` 為 Linux 回報的常駐頁數乘上系統頁面大小後的加總，`rss_anon_bytes` 則從同一份 [Linux statm](https://man7.org/linux/man-pages/man5/proc_pid_statm.5.html) 的常駐頁數扣除檔案及共享記憶體頁後換算。沒有樣本時兩者均為 `null`。這是估計值，共享頁面可能重複計入，無法據此判斷顯示記憶體用量。每類的 `attached` 表示工作階段存在，`nodes` 列出觀察到的繪圖裝置，`partial` 表示取樣不完整。開啟裝置不代表 GPU 正在忙碌，空清單也無法證明採用軟體繪圖。MCP 工作範本 `gpu-clients` 可搭配瀏覽器狀態及 WebView 畫格計數一起判讀。

「顯示設定」的「繪圖引擎」列顯示最近區間的每秒引擎時間（ms/s）及累計時間（ms）。多引擎並行時每秒可超過 1000 ms。背景取樣只檢查工作階段樹下開啟的 renderD 描述符，依程序類別、節點及 `drm-client-id` 去重，累加 `drm-engine-*` 的奈秒計數，不納入容量欄位。每次最多讀取 256 份 fdinfo，每份最多 256 行。關閉程序會移除其計數，多個引擎可能同時工作，因此總量不能直接換算為 GPU 使用率。不同類別可能共用客戶端，請勿將各類相加。

`agenticos --gpu-clients --json` 與本機 MCP `desktop_gpu_clients` 在各角色的 `engine_times` 列出節點名稱 `node`、回報客戶端數 `reporting_clients`、累計時間 `engine_time_ns` 和資料不完整標記 `partial`。沒有可辨識客戶端或驅動未提供計數器時，時間為 `null`，介面顯示「—」。實際讀到零時顯示 0.00 ms。部分樣本可用時顯示讀到的加總和省略號。新版通道另附 `engine_ms_per_second` 和 `interval_ms`。取樣相隔 1 至 5 秒、同一工作階段在該節點的回報客戶端集合一致、資料完整性標記相同且個別累計值都沒有倒退時，才計算區間平均值。兩次都只能讀到部分計數器時，速率只代表有回報的客戶端，仍顯示省略號並標記 `partial`。其他情況兩欄為 `null`。舊版桌面依通道版本只提供累計值或節點與記憶體。

若未開啟監控頁面，可連續執行 `agenticos --gpu-clients`，中間等兩秒。桌面快取一秒內的讀數，查詢不會啟動持續輪詢。

在已解鎖的 Linux 桌面執行 `agenticos --webview-performance --json`，或透過本機 MCP 呼叫 `desktop_webview_performance`，參數為 `{}`。兩次查詢間隔一秒，由 CLI 等待。以 `elapsed_ms` 為實際間隔，欄位結尾為 `_start`、`_end` 的值分別是開始和結束時的快照。其餘計數取兩次差值。原始、色段及差分畫格互斥，`unchanged_cpu_frames` 是其中未觸發像素更新的畫格數。軟體傳輸量 `cpu_payload_bytes` 排除協定表頭、控制訊息和 DMA-BUF 描述資訊。`dma_rejections` 只計接收端拒絕的 DMA-BUF 畫格。靜止時匯入次數可能為零，不能單靠此值判定硬體加速是否啟用。Chrome 的 RFB 通道請使用 `agenticos --browser-performance --json` 或 `desktop_browser_performance`。兩者均不量測螢幕 FPS。

`agenticos --display-info --json` 和 `cli.desktop_display` 的 `composition.last_frame_work` 會列出最近一次更新的區域數、寫入面板的像素數及成功的 Vulkan 工作程序請求數。一起提交的區域只計一次請求。`vulkan_input_bytes` 與 `vulkan_output_bytes` 是桌面與工作程序之間的共享畫格大小，批次包含對齊空間。若部分區域成功後改由軟體補畫全幅，會保留已完成的 Vulkan 請求，面板範圍則以全幅計算。欄位由既有畫格提交累計，查詢時可直接讀取。

外部圖層改變尺寸時，桌面會重用上一幀的比對緩衝區。擴充容量時最多預留八分之一，且不超過 1 MiB。縮小後若多出的容量超過目前預留量的兩倍，就按實際尺寸重新配置。關閉圖層立即釋放。若預留空間配置失敗，會改用實際尺寸重試。

在 ARM64 主機的 1280 × 800 合成前測試中，圖層寬度固定為 1280，高度由 512 逐列增加至 572 再縮回。交錯量測十一輪，每輪 120 幀。暖機後的圖層歷史配置從每輪 120 次降至 1 次。只有下緣變動時，每幀來源比對時間的中位數從 180.82 降至 127.73 微秒。同時改變第一個像素時從 171.18 降至 168.82 微秒。固定尺寸只改一點時，前後均約 123 微秒。這些數據只涵蓋桌面來源比對與更新範圍計算，不含 GPU 執行或面板顯示。

切換 Vulkan、色彩濾鏡或面板模式需要整屏重繪時，桌面直接同步來源歷史，供下一幀的局部更新使用。邏輯解析度相同時，會沿用畫素配置與未變動列的圖層索引。ARM64 主機在 1280 × 800 桌面交錯量測十一輪，每輪 96 幀。保留外部圖層並交替旋轉面板時，來源準備時間中位數由每幀 130.77 降至 86.73 微秒，畫素歷史配置由每輪 96 次降至 0 次。量測範圍為 CPU 同步來源歷史，GPU 合成與面板送顯另計。

同尺寸且保留外部圖層時，歷史同步會先比對每組 16 列。局部改動只複製每列從第一個到最後一個差異像素，並在變更涉及圖層引用時重建該列索引。若整組首尾和中點都已改變，則整組複製。沒有外部圖層時仍沿用整組複製。

下表為 ARM64 主機的 1440 × 900 合成前測試，右半部使用外部圖層，左半部為原生畫面。每版交錯量測 11 輪，每輪 96 幀，取每輪平均時間的中位數。複製量由另一輪計數取得，只計算寫入畫面歷史的像素資料。未計入 GPU 合成、面板送顯或一般局部重繪。

| 變動範圍 | 原同步時間 | 新同步時間 | 原複製量 | 新複製量 |
| --- | ---: | ---: | ---: | ---: |
| 每 16 列改一個原生像素 | 301.51 µs | 166.29 µs | 5,184,000 B | 228 B |
| 每列改一個原生像素 | 388.22 µs | 217.06 µs | 5,184,000 B | 3,600 B |
| 全部像素改變 | 393.21 µs | 399.08 µs | 5,184,000 B | 5,184,000 B |

Chrome、WebView 和原生視窗共用同一套 Vulkan 合成器。來源與輸出緩衝區的綁定會在大小和範圍相同的畫格間重用。分段讀回各自保存綁定，釋放緩衝區時同步清除舊紀錄。Apple M4 Pro 上交錯比對了 48 張測試畫格，涵蓋外部圖層、局部更新、旋轉與回收後重繪，前後的像素雜湊相同。[Vulkan 描述元更新規格](https://docs.vulkan.org/refpages/latest/refpages/source/vkUpdateDescriptorSets.html)

軟體合成期間可在「螢幕」視窗的繪圖卡片點選「重試 Vulkan」，或於桌面帳號執行 `agenticos --display-info --retry`。桌面會立即在背景重新嘗試，並持續用軟體繪圖直到工作程序就緒。加上 `--json` 可取得 `started`、`starting`、`active` 或 `unavailable`。`started` 代表已提出重試，可用 `agenticos --display-info --json` 確認最後的合成狀態。

單區塊合成的 Vulkan 描述元會沿用緩衝區已配置的容量，並受裝置的儲存緩衝區範圍上限約束。著色器依實際矩形裁切，分段讀回和多區塊批次各自使用對應的輸出範圍。用變動尺寸的區塊交錯量測十一輪，每輪 120 幀，暖機後的描述元重寫由 120 次降至 0 次。Apple M4 Pro 命令錄製中位數由每幀 0.417 降至 0.183 微秒，RTX 4060 Ti 的合成往返前後約 0.16 毫秒。兩台 GPU 與 ARM64 llvmpipe 各核對 312 張畫面，涵蓋全幅、局部、四個旋轉方向與三種色彩格式，前後逐像素一致。[Vulkan 描述元範圍規格](https://docs.vulkan.org/refpages/latest/refpages/source/VkWriteDescriptorSet.html)

視窗連續放大時，Vulkan 來源和讀回緩衝區會留出少量容量供後續畫格重用。每個緩衝區最多多配置 256 KiB，首次配置和縮小回收以實際用量為準。若預留容量配置失敗，會清除該次資源並用當幀所需大小重試。大於 1 MiB 的主緩衝區仍在閒置時釋放。[Vulkan 記憶體配置指南](https://docs.vulkan.org/guide/latest/memory_allocation.html)

用 48 張連續放大的畫面交錯測量，原尺寸合成的配置次數由 96 降到 14，兩倍放大並旋轉 90° 由 96 降到 16。Apple M4 Pro 測九輪，每輪平均耗時的中位數分別由 0.828 降到 0.505 毫秒、由 0.873 降到 0.517 毫秒。RTX 4060 Ti 測七輪，分別由 1.823 降到 1.712 毫秒、由 23.271 降到 23.029 毫秒。兩組畫面在放大到最後一幀時，來源與讀回緩衝區合計容量分別多 245.4 KiB 和 43.3 KiB。兩款 GPU 與 ARM64 llvmpipe 各核對 96 張畫面，涵蓋半透明狀態列及 RGB、RGBA 外部圖層，前後逐像素一致。計時涵蓋 Vulkan 配置、上傳、合成與讀回，實體面板刷新另計。P10 專用服務完成交叉編譯和封裝檢查。

大型 Chrome 或 WebView 視窗局部更新時，桌面會檢查圖層像素是否適合連續讀取，再決定送出需要的區域或交給 GPU 解析整個圖層。P10 的 Adreno 506 更新 868 × 492 的視窗內容，實測傳輸量由 4,012,224 降至 1,730,048 位元組。十一輪交錯測量中，提交到 GPU 回覆的中位數由 45.23 降至 41.21 毫秒。視窗部分被遮住時由 45.45 降至 43.20 毫秒。

原生桌面大範圍重繪時，列索引可確認取樣範圍有沒有用到外部圖層。若重繪橫跨畫布，且擴張後的取樣範圍最多佔畫布高度的四分之三，便可只上傳連續的來源列。以 1280 × 800 桌面重繪 520 列、外部圖層位於下方 200 列的場景為例，Vulkan 的輸入由 5,120,000 降至 2,667,520 位元組。Apple M4 Pro 交錯測量九輪，每輪 40 幀，上傳、合成與讀回的中位數在原方向由 0.397 降至 0.365 毫秒，旋轉 90° 由 0.397 降至 0.361 毫秒。兩個方向前後逐像素一致。若插值或狀態列背景仍會取樣圖層，桌面會繼續傳送所需的圖層資料。

完整畫面與局部更新可沿用列索引，略過取樣範圍用不到的外部圖層尾端，並保留原本的圖層索引。完全遮住時只上傳原生畫布。1280 × 800 全幅合成的來源資料在完全遮住時由 8,192,000 降至 4,096,000 位元組，僅頂端 200 列可見時降至 5,263,360 位元組。Apple M4 Pro 離屏 Vulkan 交錯量測九輪，每輪各 48 幀。從工作程序上傳到取得像素，兩個場景的中位數分別由 0.999 降至 0.752 毫秒、0.916 降至 0.773 毫秒。ARM64 與 x64 的 Linux llvmpipe 各通過遮擋、旋轉、透明狀態列與圖層索引的逐像素核對。軟體 Vulkan 的往返時間有升有降，其中 x64 的 200 列場景由 15.72 增至 18.36 毫秒。

對只取樣外部圖層後段的大型區塊，工作程序可公告支援圖層起點。桌面會略過最早取樣位置之前未使用的完整區塊，以每 65,536 個圖層像素為單位。來源索引維持原值，由 Vulkan 著色器依起點取樣。舊工作程序沿用既有的上傳方式。

以 960 × 600 桌面與縮放的 RGBA 圖層測試，單次輸入由 2,679,044 降至 1,892,612 位元組，省下 768 KiB。Apple M4 Pro 離屏交錯量測九輪，每輪各 24 幀。上傳、合成與讀回的中位數在原尺寸由 310 降至 257 微秒，旋轉 90° 並放大兩倍時由 833 降至 787 微秒，純原生像素場景維持約 230 微秒。ARM64 與 x64 Linux 的 llvmpipe 以新舊工作程序核對四個方向、兩種縮放、色序、狀態列背景與索引邊界，輸出逐像素一致。P10 專用程式已通過交叉編譯。

需要將合成結果讀回給桌面時，Vulkan 服務依更新範圍使用 64 或 128 KiB 的輔助緩衝區，閒置後即釋放。以內建計算機從按住「7」到顯示 7 的畫面在 P10 重播，三塊變更區的合成回覆中位數由 2.748 降至 2.403 毫秒。若待機回收後須重繪大型視窗，桌面可在 GPU 工作期間預先配置共享輸出頁，同一視窗的回覆中位數由 38.581 降至 35.517 毫秒。

支援緊密輸出的 Vulkan 工作程序在讀回時將 16、24 位元面板的結果直接寫入共享畫格，每個像素分別占 2、3 個位元組。桌面可按面板列距直接複製，輸出資料量比原本少 50% 與 25%。全幅、局部與批次合成都支援這種格式。若桌面需自行調色，或工作程序未公告支援，仍接收 32 位元畫格。

24 位元面板的像素收整一次處理 16 個像素。ARM64 使用 NEON，支援 SSSE3 的 x64 使用位元組重排指令。較短的區塊、末段像素及缺少 SSSE3 的 x64 沿用原有的逐組寫入。Vulkan 讀回與桌面轉存共用同一套實作，直接寫入既有緩衝區。[Arm NEON Intrinsics](https://developer.arm.com/documentation/101028/0009/Advanced-SIMD--Neon--intrinsics) · [Intel PSHUFB 指令規格](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1707)

在 M4 Pro 上以 1200 × 1920 畫格及未對齊的輸出起點交錯測量。取三次各十一輪量測的中位數，ARM64 的像素收整由每幀 0.200 降至 0.124 毫秒，x64 轉譯執行由 0.455 降至 0.295 毫秒。計時範圍為像素收整。M4 Pro 的 Vulkan 全幅與批次輸出，以及 ARM64 和 x64 Linux 虛擬機的四方向合成均通過逐像素比對。另以缺少 SSSE3 的 x64 虛擬 CPU 驗證相容路徑。

Apple M4 Pro 以 1200 × 1920 畫面交錯測量十一輪，每輪 24 幀。從提交 Vulkan 合成到寫入記憶體面板，16 位元中位數由 0.950 降至 0.864 毫秒，24 位元由 1.065 增至 1.077 毫秒。每幀的共享輸出分別從 9,216,000 位元組降至 4,608,000 與 6,912,000 位元組。

兩個各 132 × 132 像素的更新原本超過 256 KiB 必須分開提交，改用 16 或 24 位元輸出後可一次合成。Apple M4 Pro、ARM64 與 x64 Linux 虛擬機核對四個旋轉方向、全幅、局部與批次，結果逐像素一致。M4 Pro 也通過分段讀回及新舊版本交叉測試。

一次需複製至少 4 MiB 的 GPU 畫格，且能使用兩個 CPU 核心時，桌面與既有的送顯執行緒可同時複製不同的像素列。先前在 P10 的 32 位元面板上，整頁寫入時間由 4.47 降至 3.42 毫秒，大視窗由 3.35 降至 2.54 毫秒。大視窗兩個執行緒的合計 CPU 時間由 3.33 增至 5.04 毫秒。小區域沿用單執行緒。

面板依各軸放大兩倍或四倍、更新區域含較多可見輪廓時，桌面可把原生圖示、圓角等輪廓的四象限色值與畫格一起送給 Vulkan。新版繪圖服務支援在同一次提交內完成一個區塊或多個區塊的合成與反鋸齒。桌面直接將輪廓資料寫入現有的共用輸入緩衝區。32、24、16 位元面板沿用同一組色頻規則。每個區塊分別判斷能否交給 GPU。輪廓較少、超過批次容量或工作程序較舊時，桌面仍能補畫輪廓。[Vulkan 同步規格](https://docs.vulkan.org/spec/latest/chapters/synchronization.html)

同一批局部更新的來源矩形重疊時，若合併能減少實際取樣像素及對齊後的容量，桌面與支援此功能的 Vulkan 工作程序會共用來源。每個區塊各自保有輸出範圍，帶有反鋸齒輪廓資料的區塊沿用獨立來源。ARM64 和 x64 llvmpipe 以四個相鄰狀態列區塊核對，來源由 41,216 降至 36,608 位元組。另一組兩倍縮放測試的輸入與輸出合計由 263,424 降至 259,072 位元組，可在 256 KiB 批次容量內由四次提交合為一次。四個旋轉方向、整數及分數縮放、外部圖層與色彩濾鏡的輸出均與全幅合成逐像素一致。

桌面端判斷局部更新能否共用來源時，沿用已計算的縮放座標與緩衝區位移，並略過互不相交的來源矩形。在 Apple M4 Pro 交錯量測 11 輪，每輪各 25 萬批。四個分散區塊的 CPU 配置時間中位數由 72.25 降至 44.80 奈秒，四個相鄰區塊由 91.66 降至 65.83 奈秒。計時範圍為座標換算、配置及核對。x64 與 ARM64 Linux 虛擬機所得的批次配置和修改前一致。Apple M4 Pro 的 Vulkan 測試另核對 96 批畫素與全幅合成一致。

一批有多個區塊需要反鋸齒時，Vulkan 先完成各區塊的底圖，再用一次管線同步後補畫輪廓。從每區一次改為整批一次，底圖與輪廓仍依序寫入各自的輸出範圍。以四個分散區塊交錯測量九輪，每輪 64 幀，Apple M4 Pro 的上傳、合成及讀回中位數在兩倍縮放由 302.30 降至 252.61 微秒，四倍縮放由 381.78 降至 331.89 微秒。96 組前後畫面逐像素一致，涵蓋四種旋轉、三種色彩格式，以及 0、1、2 或 4 個帶輪廓的區塊。實體面板刷新另計。[Vulkan 管線同步](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdPipelineBarrier.html)

ARM64 與 x64 各以 Linux 6.18.66 虛擬機的 llvmpipe 核對同一組 96 幀，也通過共享頁、反鋸齒批次和緩衝區同步煙霧測試。虛擬機測試延長等待時間以容納軟體渲染。P10 的 Adreno 工作程序已完成交叉編譯。

小範圍反鋸齒沿用 8 × 8 輪廓圖塊索引，只走訪與更新區相交的圖塊。輪廓順序、游標遮擋與原始像素核對一致。Apple M4 Pro 交錯測量十一輪，使用 960 × 600 邏輯畫面與六個 96 × 56 更新區域。每區輪廓走訪與取色的 CPU 時間中位數由 2.944 降至 1.199 微秒，各區的輪廓位置與色值一致。

Radeon 8060S、RTX 4060 Ti 及 ARM64 llvmpipe 各驗證 24 組批次反鋸齒畫格。涵蓋四種旋轉、兩倍與四倍縮放、邊緣裁切、半透明狀態列、外部圖層和三種色彩格式，結果與逐區 Vulkan 合成逐像素一致。兩個 107 × 95 的更新區域各做四輪交錯量測、每輪 100 幀。從合成到寫入記憶體面板，Radeon 的中位數為 CPU 補畫 52.48、Vulkan 51.85 微秒，RTX 分別為 858.03、819.37 微秒。實體面板刷新另計。兩台 x64 實機也驗證了新舊桌面和繪圖服務交叉使用。P10 的 Adreno 工作程序已完成交叉編譯，實體平板尚待驗證。

Apple M4 Pro、Local_NVidia 的 RTX 4060 Ti 與 ARM64 Linux 的 llvmpipe 各核對 72 組全幅、局部與單畫素更新。四種旋轉、三種面板色彩格式、外部圖層與半透明狀態列的輪廓輸出均逐像素一致。M4 Pro 另以同一張 2,304,000 像素畫面核對單段與分段讀回。P10 專用 Adreno 工作程序已完成 ARM64 Android 交叉編譯。

在 1200 × 1920 的記憶體面板交錯測量九輪，每輪各 16 幀。輪廓色值事先備妥，計時涵蓋 Vulkan 合成、讀回及寫入記憶體面板。M4 Pro 在 1,536 個輪廓時，CPU 補畫與 Vulkan 補畫分別為 0.730 與 0.780 毫秒，在 12,000 個輪廓時則為 0.760 與 0.734 毫秒。RTX 4060 Ti 的兩種路徑在受測密度下皆約 107 毫秒。實體螢幕的刷新另計。

同一列有多處變動時，桌面先檢查中點和兩側四分點。變動跨度至少 256 像素時，若仍未找到空隙，會再檢查四個區段的中點。探測只用來定位，略過的區段仍須完整核對像素、圖層引用與光球動畫。最多保留四條更新帶。原始畫布在列中點或起點已有變化時，可直接進入邊界比對，省去一次整列掃描。

GPU 回讀路徑優先使用批次提交。若沒有任何區塊能以批次送出，且變更覆蓋包圍框至少 75%，每省一次提交額外補畫不超過 262,144 像素，則合併為一塊。這項取捨以少量額外搬移換取較少的 GPU 等候。放大鏡、DMA、直接掃描輸出及已有部分批次完成時，保留原有區域。

在 Apple M4 Pro 上使用 1440 × 900 測試畫面，兩側同時更新，中央或偏側保留一條靜止區。每版交錯量測六輪，每輪暖機 7 幀、計時 120 幀，取各輪平均耗時的中位數。時間包含更新區域比對、像素搬移、Metal 合成與寫回。測試直接呼叫 Apple App 的 Metal 合成器與區域計算函式，批次上限為 512 KiB，不含跨程序傳輸、視窗事件與實體面板刷新。每幀均與完整畫面逐像素核對。

| 更新高度 | 靜止區起點與寬度（像素） | 原版（微秒） | 調整後（微秒） |
| --- | --- | ---: | ---: |
| 700 | 全列變動 | 617.1 | 606.6 |
| 700 | 580、280 | 820.0 | 536.8 |
| 700 | 416、234 | 583.3 | 542.3 |
| 700 | 790、234 | 574.2 | 541.8 |
| 700 | 96、208 | 595.7 | 536.4 |
| 700 | 1136、208 | 576.3 | 544.9 |
| 46 | 416、234 | 281.5 | 272.8 |
| 46 | 790、234 | 282.9 | 279.4 |

高度 46 像素的兩組測試可在一次批次內完成，實際更新面積由 66,240 降至 55,476 像素。小幅計時差異會受主機負載影響。

在 Apple M4 Pro 以 1440 × 900 畫面測試，每條移動帶為 16 × 700 像素。三輪交錯測量，每輪暖機 6 幀後取 120 幀平均，再取三輪中位數。四條移動帶的更新面積從每幀 582,400 降到 44,800 像素。包含比對、來源搬移、Metal 合成與輸出寫回，耗時由 735.8 降到 368.6 微秒。三條由 557.0 降到 339.8 微秒，兩條由 352.8 變成 353.7 微秒。這是合成測試，不含螢幕呈現或觸控延遲。

原生視窗更新時，桌面會成批比對連續相同的像素；同一列有兩處變動時，只寫回兩側變動區段。P10 開啟設定視窗時，判定更新區域由 3.64 降至 2.74 毫秒，從判定到 Adreno 回傳畫面由 65.38 降至 64.65 毫秒。移動設定視窗的兩段計時分別由 3.61 降至 2.79、74.65 降至 73.93 毫秒。開啟、移動與狀態列更新的局部合成皆與完整畫面逐像素一致。

桌面連續兩秒沒有提交 GPU 畫格時會回收共享緩衝區的實體頁面。熄屏成功後也會釋放前一幀與外部圖層的比對資料，喚醒時重新繪製整張面板。P10 的 1200 × 1920 含圖層測試中，共享畫格由 13,824,000 位元組降至零，下一次 26 × 35 像素的局部更新使用 8 KiB。重新繪製的局部畫面、整張面板和 3D 模型都與回收前逐像素一致。若回收後立即需要全幅畫面，桌面可在 GPU 運算期間預先配置 tmpfs 的輸出頁。P10 七輪交錯測量，保留共享頁時全幅需 49.82 毫秒，回收後為 59.13 毫秒。96 × 56 的局部更新分別為 2.00 及 2.10 毫秒。

3D 繪製完成並讀回後，Vulkan 保留離屏色彩和深度緩衝區兩秒。若這段期間只有桌面、游標或光球繼續繪製，期限到後會在下一次 2D 合成前釋放這兩個緩衝區，3D 管線仍可重用。需要重新繪製 3D 時會重建緩衝區，已顯示的畫面由桌面保留。[Vulkan Framebuffer 生命週期](https://docs.vulkan.org/refpages/latest/refpages/source/vkDestroyFramebuffer.html)

以 1280 × 800 的 3D 畫面接續單區塊與批次桌面更新，Apple M4 Pro 的兩個 Vulkan 配置合計從 6,520,832 位元組降至零，ARM64 與 x64 Linux 6.18.66 的 llvmpipe 均從 6,144,000 位元組降至零。兩種更新方式的 2D 像素與回收後再次繪製的 3D 像素均一致。數值為驅動程式回報的離屏配置大小。

熄屏時也回收邏輯桌面畫布的實體頁面。畫布採用獨立的匿名映射，喚醒後會在原位重繪。P10 ARM64 與 Local_NVidia x64 上以記憶體面板執行煙霧測試，960 × 600 畫布的常駐頁在熄屏前、熄屏期間和重繪後分別占 2,306,048、0 和 2,306,048 位元組。每台涵蓋 16、24、32 位元色彩與四種旋轉，並核對喚醒後的像素與軟體繪圖回退。

連續播放光球或只更新小區域時，桌面每 60 次繪圖請求檢查近期使用的共享範圍。主迴圈每次最多回收 1 MiB，以免一次清理整張舊畫面造成停頓。P10 先顯示含圖層的全幅畫面，再連續更新 150 次。26 × 35 的局部更新由 13.18 MiB 降至 8 KiB，光球更新由 13.18 MiB 降至 272 KiB。分批清理的兩個場景中，最慢一次分別為 0.68 及 0.70 毫秒。

原生狀態列重畫時，桌面只計算一次半透明底色，再繪製時鐘與狀態圖示。以正式編譯旗標在 P10 交錯測量七輪，960 像素寬的狀態列繪製時間由 1.799 降到 0.431 毫秒，1280 像素寬由 2.283 降到 0.454 毫秒。視窗和按鈕的圓角沿圓邊計算每列 8 × 8 取樣遮罩。繪製同一畫面的 84 個按鈕底板，由 3.064 降到 2.724 毫秒。半徑 1 至 93 像素的受測遮罩均與原版一致。

時鐘、電量、音量或 Wi-Fi 訊號只有狀態列的顯示需要更新時，桌面沿用原畫布和視窗輪廓，只重新繪製狀態列，並將變動的矩形交給現有的 Vulkan 或軟體合成器。若同一幀也要更新詳細視窗，或局部視窗重繪已在狀態列之後加入輪廓，則重新繪製整個桌面。局部更新仍會納入游標與同一幀的動畫。

在 ARM64 與 x64 Linux QEMU，以 llvmpipe 重播 960 × 600 桌面、兩倍放大及狀態列上的游標移動。局部與整桌重繪在 0° 和 90° 的面板輸出逐像素一致。交錯採樣七輪，每輪 30 幀，桌面主執行緒的每幀 CPU 時間中位數在 ARM64 由 6.67 降至 1.25 毫秒，旋轉 90° 時由 11.03 降至 2.34 毫秒。x64 分別由 16.98 降至 3.14 毫秒、13.83 降至 2.50 毫秒。這次量測使用虛擬機與記憶體面板。

時鐘、網路訊號、音量與電量再依各自的位置限縮重畫範圍。以 960 像素寬的狀態列為例，只有時鐘變動時，像素改寫與比對的範圍由 26,880 縮至 1,792 個邏輯像素。四項同時變動時，範圍為 5,152 個邏輯像素。桌面保留其他圖示的反鋸齒輪廓，並把實際變動交給合成器。

在 Linux 6.18.66 QEMU，以 960 × 600 桌面與兩倍放大交錯採樣七輪，每輪 80 幀。下表為 0° 時桌面主執行緒每幀 CPU 耗時的中位數，涵蓋狀態列繪製、輪廓比對及更新範圍判定。

| 更新情境 | ARM64 | x64 |
| --- | ---: | ---: |
| 只有時鐘 | 644.02 → 35.58 µs | 1120.12 → 37.85 µs |
| 時鐘、網路、音量及電量 | 730.65 → 183.70 µs | 1193.28 → 270.71 µs |

ARM64 與 x64 的驗證涵蓋 320 至 1920 像素寬、兩種色序、透明混色、反鋸齒及畫布各列尾端的填補資料。從 ARM64 擷取上述兩種更新情境，並在 Apple M4 Pro 以 Vulkan 離屏合成，0°、90°、180° 與 270° 的局部更新結果均與全幅合成逐像素一致。

繪製原生視窗的陰影與外框時，桌面略過會被視窗底色完全覆蓋的中央區域。P10 交錯重播六輪，Chrome 視窗可見時，原生視窗繪製由每幀 4.04 降至 2.97 毫秒，WebView 視窗由 4.66 降至 3.58 毫秒。另一個視窗蓋住內容時，兩者分別由 4.52 降至 2.22、4.57 降至 2.27 毫秒。這些數值只計算原生桌面的視窗繪製。ARM64 和 x64 各核對了 11 個場景的 2× 反鋸齒，四個象限的色值皆與原版一致。另以相同的 Adreno 服務拖動設定視窗，從桌面開始重繪到 GPU 回傳，兩個工作階段的每幀中位數分別由 78.49 降至 77.81、78.61 降至 77.88 毫秒。

圖示快取只儲存有筆畫的像素及其 8 × 8 取樣，音量與電量會依實際出現的四種及十四種外形重用。P10 連續模擬音量及電量更新時，快取新建次數由 695 降到 29 次，每次整列繪製的 CPU 時間由 3.436 降到 0.484 毫秒，測試程序的常駐記憶體由 2,004 降到 628 KiB。使用固定狀態重繪時，CPU 時間由 0.437 降到 0.408 毫秒。

兩軸都是偶數整倍放大時，16、24、32 位元面板都會顯示原生圖示與視窗圓角的四象限反鋸齒。桌面會依更新面積和輪廓筆數，選擇直接查詢小區域或掃描輪廓清單。P10 在系統設定畫面重繪 26 × 35 的游標區域時，這段輪廓處理由 65.36 降至 3.02 微秒，全幅由 2.091 降至 1.481 毫秒。桌面也會辨識平均色相同但象限不同的輪廓。P10 在固定設定頁要求完整重畫時，使用四個色值一起比對後，輪廓快照與比對由 2.147 降至 1.803 毫秒，暫存於該幀釋放。

在同一份桌面比較板上既有的 Adreno Vulkan 服務與桌面 APK 內的工作程序，設定頁全幅從提交到寫完記憶體面板由 179.95 降到 34.48 毫秒，35 × 39 圖示區域由 1.75 降到 0.38 毫秒。兩個服務的六張合成輸出逐位元組一致。ARM64 桌面套件經安裝精靈或 OTA 安裝時，會依裝置識別選用通過核對的 P10 專用服務。

P10 的 Adreno 506 工作程序會先最佳化合成著色器，再交給原廠 Vulkan 驅動編譯。這可避開該驅動建立合成管線時的錯誤。實機的工作程序握手量到約 8.9 秒。板級工作程序可在背景初始化最多 20 秒，桌面先用軟體繪製，收到就緒通知後切換到 Vulkan。

在 P10 拖動 512 × 420 的系統設定視窗，兩倍縮放管線暖機後，GPU 合成與讀回中位數由 67.99 降至 11.35 毫秒。含桌面重繪與寫回記憶體面板則由 80.95 降至 24.30 毫秒。桌面在第一次提交兩倍縮放畫面前就開始背景編譯專用管線，準備好後自動切換。這些計時止於記憶體面板，實體螢幕的刷新另計。

原生字形依列混色，共用裁切與色序計算，保留半透明狀態列和底圖既有的反鋸齒。在相同 Vulkan 服務上，P10 拖動設定視窗的桌面重繪 CPU 時間由 4.97 降至 4.33 毫秒，Markdown 翻頁則由 6.02 降至 4.88 毫秒。70 張測試畫面的邏輯桌面與合成輸出均逐像素一致。

桌面的共用單行與多行輸入元件會在繪製時記錄文字位置。滑鼠移到快速搜尋、字元表、剪貼簿歷程、工具目錄、對話草稿和計算機算式等文字區域時顯示 I 形指標。移過欄位不會切換焦點，視窗遮擋與內容裁切也會限制指標的作用範圍。視窗拖曳和邊緣縮放期間沿用操作中的形狀。

只有游標移動時，桌面更新其原位置和新位置。視窗拖曳或外部圖層同時改畫時，合成器會一併判定內容變化。在 P10 的 Adreno 506 上，從一般滑鼠移動到合成結果寫入記憶體面板，由 6.80 降至 2.59 毫秒。隱藏游標時移動觸點，由 2.55 降至 0.16 毫秒。

WebView 與原生 3D 視窗小幅更新時，桌面只送出該區域引用的圖層像素。P10 的 Adreno 506 在 870 × 466 圖層上重繪 36 × 64 的面板區域，合成輸入由 1,624,400 降至 5,440 位元組。兩版各量 160 幀，平均合成時間由 3.11 降至 1.23 毫秒，輸出像素一致。這項計時涵蓋桌面向 Vulkan 送出資料直到取得結果。新版也會解析較大局部區域的外部圖層索引。在 P10 更新 570 × 330 視窗時，提交的來源資料由 2,381,296 降至 759,616 位元組，合成與讀回由 16.89 降至 11.73 毫秒。含零散圖層像素的場景由 16.47 降至 13.06 毫秒。

桌面會記錄每一列可見的外部圖層範圍，視窗更新時據此決定要送給 Vulkan 的區域。在 P10 的 960 × 600 邏輯桌面更新圖層上的 24 × 24 像素，從判定重繪範圍到 Adreno 回傳合成畫面的時間由 15.36 降至 8.39 毫秒，同時更新狀態列時由 60.75 降至 53.39 毫秒。兩個情境都在同一個 GPU 工作階段交錯測量七輪，每輪八對畫面，逐幀核對重繪範圍與全部回傳像素。面板放大顯示時，桌面也會略過更新區域外的反鋸齒輪廓。四個旋轉方向共 220 組測試的輸出逐位元組相同。

局部寫入落在舊圖層範圍外，且寫入的像素沒有新增圖層引用時，桌面會沿用該列的索引資料。視窗移動時，桌面以四像素為一組找出圖層首尾，並逐一核對區間是否連續。遮擋、重複或重排的索引仍會計算實際上下界。以 960 × 600 邏輯桌面及 1200 × 1920 面板座標交錯量測 11 輪，每輪 54 幀。游標在圖層外移動時，CPU 判定重繪範圍的中位數在 ARM64 Linux 由 72.15 降至 39.49 微秒，在 Local_NVidia x64 由 30.98 降至 18.69 微秒。移動含連續圖層的視窗時，分別由 809.68 降至 253.48、287.15 降至 89.79 微秒。重繪區域與原版一致。計時止於 CPU 的重繪判定。

含零散索引的場景在 ARM64 由 798.59 降至 406.52 微秒，在 x64 由 222.41 降至 151.39 微秒。RTX 4060 Ti 與 ARM64 llvmpipe 各有 24 組 Vulkan 局部與全幅畫面逐像素一致。P10 專用繪圖程序完成交叉編譯與封裝檢查。

桌面重新計算不連續的圖層索引時，可透過向量指令同時比對多個像素。以 960 × 600 桌面和 1200 × 1920 的旋轉面板座標交錯重播 11 輪，每輪 110 幀。上層視窗移動並遮住 WebView 中央時，每幀 CPU 判定重繪範圍的中位數在 OrbStack ARM64 Linux 由 205.97 降至 155.21 微秒，在 OrbStack x64 轉譯環境由 220.76 降至 174.99 微秒。四種場景均逐幀核對重繪區域、圖層索引與來源像素。計時止於 CPU 的重繪判定。

縮放圖層的索引可能重複或跳號。桌面分段驗證索引由小到大後，用二分搜尋縮小可能變更的欄位，並依局部區塊的末端裁切 Vulkan 上傳。視窗遮擋或索引重排時沿用逐像素比對。索引資料沿用原有的列大小。在 960 × 600 畫布與 1200 × 1920 面板座標交錯量測九輪，每輪 112 幀。Local_NVidia 的拖曳情境由 136.60 降至 92.27 微秒，放大與縮小圖層的局部變更分別由 1.34 降至 1.11、1.33 降至 1.10 微秒。OrbStack ARM64 的拖曳中位數前後均約 119 微秒。這些時間涵蓋 CPU 判定重繪區域。RTX 4060 Ti 的 NVK 與 ARM64 的 llvmpipe 分別核對四個旋轉方向，局部 Vulkan 輸出與全幅參考逐像素一致。

局部畫格送往 Vulkan 前會沿用桌面變更比對已驗證的圖層索引。連續索引可直接讀取來源色值，圖層外的像素可整段複製。遇到未驗證的索引順序時仍逐列核對。以 744 × 376 的 RGB 區域交錯量測 11 輪，每輪各 160 幀，CPU 準備傳輸資料的時間中位數在 ARM64 Linux 由 33.74 降至 16.35 微秒，在 Local_NVidia x64 由 33.33 降至 15.77 微秒。相同區域的 RGBA 場景分別由 35.23 降至 16.80、46.27 降至 27.32 微秒。視窗遮擋使索引不連續時，耗時前後相近。RTX 4060 Ti 與 ARM64 llvmpipe 各核對 24 組旋轉、縮放與圖層場景，局部和全幅結果逐像素相同。此計時涵蓋整理來源像素，GPU 運算及面板更新另計。

送出縮放圖層前，桌面會沿用已驗證的索引順序。像素索引重複或跳號時，只讀取局部更新區域內的有效索引，並成段複製圖層外的像素。在 900 × 376 區域交錯量測九輪，每輪各 120 次。RGB 放大及縮小場景的 CPU 準備時間中位數，在 ARM64 Linux 分別由 177.49 降至 99.04、178.31 降至 98.33 微秒，在 Local_NVidia x64 由 167.72 降至 72.15、166.01 降至 74.38 微秒。連續索引的耗時前後相近，RGB 和 RGBA 的傳輸資料均逐位元組一致。這組量測止於 CPU 準備資料。

游標或等待動畫局部重繪時，合成器會依畫布回報的圖層版本重用 WebView 與 3D 視窗的像素快照。收到新圖層、尺寸或色序改變時會重新比對，畫格寫回原緩衝區也會更新版本。以 960 × 600 桌面、780 × 410 圖層交錯量測 11 輪，每輪 112 幀。游標在圖層外移動時，CPU 判定重繪範圍的中位數在 ARM64 Linux 由 39.95 降至 1.92 微秒，在 Local_NVidia x64 由 19.56 降至 1.43 微秒。游標在圖層內移動時，分別由 55.78 降至 23.93、34.23 降至 15.76 微秒。每 16 幀更新一次圖層時，分別由 64.61 降至 26.58、35.69 降至 18.29 微秒。兩種架構各核對 448 幀的重繪範圍及全部面板像素，輸出一致。

WebView 的中央文件捲動時，若兩側固定區合計至少占四分之一列，接收端會嘗試以單一跨列矩形同步。取樣只用來排除不適合的畫格，所有列間空隙都比對相同後才會略過。Chrome 和 WebView 共用的圖層歷史也會檢查版本、範圍與分區成本。執行 `tests/webview_full_benchmark.c` 可比較固定側欄、窄捲軸及整面更新。以 960 × 600 畫布捲動中央 640 × 584 區域為例，歷史同步範圍由 560,320 降為 373,760 像素。

2026 年 12 月 18 日在兩站以相同的 x86-64 測試程式固定單一 CPU 核心，交錯執行修改前後版本各四輪，每個情境取 12 筆量測的中位數。每筆重播 180 幀，計時範圍涵蓋原始畫格變更偵測、可見範圍判定和歷史同步，未計入網路傳輸及顯示延遲。

| 站台 | 中央寬 320 像素（微秒／幀） | 中央寬 640 像素（微秒／幀） | 整面更新（微秒／幀） |
| --- | ---: | ---: | ---: |
| AMD2-2 | 118.57 → 73.73 | 124.57 → 74.04 | 38.84 → 38.22 |
| NVIDIA | 110.93 → 68.00 | 124.14 → 67.75 | 35.42 → 35.07 |

兩站各用 `tests/webview_receive_smoke.c --live-pane` 比對 12 幀，確認每幀均能重建完整畫面。另用 `tests/board_webview_smoke.py` 經 Vulkan 匯入 DMA-BUF，19 路圍棋連續 20 手，從點擊到讀回棋子的中位數分別為 16.90、16.85 毫秒。

WebView 圖層的來源像素連續時，桌面能成段比對。P10 在同一個 Adreno 工作階段交錯測量七輪，更新相距較遠的兩個角落時，從判定變更到 GPU 回傳由 11.90 降至 6.33 毫秒。原生視窗遮住中央時由 11.05 降至 7.20 毫秒，僅更新 24 × 24 像素時由 7.92 降至 7.68 毫秒。四個場景的局部合成都與 1200 × 1920 全幅參考畫面逐像素相同，完全遮住時沒有提交 GPU 繪圖命令。這組計時使用記憶體面板，實體螢幕掃描另計。

相距較遠的更新可拆成最多四個矩形。合成器會依外接範圍評估合併，並在所有區域繪製完成後一次提交面板。在同一台 P10 交錯測試單一矩形與多矩形，狀態列和視窗同時更新時，每幀從 GPU 讀回的像素由 386,428 降至 3,424，合成時間由 52.17 降至 10.13 毫秒。同一列的左右兩端更新由 39.27 降至 10.17 毫秒。五種場景各比較 42 對完整畫面，所有像素一致。計時涵蓋變更判定到 GPU 回傳。整張桌面變動時，兩版均約 225 毫秒。

細長更新區相交時，桌面以合併後多畫的像素數決定是否合併。逐列掃描也會累計外接矩形中未變更的像素，避免一條細邊把整段更新延伸到整張畫面。合成器在四個互不重疊的區塊上限內，保留相交區域需要實際重繪的部分。

以 960 × 600 桌面重播橫向與直向更新相交的畫面，原尺寸提交的像素由 576,000 降至 45,488，兩倍縮放由 2,304,000 降至 177,024。ARM64 原生與 x64 轉譯環境均以 Vulkan llvmpipe 驗證四個旋轉方向，局部更新後的整張畫面與全幅合成逐像素一致。面板提交測試也覆蓋 16、24 及 32 位元色深。

支援批次的 Vulkan 工作程序會將兩至四個小矩形放進一次提交，等候一次 fence 後一併回傳。標準批次的輸入、輸出合計上限為 256 KiB。Local_NVidia 的 RTX 4060 Ti（NVK）交錯測量六輪，每輪各 32 幀，從桌面送出到取得結果，兩區塊由 237 降至 214 微秒，四區塊由 528 降至 436 微秒。x64 實機與 ARM64 的 llvmpipe 各驗證 24 組旋轉、縮放及圖層場景，局部輸出與全幅逐像素相同。`0.26.1204 build 0444` 的 P10 OTA 沿用裝置既有的板級 Vulkan 工作程序，新的 Adreno 工作程序待實機驗證。[Vulkan 儲存緩衝區的位移限制](https://docs.vulkan.org/refpages/latest/refpages/source/VkDescriptorBufferInfo.html)

若整組超過工作程序支援的上限，桌面會先將合計 128 KiB 以內的小區域一起提交，其餘逐一合成。批次回傳的畫素會在下一次提交前寫入面板緩衝區。交錯測量七輪，每輪各 32 幀，原尺寸的一大三小區域從四次提交降至兩次。從桌面送出到取得結果的中位數，RTX 4060 Ti 由 145.2 降至 91.7 微秒，ARM64 的 llvmpipe 由 422.4 降至 321.9 微秒。90° 旋轉、兩倍縮放且含外部圖層時，RTX 4060 Ti 兩版的中位數為 3.49 與 3.51 毫秒。逐像素比對涵蓋混合批次、維持逐區提交的中型區域，以及較舊的工作程序。面板測試另外確認小區域寫入後，若大型區域合成失敗，軟體回退會重畫整張面板。

桌面與工作程序完成能力交握後，可將原本需要分開送出的中型區域合為一次提交，整批上限為 512 KiB。若工作程序拒絕擴充批次，桌面沿用標準批次與逐區提交。以兩個區域、90° 旋轉在 Apple M4 Pro 上交錯量測兩次，每次 11 輪、每輪各 96 幀。原尺寸的像素準備、合成與讀回中位數分別由 379 降至 217 微秒、由 855 降至 494 微秒。兩倍縮放的中位數分別由 877 降至 442 微秒、由 847 降至 436 微秒。每個場景由兩次 GPU 提交減至一次，輸出逐像素一致。計時使用本機 MoltenVK，Linux IPC 與面板刷新另計。[Vulkan fence 等候](https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitForFences.html)

ARM64 與 x64 Linux 的 llvmpipe 驗證涵蓋四種旋轉、外部圖層、反鋸齒、24 位元輸出、色彩調整與舊版工作程序。也核對了超過上限的拆分，以及擴充配置失敗後仍可使用標準批次的行為。虛擬機測試延長著色器編譯的等候時間。P10 與 x64 實機的效能待測。

同一批區域只綁定一次 Vulkan 運算管線，並將畫面與光球參數合成一次 128 位元組的推送常數寫入。這項整併讓四區塊由四次管線綁定與八次常數寫入降為一次綁定與四次寫入。以兩倍縮放、90° 旋轉的四區塊交錯測量 12 輪，每輪 128 幀，RTX 4060 Ti 的 CPU 命令錄製中位數由 5.93 降至 5.88 微秒，Apple M4 Pro 由 0.41 降至 0.30 微秒，ARM64 llvmpipe 由 0.37 降至 0.25 微秒。三個環境各核對 72 組前後畫素，Apple M4 Pro 也核對了單段與分段讀回的 2,304,000 個像素。[Vulkan 管線綁定](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBindPipeline.html)

批次現在也只綁定一次儲存緩衝區。各區塊將來源和目的位移放入既有推送常數，沿用已配置的來源與輸出容量。相鄰區塊仍可共用來源，各自寫入獨立的輸出範圍。原本按區塊配置的描述元池已移除。[Vulkan 描述元綁定](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBindDescriptorSets.html) · [Vulkan 推送常數](https://docs.vulkan.org/guide/latest/push_constants.html)

Apple M4 Pro 每個場景交錯測量 12 輪、每輪 128 幀。四個更新區塊的 CPU 命令錄製中位數，在原尺寸由 0.359 降至 0.289 微秒，在兩倍縮放及 90° 旋轉由 0.371 降至 0.285 微秒。合成及讀回的完整往返分別為 168.250 與 168.793 微秒、175.141 與 174.820 微秒。新舊版的 72 組批次輸出逐像素一致。P10 的工作程序已完成交叉編譯及 SPIR-V 驗證，實體 Adreno 耗時待測。

在離線 QEMU 的 ARM64 與 x64 Linux，以 llvmpipe 核對一般批次、共用來源、反鋸齒、旋轉及外部圖層。閒置回收後改變區塊數量與順序，再切換批次與單區塊，輸出與全幅合成逐像素一致。兩種架構各通過 864 組輪廓與色彩調整的逐像素比對，以及描述元重用與緩衝區重建測試。模擬測試延長等待時間，以容納首次編譯著色器的成本。

游標和等待動畫提供已改寫的矩形。外部圖層與光球維持同一畫格時，變更偵測會跳過這些矩形以外的列。使用 960 × 600 邏輯畫布交錯量測七輪，每輪 2,100 幀，兩個分離的 26 × 35 更新區域在 ARM64 的每幀 CPU 時間中位數由 2.38 降至 1.24 微秒，在 OrbStack 的 x64 執行環境由 3.19 降至 1.93 微秒。另以變動的外部圖層、光球、旋轉和空白更新核對完整掃描與局部掃描的結果。

視窗外框從長橫邊轉入窄側邊時，若新區段寬度至多為原來的一半且縮短至少 32 個邏輯像素，先結束上一段，再由矩形合併程序按面積決定是否接回。這能減少外框內部背景的重繪，維持每幀最多四個區塊。

以本機 Metal 在 1440 × 900 畫布合成移動外框，新舊版交錯各六輪，每輪暖機六幀後量測 120 幀，逐幀比對 RGB。下表列出移動時的代表幀更新面積，以及每輪平均耗時的中位數。耗時包含變更偵測、資料複製、合成和讀回，未包含顯示器呈現或遠端傳輸。

| 合成場景 | 更新像素（原版 → 新版） | 微秒（原版 → 新版） |
| --- | ---: | ---: |
| 1120 × 640，6 像素外框斜移 | 27,952 → 25,740 | 561 → 559 |
| 同尺寸，僅上邊與左邊斜移 | 15,154 → 12,926 | 552 → 495 |
| 同尺寸，12 像素外框斜移 | 49,674 → 46,392 | 615 → 560 |
| 540 × 640，6 像素外框水平移動 | 10,240 → 10,240 | 490 → 511 |

水平移動未減少更新面積，本輪耗時略增。不同場景的計時波動較大，上述結果僅適用於合成測試。

同一列有多個已標記的改寫矩形時，桌面逐塊比對，並保留雙線性取樣與半透明狀態列需要的邊界。以 960 × 600 桌面旋轉 90° 並放大兩倍的場景，依 Vulkan 區塊計算每幀上傳與讀回的畫素資料，三處分散變動由 554,752 降至 45,760 位元組，四處由 385,376 降至 53,312 位元組。OrbStack 的 ARM64 與 x64 分別交錯量測七輪，每輪各 64,000 幀。三處變動的 CPU 判定時間中位數在 ARM64 由 10.75 降至 6.29 微秒，在 x64 由 18.04 降至 13.27 微秒。單處變動的中位數差距低於 0.1 微秒。計時涵蓋變更判定與歷史畫素更新，Vulkan 執行和面板刷新另計。

ARM64 與 x64 的 Vulkan 軟體實作 llvmpipe 各核對 16 組畫面。測試涵蓋四種旋轉、整數與分數縮放、半透明狀態列與外部圖層，批次更新後的整張畫面與全幅合成逐像素一致。

瀏覽器圖層與光球畫格維持時，旁邊的原生視窗重繪只在像素有變動的區段檢查圖層引用。兩處變動之間若已確認相同，該區段也能沿用索引。以 960 × 600 畫布交錯量測九輪，每輪各 220 幀，瀏覽器左側的原生更新在 x64 實機由 72.43 降至 56.49 微秒，在 ARM64 Linux 由 133.56 降至 109.16 微秒。右側更新分別由 72.63 降至 54.86、128.44 降至 98.45 微秒。完全相同的畫格在 x64 為 34.49 與 34.37 微秒，在 ARM64 為 71.94 與 75.05 微秒。計時涵蓋 CPU 的變更判定及歷史像素更新。RTX 4060 Ti 與 ARM64 llvmpipe 各核對 16 組連續畫格，涵蓋四種旋轉和新增、變更、移除圖層引用，局部 Vulkan 輸出與全幅合成逐像素一致。

橫跨邏輯畫布的局部更新沒有外部圖層時，可直接複製連續的來源列。可省下至少四分之一來源畫素的全寬區塊，即使超過畫布的一半也可使用區塊合成。以 960 × 600 邏輯畫布、90° 旋轉和兩倍縮放重播，送給 Vulkan 的來源資料由 2,304,000 降至 1,355,520 位元組。交錯量測七輪，每輪 18 幀的往返時間中位數在 ARM64 llvmpipe 由 29.00 降至 25.53 毫秒，x64 llvmpipe 由 50.80 降至 50.67 毫秒。Local_NVidia 的 RTX 4060 Ti 在 Linux 6.18.66 實測，候選工作程序前後為 61.09 與 60.95 毫秒，既有工作程序為 61.09 與 60.97 毫秒。測試核對了四種旋轉下的來源大小，所有輸出都與全幅參考畫面逐像素一致。

大型原生局部更新也可逐列上傳裁切後的來源。包含插值和狀態列取樣邊界後，只要省下至少四分之一來源像素，便可使用 Vulkan 區塊合成。以 960 × 600 畫布的寬視窗更新為例，來源上傳從 2,304,000 降至 1,425,676 位元組。Apple M4 Pro 交錯量測九輪，每輪 24 幀，記憶體內打包至畫面讀回的中位數在原尺寸由 0.799 降至 0.709 毫秒，在 1280 × 800 由 2.558 降至 2.089 毫秒。90° 旋轉並放大兩倍的同一場景由 2.113 增至 2.250 毫秒。ARM64 和 x64 llvmpipe 核對了四個方向、整數與分數縮放，以及區塊避開外部圖層的場景，與完整來源合成逐像素一致。

大型更新含有少量外部圖層時，若裁切可省掉至少四分之一的畫布與圖層上傳量，也可用 Vulkan 區塊合成。桌面重用變更偵測取得的索引範圍，只上傳可能用到的圖層前段，由 GPU 解析索引。全寬區塊可一次複製整段來源列。以 960 × 600 畫布、863 × 421 的取樣範圍和 64 × 8 的 RGBA 圖層為例，畫格來源由 2,306,048 降至 1,455,340 位元組。Local_NVidia 的 RTX 4060 Ti 交錯量測七輪，每輪每條路徑各 12 幀。原尺寸的提交至讀回中位數由 3.651 降至 2.889 毫秒，90° 旋轉並放大兩倍時為 66.975 與 67.204 毫秒。ARM64 llvmpipe 的同場景分別為 17.881 與 17.854 毫秒、43.246 與 43.951 毫秒。x64 實機與 ARM64 llvmpipe 均以完整合成核對四種旋轉，涵蓋半透明狀態列、連續索引與索引間的遮擋區，輸出逐像素一致。

打包局部畫格時，桌面一次比對四個像素是否含有有效的圖層索引。原生色值可成段複製，連續與零散的圖層引用仍依其索引解析。以 864 × 344 來源區塊交錯量測 11 輪，每輪 120 幀。全為原生像素時，CPU 打包中位數在 ARM64 Linux 由 138.0 降至 54.3 微秒，在 Local_NVidia x64 由 91.0 降至 37.5 微秒。原生色值與連續圖層混合時，分別由 95.7 降至 43.6、75.6 降至 44.6 微秒。ARM64 的零散索引場景為 150.1 與 151.6 微秒。另用 RTX 4060 Ti 在同一工作階段交錯提交 820 × 286 邏輯區塊，含兩倍放大、90° 旋轉與 GPU 讀回的中位數為 43.33 和 43.16 毫秒。RTX 4060 Ti 與 ARM64 llvmpipe 各核對 24 組整幅與局部輸出的全部像素，涵蓋旋轉、狀態列、RGB 與 RGBA 圖層。

桌面在水平、垂直都放大兩倍時，Vulkan 會讓四個相鄰的面板像素共用一組雙線性取樣，保留各自的插值與捨入。P10 實機以相同的 960 × 600 桌面、半透明狀態列和外部圖層交錯測量七輪，從桌面提交到 GPU 回傳，全幅 1200 × 1920 的中位數從 217.59 降至 99.83 毫秒，52 × 52 的局部更新從 1.77 降至 1.71 毫秒。20 張完整畫面和 320 次局部輸出與原版逐像素一致，涵蓋旋轉、光球、色彩格式與裁切。繪圖程序在兩版閒置後都釋放 12,832 KiB，新版單次量到的待機常駐記憶體多 288 KiB。

一般放大畫面的 Vulkan 工作組也能共用來源取樣。8 × 8 個輸出像素最多載入 81 個角點，顏色相同的角點可直接轉成面板色值。以 960 × 600 的桌面放大到 1280 × 720、旋轉 90°，含外部圖層的全幅合成在 RTX 4060 Ti 上由 0.760 降至 0.748 毫秒，在 Apple M4 Pro 上由 0.301 降至 0.280 毫秒。每款 GPU 交錯量測九輪，每輪各 24 幀，計時涵蓋合成與讀回。1280 × 800 的同場景在 RTX 4060 Ti 為 0.782 與 0.784 毫秒。RTX 4060 Ti、Apple M4 Pro 與 ARM64 llvmpipe 各核對 440 組畫面，涵蓋整幅、區塊更新、四種旋轉、三種像素格式、半透明狀態列與光球，前後逐像素一致。P10 專用工作程序已完成交叉編譯。

桌面只同步本次寫入或讀回的 Vulkan 記憶體範圍。若主要輸出需要手動同步，且顯示驅動支援 CPU 與 GPU 自動保持一致的記憶體，小區域可改用一塊 64 KiB 的讀回緩衝區，閒置時釋放。在 P10 的 Adreno 506 上交錯量測七輪，52 × 52 像素的局部更新從 1.619 降至 0.637 毫秒，1 × 1 從 1.429 降至 0.376 毫秒。全幅合成前後均約 100 毫秒。

獨立顯卡的一般單區塊合成輸出達 128 KiB 時，先將像素寫入顯示記憶體，再由 Vulkan 整批複製到主機的讀回緩衝區。啟用兩倍縮放專用管線的單區塊更新從 16 KiB 開始使用這條路徑，因為每個著色器工作項目須跨列寫入多個像素。低於門檻的小區域、光球專用繪圖及整合式 GPU 沿用直接讀回。顯示記憶體配置失敗時也會回到直接讀回，繪圖服務可在閒置後再次配置。緩衝區按畫格尺寸配置，約兩秒未使用後回收。桌面沿用原本的面板送顯流程。[Vulkan 緩衝區複製](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyBuffer.html) · [Vulkan 同步範例](https://docs.vulkan.org/guide/latest/synchronization_examples.html)

Local_NVidia 的 RTX 4060 Ti（NVK）以八種區塊尺寸、三種色深交錯量測兩次，每次九輪，每輪各 36 幀。90° 旋轉並放大兩倍的 256 × 128 區塊，合成與讀回中位數分別由 1.016 降至 0.037 毫秒、由 1.013 降至 0.037 毫秒。原尺寸的 400 × 320 區塊由 0.130 降至 0.122 毫秒。23 × 31 區塊沿用原路徑。RTX 與 Apple M4 Pro 各核對 128 組像素，改動前後一致。Apple M4 Pro 另強制啟用顯示記憶體路徑驗證像素。ARM64 與 x64 的 Linux 6.18.66 虛擬機通過門檻、配置失敗回退與閒置回收檢查。P10 專用工作程序已交叉編譯。

多區塊更新也可重用這個裝置端緩衝區。獨立顯卡的批次輸出達 128 KiB 時，先合成全部區塊與輪廓，再用一次 Vulkan 複製讀回。未達門檻的批次沿用直接讀回。Local_NVidia 的 RTX 4060 Ti（NVK）以 90° 旋轉、兩倍放大及四區塊交錯量測，其中三區含反鋸齒輪廓，兩次各五輪、每輪十六幀。約 353 KiB 批次的合成與讀回中位數，兩次分別由 3.413 降至 0.080 毫秒、由 3.456 降至 0.079 毫秒。約 59 KiB 的小批次前後約 0.33 毫秒。此案例的裝置端緩衝區容量最高為 384 KiB。RTX 與 Apple M4 Pro 各核對 96 組畫面，涵蓋三種色深、四個方向及輪廓，兩條路徑逐像素一致。計時涵蓋繪圖服務的上傳、合成與讀回，實體面板刷新另計。[Vulkan 同步範例](https://docs.vulkan.org/guide/latest/synchronization_examples.html)

ARM64 與 x64 的 Linux QEMU 各以 llvmpipe 核對這 96 組畫面，並通過 25 組桌面與繪圖服務的批次反鋸齒測試。記憶體測試另核對裝置端與主機端配置、配置失敗的回退及閒置回收。虛擬機的測試工作程序允許軟體 Vulkan，首次著色器編譯及回覆使用測試專用的 60 秒等待時間。

Local_NVidia 的 RTX 4060 Ti（NVK）使用同一份原生桌面、半透明狀態列及外部圖層畫格測試兩次，每次交錯量測九輪。第一次的 1280 × 800 合成與讀回中位數由 0.963 降至 0.890 毫秒，重測由 0.963 降至 0.891 毫秒。90° 旋轉並放大兩倍時，1200 × 1920 全幅兩次分別由 103.428 降至 1.415 毫秒、由 103.114 降至 1.407 毫秒。680 × 472 局部則由 15.069 降至 0.399 毫秒、由 15.091 降至 0.407 毫秒。23 × 31 的小區塊前後約 0.243 毫秒。計時涵蓋工作程序上傳、合成及讀回，實體面板刷新另計。受測最大畫格的額外顯示記憶體配置為 9 MiB，回收、模擬配置失敗後回退以及恢復配置皆已驗證。

RTX 4060 Ti、Apple M4 Pro 及 ARM64、x64 Linux 的 llvmpipe 各核對 90 組新舊 Vulkan 輸出，涵蓋四種方向、三種像素格式、分段讀回及局部更新，各像素結果一致。Apple M4 Pro 與 llvmpipe 在測試程式中強制使用顯示記憶體路徑以驗證輸出。x64 軟體虛擬機的首次著色器編譯使用測試專用的 60 秒 fence 期限。正式 x64 工作程序另在 RTX 4060 Ti 通過 2D、3D 及光球檢查，P10 工作程序已完成交叉編譯。

兩倍放大時，Vulkan 重用相鄰像素同一軸的插值，四角同色的區塊可直接輸出。初版每組 8 × 8 個區塊共用 9 × 9 個角點，保留各像素的雙線性插值與反鋸齒。P10 的 Adreno 506 以實機擷取的硬體清單交錯測量七輪，共用角點後全幅合成中位數由 86.61 降到 72.42 毫秒，單列由 3.40 降到 3.13 毫秒，狀態列由 2.84 降到 2.35 毫秒。

GPU 工作組改用 32 位元 RGB 共用角點後，每個 2 × 2 像素區塊也能共用面板列位址。當時在 P10 上交錯測七輪，硬體清單全幅合成與回讀從 73.22 降至 58.69 毫秒，高色彩變化的畫面從 75.70 降至 62.27 毫秒。

四角同色時，兩倍縮放的合成器直接用整數 RGB 套用色彩調整並轉成面板格式。以 960 × 600 桌面旋轉 90° 為例，更新 512 × 420 個面板像素的中位數在 RTX 4060 Ti 上兩次分別由 7.94 降至 7.51 毫秒、由 7.96 降至 7.51 毫秒。18 × 41 的小區塊各增加約 13 微秒，全幅場景的變化小於 1%。Apple M4 Pro 的同一個 512 × 420 區塊由 169 降至 167 微秒，ARM64 Linux 的 llvmpipe 由 2.15 降至 2.10 毫秒。三個環境各核對 432 組整幅或局部更新，包含四種方向、三種面板像素格式、色彩濾鏡與夜間暖色，輸出逐像素一致。P10 的 Vulkan 工作者已完成交叉編譯。

兩倍縮放的 Vulkan 專用管線現以固定的 1/4、3/4 權重進行整數雙線性插值。旋轉在讀取角點時映射，四個輸出像素依面板順序計算，兩軸加權後才捨入。畫布邊界由夾住的角點維持原有取樣結果。[Khronos 線性插值定義](https://docs.vulkan.org/glsl/latest/chapters/builtinfunctions.html#_mix)

以 Apple M4 Pro 將 960 × 600 桌面旋轉 90° 並放大成 1200 × 1920，兩次各交錯量測 17 輪，每輪每版 48 個全幅畫格。含外部圖層的合成與讀回中位數分別由 0.397 降至 0.389 毫秒、由 0.408 降至 0.399 毫秒。高色彩變化畫面分別由 0.342 降至 0.330 毫秒、由 0.360 降至 0.349 毫秒。純色畫面兩次各增加約 4 至 5 微秒。Apple M4 Pro 與 ARM64、x64 Linux 的 llvmpipe 各通過 432 組新舊畫面逐像素比對，涵蓋四種旋轉、三種面板格式、裁切邊界、半透明狀態列與外部圖層。虛擬機使用測試專用的 60 秒 fence 期限。P10 專用工作程序已完成 SPIR-V 驗證及交叉編譯，實機效能待測。

兩倍放大的 Vulkan 管線會依面板格式、方向及 GPU 能力選擇工作組。支援的裝置可以採用 8 × 24。若驅動無法建立該管線，桌面仍可使用 8 × 16 或通用管線。大型更新可分段讀回，讓 CPU 複製上半部時，GPU 繼續合成下半部。早期在 P10 的 1200 × 1920 橫向桌面交錯測量七輪，高變化全幅由 42.57 降至 29.90 毫秒，硬體清單由 45.31 降至 33.67 毫秒。清單仍略超過 30 FPS 的單幀預算 33.33 毫秒。計時從桌面提交到取得完整像素，實體面板刷新另計。

後續在 TB-X705F 以 `tests/graphics_gpu_edges_smoke.c` 逐像素比對，原廠 Adreno 506 驅動雖能建立 8 × 24 管線，旋轉 270°、兩倍縮放並套用色彩校正時，864 組中有 52 組與軟體繪圖不符。驅動介面新增兩倍縮放工作組上限，零代表沿用裝置能力。TB-X705F 設為 128，選用 8 × 16。在 P10、RTX 4060 Ti 和 Radeon 8060S 各重測 864 組，全數相符。前段效能數字是調整前的歷史資料。

P10 開機由 `/etc/inittab` 執行 `/sbin/tablet-graphics`。有 `render` 群組時，將 KGSL 字元裝置設為 `root:render 0660`，ION 設為 `root:render 0640`，保留原有面板權限。管理員只需將授權帳號加入該群組，重新登入 SSH 即可取得補充群組。測試程式需載入原廠圖形函式庫和對應的 gralloc 配置器。此機的 EGL 只列出 OpenGL ES，在一般帳號下實測 Vulkan 1.1.66、OpenGL ES 3.2 和 1.1，桌面版 OpenGL 綁定失敗。

在建置端設定 `ANDROID_NDK_HOME` 並安裝 `glslangValidator`，從專案根目錄執行 `sh tests/board_graphics_ssh_smoke.sh P10`。可將 `P10` 換成其他指向同型平板的 SSH 主機名稱。測試使用 OpenSSH 驗證，檢查一般帳號的實際存取權，以測試程序內的 gralloc 配置器執行 864 組 Vulkan 比對，結束後移除暫存目錄。測試不會修改掛載、帳號或裝置權限。

Vulkan 合成器按需保留常用的面板管線。首次使用的像素格式預留四個方向，另一種格式與方向可再保留一條；回到已使用的方向可直接重用。五條專用管線都已配置時，其他組合仍由 GPU 處理。P10 上從 0° 轉至 90°，高變化全幅畫面由 44.15 降到 27.99 毫秒，硬體清單由 42.38 降到 28.37 毫秒。回到 0° 再顯示清單，兩版分別為 33.10、33.26 毫秒。固定場景連續轉向來回 24 次，第 4 至第 24 輪的繪圖程序待機 RSS 均為 13,644 KiB；此時留著三條專用管線，比舊版多 268 KiB。將五條都用過後，單次待機量測比舊版多 524 KiB。

GPU 工作程序就緒後，首張兩倍縮放畫面可先使用通用管線。專用管線由背景執行緒建立，完成後才切換。P10 已核對這段切換前後的每一幀。從啟動工作程序到取得第一張完整清單，兩輪分別由 2621 降至 2575 毫秒、2611 降至 2574 毫秒。最終版的通用管線初始化約 2.30 秒，之後首張完整畫面需 273–275 毫秒。實機驅動輸出的 Vulkan 快取只有 32 位元組檔頭，系統沿用行程內的管線。清單測試後的工作程序待機常駐記憶體由 26,996 降至 26,164 KiB，混合 3D 與光球場景由 26,752 增至 27,116 KiB。[Vulkan 快取檔頭規格](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCacheHeaderVersionOne.html)

如果系統暫時無法建立背景編譯執行緒，該面板設定會在第 30 個符合兩倍縮放條件的畫格重試。等待期間沿用可用的 Vulkan 管線，成功完成背景編譯後才切換。實際著色器建立失敗仍沿用原有的工作組回退與快取規則。Apple M4 Pro、RTX 4060 Ti 與 ARM64 llvmpipe 各以兩次 `EAGAIN` 驗證重試間隔，切換前後的輸出逐像素一致。

桌面透過事件迴圈接收 Vulkan 啟動結果。驅動初始化期間可以顯示桌面和處理輸入。GPU 通過交握後，桌面以硬體合成重繪整張面板，並更新「關於 AgenticOS」的繪圖裝置。每個候選驅動有五秒的交握期限。候選全部失敗時沿用軟體合成。若這段期間開啟 3D 視窗，會顯示等待動畫，GPU 就緒時自動顯示模型。

Vulkan 工作程序在使用中斷線或回覆失敗時，桌面改用軟體合成重繪整張面板，並在 1、5、30 秒的等待後依序重試，最多三次。最後一次仍失敗時維持軟體合成。工作程序穩定連線 30 秒後，下次斷線可重新使用三次機會。熄屏或關機期間會暫緩重試。GPU 回復後，整張面板重新採用硬體取樣，已開啟的 3D 視窗也會保留有效畫格或在同一尺寸補繪。Local_NVidia 的 RTX 4060 Ti 以獨立工作程序做了一次退出測試，從偵測斷線到新程序就緒為 1,079 毫秒。前後的 1,024,000 個 2D 像素及 1,024 個 3D 像素逐一相同。桌面的回退和重繪則以 x64、ARM64 的記憶體面板核對。

以 ARM64 Linux、1200 × 1920 記憶體面板、llvmpipe 及固定 2.3 秒的驅動啟動延遲交錯量測五輪。從動畫開始到首張桌面畫面的中位數由 2,521 降至 1,824 毫秒。第一張 Vulkan 畫面由 2,521 變為 2,540 毫秒。ARM64 和 x64 各以 16、24、32 位元色彩及 0°、90° 方向核對切換時完整重繪，另外驗證驅動逾時、舊協定回退與提前開啟 3D 視窗。P10 實體面板的開機時間須另行量測。

Vulkan 啟動或回退期間，軟體合成可讓映射到同一來源的相鄰像素共用取色及轉色結果，直接寫入面板。兩倍放大的整幅畫面只需四分之一的來源取樣，並沿用既有的裁切、半透明狀態列和反鋸齒輪廓。以 960 × 600 邏輯桌面繪製到旋轉 90° 的 1200 × 1920 記憶體面板，32 位元全幅寫入在 OrbStack 的 ARM64 Linux 從 12.45 降至 2.62 毫秒，在 x64 轉譯環境由 22.52 降至 4.93 毫秒。1280 × 800 的分數放大分別由 4.10 降至 2.27 毫秒、由 8.73 降至 4.20 毫秒。兩種架構各交錯量測九輪，每輪 20 幀，計時涵蓋 CPU 取色、轉色及寫入記憶體面板。

桌面將 Vulkan 回傳的 16 位元畫格以可向量化的方式轉存。24 位元每四個像素合併寫入 12 位元組。32 位元的連續列可整段複製，局部區塊與有間距的面板依列複製。以 1280 × 800 記憶體面板交錯量測九輪，每輪 64 幀，Local_NVidia 的 16、24 位元寫入中位數分別由 0.222、0.255 降至 0.052、0.207 毫秒。OrbStack ARM64 分別由 0.417、0.665 降至 0.059、0.160 毫秒。1200 × 1920 的 ARM64 連續 32 位元寫入由 0.379 降至 0.277 毫秒，x64 同場景前後約 0.14 毫秒。測試核對了非對齊列起點、1 至 35 個像素寬度的裁切區域、尾端像素、背景及並行寫入。數值只涵蓋 CPU 寫入記憶體面板，P10 實體面板的更新時間待測。

「螢幕 → 繪圖顯示卡」預設跟隨桌面已開啟的 framebuffer 所屬的顯示卡。桌面透過 sysfs 取得輸出裝置的 PCI 位址，再由 Vulkan 核對對應裝置。韌體 framebuffer 沒有 PCI 父裝置時，只有啟用中的實體接頭都在同一張卡上才採用該卡。使用者可依廠牌和 PCI 位址手動指定，偏好儲存在 `/etc/agenticos/display-gpu.conf`，套用時重新啟動 Vulkan 工作程序。指定的顯示卡啟動失敗時，依序嘗試螢幕輸出的卡、一般硬體 Vulkan，再回到軟體合成。合成器卡片會標示備用 GPU，裝置名稱也可在「關於 AgenticOS」查看。瀏覽器及推論服務各自選擇其執行後端。[Vulkan PCI 裝置識別](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_pci_bus_info.html)

實體 Linux 面板支援 DRM/KMS 時，Vulkan 合成器把畫格留在 GPU，交替輸出至兩個 XRGB8888 掃描緩衝區。KMS 匯入 DMA-BUF，等垂直同步完成頁面翻轉。兩塊緩衝區各自補繪未套用的區域。既有 framebuffer 路徑供不相容的輸出裝置與放大鏡使用。`agenticos --display-info --json` 可查看 `output.interface` 和 `vulkan_output_bytes`。Local_NVidia 在輸出裝置無法辨識時採用 `/etc/agenticos/display-gpu-default.conf` 的 RTX PCI 位址。站台使用 `nvidia_drm` 的 `vblank=1` 取得硬體同步計數。[Linux DRM/KMS](https://docs.kernel.org/gpu/drm-kms.html)

縮放圖層遇到有序且重複的索引時，桌面先整批略過來源中沒有變動的前後段，再逐點核對剩餘索引。大型圖層更新另以最多 64 條水平帶估算分區，只有新方案縮小面積且投影互不重疊時才採用。雙緩衝補畫會比較兩種合併順序。Vulkan 批次可用時一次提交最多四區，批次失敗才考慮合併密集區塊。這項處理沿用原有的 GPU 局部快取上限，每批 1 MiB。大面積動畫可能沒有快取重用幀，仍可透過批次減少傳輸。

水族箱及全天縮時作為桌布時，輸入事件會讓背景動畫延後 150 ms 再更新，連續輸入會延長這段時間。全螢幕螢幕保護程式與預覽仍按場景原本的排程運作。

Vulkan 直接掃描的批次更新會檢查各區塊所需的來源像素。即使輸出區域不相交，縮放取樣或半透明狀態列也可能讀取同一片背景。當共用來源可同時減少像素數與對齊後的傳輸量時，桌面只複製一次，各區塊仍各自輸出。舊版服務及可能附有輪廓資料的批次沿用原配置。

在 960 × 600 測試畫面中，更新 32 像素高狀態列的第 1 至 9 列與第 22 至 32 列。畫面變更偵測器產生兩個區塊。Linux x64 與 ARM64 的批次封包測試中，含標頭的來源資料均從 207,616 降至 153,856 位元組，減少 25.9%。這項量測只涵蓋此畫面的傳輸量。Apple M4 Pro 以 MoltenVK 比對四種方向、原尺寸與非整數縮放、有無外部圖層共 16 組，讀回像素均與逐區繪製相同。測試使用本機 Vulkan 圖像，未測量實體 KMS 面板更新率。

截圖及螢幕取色會在頁面翻轉完成後，以唯讀方式存取目前的線性 XRGB8888 掃描緩衝區。有支援的輸出繼續使用 DRM/KMS，避免為擷取畫面重畫整張 framebuffer。區域截圖依原面板列間距及方向取樣。驅動無法映射或同步 DMA-BUF 時，會切回原有擷取方式。[Linux DMA-BUF 同步規格](https://docs.kernel.org/driver-api/dma-buf.html#dma-buffer-ioctls)

VNC 與 YourDesk 螢幕共享也能沿用 DRM/KMS。桌面在收到頁面翻轉完成通知後才通知共享程序更新。一次請求的所有更新區域共用同一次 DMA-BUF 映射和同步，轉色後直接寫入傳送緩衝區。等待翻轉時仍可處理輸入與服務事件，畫面無變更時可直接回覆。若驅動無法讀取掃描緩衝區，當次共享沿用 framebuffer。結束共享後，桌面可重新啟用 DRM/KMS。X64 與 ARM64 虛擬機驗證了局部更新的像素、翻轉等待、同步失敗回退和恢復直出。[Linux DRM 翻轉事件](https://docs.kernel.org/gpu/drm-uapi.html) · [Linux DMA-BUF 同步規格](https://docs.kernel.org/driver-api/dma-buf.html#dma-buffer-ioctls)

原生解析度且未旋轉的 DRM/KMS 輸出可使用獨立的硬體游標圖層。游標顏色沿用桌面主題、色彩濾鏡與夜間暖色。完成原游標區域的補繪後，單純移動游標只會更新該圖層的位置。錄影、放大鏡、螢幕分享、旋轉或縮放時由桌面繼續合成游標。驅動拒絕游標請求時會保留桌面繪製路徑。[Linux DRM/KMS 游標圖層](https://docs.kernel.org/gpu/drm-kms.html#plane-types)

同一幀有多個互不重疊的更新區域時，桌面只送出一次請求。Vulkan 在同一次提交中完成各區域合成和圖像複製，整張掃描圖像留在裝置端。舊版圖形服務或批次緩衝區配置失敗時，桌面會逐區提交。以 Apple M4 Pro 的本機 Vulkan 圖像測試，1280 × 800 畫面有四個分散更新區域時，每幀從 625 微秒降至 233 微秒。計時涵蓋來源上傳、GPU 合成、圖像複製與等待，取 9 輪各 120 幀的中位數。[Vulkan 圖像複製規格](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyBufferToImage.html)

新版 Vulkan 工作者可保留上一幀已合成的小區塊，下一次更新另一個掃描緩衝區時直接在 GPU 內補上舊像素，再寫入本幀的區塊。新區域完整涵蓋舊區域時只寫入新像素。每個掃描緩衝區的保留容量最多 1 MiB，閒置兩秒後釋放。低於 4,096 像素的舊區域沿用一般批次；工作程序較舊、快取已回收或區域太大時，桌面會重新合成需要補繪的區域。`vulkan_input_bytes` 只計桌面上傳的資料，`pixels` 包含實際寫入掃描緩衝區的像素。[Vulkan 複製與同步規格](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyBufferToImage.html) · [Vulkan 記憶體相依性](https://docs.vulkan.org/spec/latest/chapters/synchronization.html)

Apple M4 Pro 的 1280 × 800 本機 Vulkan 測試以兩處 384 × 384 區塊交替更新，從 434.9 降至 339.7 微秒。兩種路徑交錯執行九輪，每輪各 120 幀，以各輪的每幀平均耗時取中位數。量測涵蓋來源裁切、GPU 合成、複製與 fence 等候。32 × 32 的測試從 210.3 增至 215.9 微秒，正式路徑因此維持小區域既有的批次。Linux ARM64 與 x64 QEMU 核對了協定相容性、快取失效回退及 DRM 翻轉。實體 Linux GPU 與顯示器的整合效能待量測。

DRM/KMS 雙緩衝呈現時，若 GPU 已保留上一幀的更新區塊，桌面會先嘗試直接提交本幀更新。多個更新矩形共同完整覆蓋所有舊區塊時，可省去舊像素複製。若仍有缺口，則沿用上一幀的區塊。提交失敗時才合併兩幀變更，改用批次或逐塊補畫。

DRM/KMS 運作時，「螢幕」設定的合成器卡片會顯示 GPU 重用幀數與已完成翻轉的總幀數。`agenticos --display-info --json` 的 `composition.last_frame_work.vulkan_reused_pixels` 記錄最近一次提交的重用像素數，`composition.scanout_stats` 則累計已完成翻轉的幀數、重用幀數與重用像素數。輸出暫時切回 framebuffer 時，累計仍會保留至桌面程序結束。較舊的桌面回覆會省略這些欄位。

DRM/KMS 首幀完成翻轉後才發送桌面就緒通知。後續畫格排入垂直同步翻轉佇列後，桌面可立即繼續處理輸入與服務事件。等候期間保留畫面變更，收到核心的完成通知後才重用舊掃描緩衝區。合成送出耗時計至排入佇列，垂直同步時戳取自完成事件。若 150 毫秒內沒有收到通知，桌面還原 framebuffer 並完整重繪。[Linux DRM 翻轉完成事件](https://docs.kernel.org/gpu/drm-uapi.html)

Linux 6.18.66 的 ARM64 與 x64 QEMU 各驗證 12 種面板配置，涵蓋 16、24、32 位元及四種旋轉方向。兩種架構的 virtio-gpu 也各完成 36 次雙緩衝翻轉，使用實際 DRM ioctl 核對翻轉期間能處理其他描述元事件，並在關閉後還原原 framebuffer。

使用 NVIDIA 開放核心模組的 Alpine x64 工作站，可由 `vulkan-nvidia` 啟動獨立的 glibc 工作程序。它核對執行中核心模組版本與 `/opt/agenticos/nvidia-vulkan/version`，並從同目錄讀取官方 EGL Vulkan ICD 設定。Local_NVidia 使用 620.85.02，透過硬連結重用已安裝的同版 GPU 編譯器與 glibc 檔案。其他 GPU 仍可透過系統 Vulkan 程序使用。[NVIDIA 作業系統元件](https://download.nvidia.com/XFree86/Linux-x86_64/620.85.02/README/installedcomponents.html)

620 系列驅動的桌面 Vulkan 工作者使用 `__GL_31a07b=0`，避免驅動的背景監控執行緒在合成後持續耗用 CPU。這項設定由獨立啟動器套用。Local_NVidia 的六秒桌布測試中，桌面與 Vulkan 工作者合計 CPU 時間由約 3.6 秒降至 0.35 秒。持續移動游標時，約 6.8 秒測試的 CPU 時間由約 2.5 秒降至 0.25 秒，穩定段為 59.6 FPS。[NVIDIA 驅動討論](https://forums.developer.nvidia.com/t/560-35-03-gtk4-apps-background-cpu-usage-with-vulkan-renderer/311721/24)

兩站以同一份 1920 × 1080 畫格與 256 × 144 局部更新交錯測量七輪，每輪每版各 18 幀。Local_AMD2-2 的 Radeon 8060S 全幅提交與讀回中位數由 0.615 降至 0.537 毫秒，局部維持 0.036 毫秒。Local_NVidia 由 AMD 內顯改用 HDMI 所接的 RTX 4060 Ti，全幅由 2.724 降至 2.211 毫秒，局部由 0.054 增至 0.061 毫秒。各路徑的合成畫格逐位元組一致。測試時間涵蓋送件、合成與讀回。

Vulkan 緩衝連續 60 次只用到半數以下，而且可釋放至少 1 MiB 時，會縮到近期提交所需的容量。4K 畫面持續縮至 1440p 的配置驗證中，每塊受影響的緩衝減少 17.58 MiB。反覆放大和縮小仍沿用原容量，配置失敗時保留可用緩衝。RTX 4060 Ti 工作者的同場景 RSS 由約 277 MiB 降至 205 MiB，兩站的 AMD 工作者 RSS 在這組直接送件測試中大致持平。各顯示驅動的程序 RSS 包含其映射的共享頁面。

另以兩站已安裝的 Vulkan 工作者提交 4K 畫面。閒置約 2.35 秒並依桌面路徑清除傳輸區的共享頁後，Local_AMD2-2 工作者的 PSS 減少 63.25 MiB，Local_NVidia 減少 126.53 MiB。重新提交同一畫面仍通過像素比對。PSS 取自工作程序的 `smaps_rollup`，只反映工作程序可見的常駐記憶體與其分攤的共享頁。

面積達 16,384 像素的磨砂區域可由 Vulkan 完成色彩混合、插值、折射與顆粒。相鄰執行緒共用濾波格點，桌面只需複製圓角內部的結果並繪製邊框。較小區域和狀態列沿用格點合成。Radeon 8060S 與 RTX 4060 Ti 的冒煙測試核對了不同折射設定的像素，並通過原有陰影與光球測試。

簡易模式的光球由 GPU 繪製，桌面再批次寫入面板。P10 在同一組動畫幀上量測，待機光球從 17.39 降到 16.38 毫秒，說話光球從 22.42 降到 21.00 毫秒。計時包含 GPU 工作與面板寫入。

要診斷單幀延遲，可在啟動桌面前建立 `/run/agenticos-profile-frames`。桌面記錄會列出這一幀實際使用的合成器、前一次面板提交的等待時間、將像素寫入 framebuffer 的時間，以及本次面板提交是否在背景排程。`gpu_ms` 涵蓋與 Vulkan 工作程序往返的時間，包括像素複製與等候 GPU 完成。此標記存於 RAM，重開機後恢復一般模式。

在 16、24 位元 framebuffer，桌面以固定寬度寫入已完成色彩轉換的像素。以 P10 CPU 將同一張影像寫進記憶體面板，1277 × 795 的更新區域在 16 位元格式由 10.24 降至 3.70 毫秒，24 位元由 10.45 降至 4.83 毫秒。測試刻意使用未對齊的列起點，逐位元組比對影像、列尾與裁切區外的內容。

共用程式透過標準 Vulkan loader 選取裝置。P10 的板級轉接程式從唯讀原廠分割區取得 Adreno 驅動與韌體。平板的 Linux 3.18 缺少 WebKit 程序沙箱使用的命名空間，因此 WebView 可在本機執行無網路介面的唯讀 Linux 客體。一般 Linux 平台可直接使用原生 WPE。Web App 可載入套件自身的文件和程式，瀏覽器程序使用獨立身分與暫存工作階段。[WPE 平台架構](https://wpewebkit.org/about/architecture.html)

WebKit 原生引擎和 WebView 客體套件均提供 x64 與 ARM64。啟動器優先選用相依函式庫可載入、且目前執行身分能建立沙箱命名空間的原生引擎。相容路徑依 `/dev/kvm` 權限選用 KVM 或 TCG。以桌面的執行身分執行 `/usr/local/libexec/agenticos-webview-launch --probe`，可查看目前的架構、啟動模式、原生引擎相容性與第一個沙箱阻礙。TB-X705F 實機核心停用了使用者、PID 與 UTS 命名空間，也缺少 IPC 命名空間。原生移植需驗證這些核心能力，並提供可在 Alpine 執行的 WPE 及 Bubblewrap 相依套件。[WebKit 沙箱實作](https://github.com/WebKit/WebKit/blob/main/Source/WebKit/UIProcess/Launcher/glib/BubblewrapLauncher.cpp)

新的原生 WebView 優先驗證桌面指定的 DRM 渲染節點，預設跟隨實體螢幕，也可沿用使用者選的顯示卡。EGL 內容或像素匯入能力不足時，會嘗試沙箱內其他可用的硬體節點。原生引擎可以和唯讀 WebView 映像配對更新，Bubblewrap 在原有沙箱內載入該程式。Local_AMD2-2 的 WebView 使用 Radeon 8060S。Local_NVidia 的螢幕接在 RTX 4060 Ti 時，WebView 使用同卡的 OpenGL ES。選用 AMD 或 NVIDIA EGL 初始化失敗時，WebView 可改用 AMD 內顯。

NVIDIA 的 EGL 與 GBM 組件從同版官方驅動組成 `/opt/agenticos/nvidia-webview`，版號與執行中的核心模組核對後才以唯讀方式提供給原生 WebView。沙箱只加入所選 GPU 的 NVIDIA 裝置與必要控制節點，並保留 Mesa。`linux/webview/stage-nvidia-runtime` 可從已校驗的發行包重新組裝。Local_NVidia 以硬連結重用約 124 MiB 的 NVIDIA GPU 編譯器，獨立的驅動檔案配置占 44.17 MiB。 [NVIDIA GBM 驅動說明](https://download.nvidia.com/XFree86/Linux-x86_64/620.85.02/README/gbm.html)

WebView 的滑鼠懸停支援 CPU 畫布與 Vulkan 已匯入的 DMA-BUF，傳送座標時無需讀回 GPU 像素。若客體暫時無法讀取，桌面只會以最新位置取代傳送佇列末尾尚未送出的連續移動封包。離開視窗、點擊、按鍵及已部分送出的封包都保留原來順序。

前景原生 WebView 和 Vulkan 工作者都公告支援時，透過本機 Unix socket 傳遞單平面 RGB DMA-BUF 描述元與格式。WPE 等候來源可讀並保留畫格。Vulkan 查驗格式與 modifier，匯入後在 GPU 內複製到合成器的緩衝區，完成才回覆。原生桌面合成直接取用該緩衝區。跨卡路徑使用相容的線性格式。匯入不相容、繪圖工作程序失去回應或桌面需要讀取底色時，WebView 沿用 EGL 讀回最近的有效畫格。舊版、客體與軟體繪圖沿用原畫格協定。桌面的 GPU 選擇仍由螢幕設定控制。 [Vulkan DMA-BUF 匯入](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_external_memory_dma_buf.html) · [DRM 格式修飾碼](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_image_drm_format_modifier.html)

兩站以既有原生沙箱驗證隔離候選及正式安裝。Local_AMD2-2 的 Radeon 8060S 同卡、Local_NVidia 的 AMD 內顯同卡及 AMD 內顯到 RTX 4060 Ti 跨卡均通過靜態畫面和點擊後更新。Local_NVidia 的 RTX 同卡使用 GBM 可配置的未壓縮 NVIDIA block-linear 格式。程序裝置與函式庫確認 WebView 及 WebKit 內容程序皆使用 RTX。RTX 同卡與 AMD 路徑均通過 WebGL 1、WebGL 2 及點擊測試，傳送 DMA-BUF 期間的像素封包為零。以 EGL 重送目前畫面時，各組 64,000 個 RGB 像素逐一相同。另在保留 NVIDIA 沙箱的情況下模擬 EGL 初始化失敗，確認可自動改用 AMD，再跨卡交給 RTX。 [Linux DRM 格式定義](https://codebrowser.dev/linux/linux/include/uapi/drm/drm_fourcc.h.html)

在 OrbStack 的 ARM64 Linux 以一般使用者執行 `tests/webview_native_root_smoke.sh`，可直接測試從 `agenticos-webkit:arm64` 匯出的根目錄。WebKit 以唯讀方式載入套件內的函式庫，測頁使用獨立的網路及程序命名空間。320 × 200 測頁的兩次量測為 0.59、0.74 秒可操作，點擊後 48、79 毫秒變色。另檢查網頁程序的 `NSpid`、`NoNewPrivs=1` 及 `Seccomp=2`，確認 WebKit 的內容沙箱仍在執行。這項測試驗證了原生 ARM64 使用者空間，P10 的板級核心與驅動相容性需在平板另行驗證。

P10 的桌面繪圖服務會開啟 `/dev/kgsl-3d0`，透過 `vulkan.msm8953.so` 使用實體 GPU。目前隨系統提供的 QEMU 沒有虛擬 3D GPU 裝置，Chrome 與 WebView 客體內的網頁內容使用軟體繪製。透過 VirtIO GPU 讓客體提交硬體繪圖指令，需要主機渲染後端、QEMU 虛擬 GPU 及客體核心驅動共同支援。[QEMU VirtIO GPU 架構](https://www.qemu.org/docs/master/system/devices/virtio/virtio-gpu.html)

已在同一台 P10 驗證主機的 OpenGL ES 離屏繪圖。在桌面既有的驅動環境直接載入 Qualcomm EGL 與 GLES 函式庫，取得 EGL 1.5、OpenGL ES 3.2 的 Adreno 506，並核對紅、藍兩色圖案的全部 256 個像素。此路徑可供後續實作虛擬 GPU 主機端時驗證驅動。

Android WebView 提供非同步初始化，並把網頁交給獨立的渲染程序。Android 的 EGL 層也會將驅動產生的繪圖快取存到磁碟。AgenticOS 桌面在開啟 Web App 時才啟動引擎，背景載入期間仍可操作其他視窗。相容客體在封裝時用內建頁面編譯常用著色器，執行時依虛擬 CPU 設定選用唯讀快取。P10 的 WebView 繪圖與主機的 Adreno 桌面合成分開執行。[Android WebView 啟動指南](https://developer.android.com/develop/ui/views/layout/webapps/optimize-webview-startup) · [Chromium Android WebView 架構](https://chromium.googlesource.com/chromium/src/+/main/android_webview/docs/architecture.md) · [AOSP EGL 快取](https://android.googlesource.com/platform/frameworks/native/+/master/opengl/libs/EGL/egl_cache.cpp)

2026-12-01 在同一台 TB-X705F 以 eMMC 開機，關閉預熱，依序從 Apps 點開內建計算機。每輪先釋放客體映像的檔案快取，用面板的數字判定載入和計算是否完成。計算機沒有參與著色器快取訓練。

| 實機觸控操作 | 原版 | 新版 |
| --- | ---: | ---: |
| 點開計算機到顯示 `0` | 361 秒 | 90 秒 |
| 四次觸控輸入 `7 + 8 =` 到顯示 `15` | 40 秒 | 5 秒 |

另一個 320 × 200 的測試頁等 JavaScript 綁定點擊事件後才顯示綠色。原版從啟動到綠色首幀為 547.54 秒，新版為 96.06 秒。三次單擊各等待畫面變色後才送下一次，原版用時 17.98、23.75、2.95 秒，新版用時 44.20、0.68、0.53 秒。新版的第一次單擊仍可能有明顯停頓。關閉後 0.24 秒即回收客體，回到桌面時 WebView 模擬器程序數為零。

P10 的主要耗時來自 QEMU 軟體模擬與客體內的網頁繪製。新版直接載入 App 文件，使用預先建好的唯讀著色器快取，並在 P10 軟體模擬時將客體 Linux 的週期計時器從 1,000 Hz 改為 100 Hz。Adreno 506 負責桌面合成與原生 Vulkan 3D。計算機 870 × 466 畫格使用既有的無損編碼，傳輸量可從 1,621,680 降到 51,296 位元組。

P10 專用 WebView 客體沒有虛擬 GPU。啟動時直接告知 WPE 使用線性 ARGB8888 共享記憶體，可省下主程序為查詢 DMA-BUF 格式而載入繪圖函式庫的成本。相同測試頁在 P10 上每版各冷開兩次，可操作首幀中位數從 90.05 降到 84.49 秒，點擊到畫面變色從 3.76 降到 2.45 秒。兩次點擊的原始時間為原版 5.08、2.45 秒，新版 2.47、2.42 秒。此設定限於 P10 的軟體模擬客體，具備原生繪圖能力的平台繼續由 WPE 協商格式。

關閉 WebView 時，桌面先關閉通道，由引擎收尾，讓原生啟動器有機會移除暫存目錄。桌面在後續事件迴圈回收程序。超過 750 毫秒仍未退出時，會終止卡住的程序群組。開啟其他視窗可立即繼續。

WebView 的載入、觸控、鍵盤、尺寸與畫格確認使用非阻塞傳送。通道暫時滿載時才分配佇列，一般指令可容納 16,000 位元組的文件、52 KiB 的腳本及 1 KiB 的封包與後續操作，依原順序補送，關閉時釋放。測試先填滿通道再提交觸控，P10 原版需約 300 毫秒才回報傳送失敗，新版 11 微秒即完成排隊。Local_NVidia 為約 304 毫秒與 2 微秒，兩台各取三次中位數。另以 12,000 位元組的文件及腳本驗證部分寫入、畫格接收與指令順序。上述計時範圍為桌面提交指令，頁面處理及繪圖時間另計。

WebView 引擎會分段接收指令並送出畫格。畫格通道滿載時，引擎保留一個正在傳送的封包，通道可寫時繼續傳送。若畫素來自 WPE 借出的共享記憶體，只複製尚未送出的部分。測試先塞滿 960 × 520 畫格的輸出通道，再分段送入能力設定及腳本。ARM64 與 x64 的 Linux 測試環境均在通道尚未排空時處理完指令，之後收到的畫格逐位元組吻合。量測範圍是引擎接收與處理指令的回呼。

WebView 等待 WPE 的繪圖 fence 或單平面 DMA-BUF 完成寫入時，由事件迴圈監聽檔案描述符，期間仍可處理觸控、鍵盤與控制指令。引擎只等待最新一幀，WPE 釋放或取代畫格時會取消等待，超過 1.5 秒仍未完成時沿用既有畫格錯誤封包。無需等待的畫格直接走既有的像素讀回與編碼。x64 與 ARM64 均已驗證可在 fence 未完成時處理輸入。[Linux DMA-BUF 同步](https://kernel.org/doc/html/v6.15/driver-api/dma-buf.html)

Local_AMD2-2 的 Radeon 8060S 在原生 WebView 沙箱中成功匯出、匯入並傳送 19 × 17 的實體 DMA-BUF，323 個像素全部吻合。相同沙箱的 CSS 與 WebGL 測試頁仍以共享記憶體交付畫格。前後各九次原生測試，首幀中位數為 800 與 824 毫秒，點擊至更新為 12 與 13 毫秒。這組測試未觀察到一般頁面的速度提升。

WebKit 2.54 的預設裝置探索要求同時看見 DRM 主節點與渲染節點。原生沙箱只映射 render node 時，引擎透過 GBM 提供同一渲染裝置給 WebKit 與 EGL，螢幕控制節點維持隔離。GBM 裝置沒有 pbuffer 時，透過無表面的 EGL context 和 FBO 讀回。渲染節點缺席或 EGL 初始化失敗時使用既有的共享記憶體路徑。[WebKit DRM 裝置探索](https://github.com/WebKit/WebKit/blob/main/Source/WebKit/WPEPlatform/wpe/WPEDRMDevice.cpp) · [EGL 無表面 context](https://registry.khronos.org/EGL/extensions/KHR/EGL_KHR_surfaceless_context.txt)

Local_AMD2-2 的 Radeon 8060S 在原生沙箱中以 DMA-BUF 交付開頁、點擊、寬視窗及剪貼簿測試畫格，CSS 混色與兩種 WebGL 渲染的取樣值保持一致。移除沙箱中的 render node 後，同一測試頁由共享記憶體完成。前後各交錯測四次，首幀中位數為 799 與 928 毫秒，點擊至更新為 18 與 12 毫秒。x64 與 ARM64 均通過共享記憶體與無 pbuffer 讀回測試。

以兩台機器既有的 WebView 啟動器跑同一個 320 × 200 測試頁，各測一次新版桌面通訊程式。P10 首幀可操作為 94.00 秒，點擊至頁面變色為 13.69 秒。Local_NVidia 分別為 1.35 秒與 24 毫秒。兩台都成功送出觸控並回收本次的客體程序。

以正式啟動器在 P10 比較已安裝版本與包含加速載入器及相符著色器快取的候選版，兩版各冷開一次 868 × 492 的計算機。從啟動到可操作由 108.58 降至 87.50 秒，按下「7」到顯示結果從 6.29 降至 3.24 秒。兩次均由 QEMU 開啟同一份唯讀根磁碟，視窗關閉後客體已退出。

WPE 送出連續排列的共享記憶體畫格時，引擎直接從原始位元組編碼或傳送。帶有列尾填充的畫格仍會逐列整理。以 870 × 466 的混合色塊量測，單幀準備時間的中位數在 ARM64 測試環境由 153 降至 96 微秒，x64 由 147 降至 114 微秒。這項測試取四輪、每輪 200 幀，計時範圍是畫格編碼與送到本機輸出端，未計入啟動 WebKit 或顯示畫面的時間。

WebView 引擎先以最多 120 KiB 暫存編碼色段。若色段超過初始容量，保留已編碼的內容並從原位置續編。同一尺寸的密集畫格可直接配置完整容量，直到畫面再次容易壓縮。用 P10 錄下的計算機和卡片畫格，在 ARM64 與 x64 Linux 容器交錯重播五輪，每輪各 500 次。計算機每幀要求的編碼暫存由 834.1 降至 120 KiB，卡片由 262.5 降至 120 KiB，封包逐位元組相同。計算機每幀編碼與配置的 CPU 中位數在 ARM64 由 81.13 降至 74.50 微秒，x64 由 69.31 降至 56.90 微秒。卡片在 ARM64 由 33.00 增至 36.10 微秒，x64 由 41.26 降至 30.31 微秒。容量數據記錄配置請求大小，常駐記憶體另計。

ARM64 與 x64 容器及 P10 相容客體均使用 WebKit 開頁、點擊，再縮放到 400 × 240 後點擊。三個環境均取得預期的畫素，縮放前後的點擊都收到可由桌面重建的增量畫格。P10 測試使用外部注入的候選引擎，原客體系統碟保持唯讀。

桌面收到高密度的 WebView 壓縮畫格時，以 16 KiB 暫存區逐段解碼，整幀驗證完成後再顯示。尺寸和所有像素均相同時，桌面仍回應引擎，並略過重畫。P10 回放 30 幀實際 WPE 控制項時，先前的重複畫面判定已將重畫由 30 次降至 20 次，接收到完成桌面更新判定的每幀時間由 4.74 降至 3.26 毫秒。重播 1024 × 768 的高密度色段畫格時，分段解碼將接收程序的峰值常駐記憶體從 7,640 降至 6,056 KiB。

對計算機、表單等容易壓縮的頁面，桌面保留上一張的色段編碼，辨識連續相同的首尾，核對整個封包後才將變更寫入畫布。這類畫面只需一張完整像素畫布。P10 回放內建計算機的畫面，每幀接收 CPU 由 1.120 降至 0.204 毫秒，接收程序的峰值記憶體由 3,416 降至 1,832 KiB。WebKit 客體的冷啟動時間另計。

WebView 引擎與桌面都支援色段增量時，後續畫格可沿用上一幀相同的首尾，只傳中間的變動色段。引擎與桌面各保留最多 128 KiB 的增量編碼基底。舊協定沿用完整畫格。回放三張內建計算機實機畫面時，含封包表頭的傳輸量由 163,448 降至 79,272 位元組，重建結果逐位元組吻合。Local_NVidia 原生沙箱及 x64、ARM64、P10 相容客體均以 WebKit 實際開頁與點擊，收到的點擊畫格使用增量封包。x64 客體以舊功能協商重測時，完整畫格與點擊亦正常。

WebView 的密集 Canvas、照片等畫面可使用原始像素增量。比較前後畫格後，最多傳送 128 KiB 的增量。引擎與桌面皆支援多區段格式時，可省略相距較遠的變更區塊之間未變動的像素。桌面先收齊並驗證所有區段的順序與範圍，再原地更新畫面。活躍時引擎最多保留一張原始畫格作為增量基底，預設閒置兩秒後由每秒執行的計時器回收。在 TCG 模擬 CPU 下，單次重繪可能超過兩秒，僅將不超過 4 MiB 的基底保留時間延長至十二秒。回收後的第一幀使用完整畫格。舊版引擎可沿用單區段格式，尺寸改變或增量超出上限時會使用完整畫格。共享記憶體和 EGL 讀回沿用同一個協定。[WPE 畫格與緩衝區架構](https://wpewebkit.org/about/architecture.html)

桌面接收完整原始畫格或單區段增量時，若變更範圍超過 128 列且至少有 4096 個像素，會先檢查單一窄矩形，再嘗試逐列比較並合併左右邊界相同的連續列。每列最多涵蓋畫面寬度的四分之一，最多保留 128 個有序分區。無法完整涵蓋、超出上限或變更過密時，沿用原有分區或連續更新。分區表沿用接收端既有空間，沒有新增畫格緩衝區。

引擎與桌面都宣告 `WEB_RAW_ROWS_SUPPORT` 及 `WEB_ROW_GROUPS_SUPPORT` 時，同一批列可傳送多個互不相交的矩形。引擎先嘗試既有的跨列增量，超出預算或單一寬矩形中央留白時才按 16 列、64 欄分區比對。若已有可用的跨列增量，分組後必須至少再省一半才採用。每包最多 128 個矩形、512 KiB。接收端在寫入前驗證長度、順序、邊界與重疊，舊版對端沿用原協定。

變動範圍較矮時，每列也可能有多個獨立區塊。水平切分失敗且單區段至少 16 KiB、跨越一列寬度時，引擎會再嘗試跨列編碼。高於 128 列的變更已優先嘗試跨列，不會做兩次相同的搜尋。直接匯入 DMA-BUF、既有短封包和未協商跨列功能的對端均沿用原流程。

在 RTX 4060 Ti 和 Radeon 8060S 的原生 WebView，使用 `tests/webview_receive_smoke.c` 的 `--live-short` 和 `--live-limit` 各測 12 幀。960 × 600 畫面中相距很遠的兩條直欄各寬 8 和 6 像素。更新高度為 72 和 128 列時，兩站的每幀圖像資料分別從 2,304,000 降至 4,056 和 7,192 位元組。接收端僅更新回報的分區，重建後的畫格與完整畫面逐像素一致。數字只涵蓋 CPU 傳輸的圖像資料，不代表所有 WebView 頁面的加速比。

`tests/webview_receive_smoke.c` 在 NVIDIA 和 AMD2-2 的原生 WebView 各測 12 幀。960 × 600 畫面中的兩條直線同時改色，每幀圖像資料由 2,304,000 降至 32,728 位元組，斜線為 66,040 位元組，重建畫面逐像素一致。這項測試量測 CPU 讀回後的傳輸量，未計入封包表頭，DMA-BUF 直接匯入流程維持原樣。

在 NVIDIA 站台用 `tests/webview_full_benchmark.c` 交錯重播新舊版本，每版 18 組、每組 180 幀。960 × 600 畫面中兩段寬 8 像素、高 230 與 256 像素的窄條同時改色，歷史圖層同步範圍從每幀 560,136 降至 3,888 像素。已收齊畫格後的差異判定、合成範圍計算及歷史同步 CPU 時間中位數從每幀 128.38 降至 59.06 微秒。此測量不含網頁排版、傳輸與螢幕輸出。

以 864 × 480 的固定密集畫格交錯重播七輪，每輪各路徑重播 100 幀，兩端各變更八個像素。含表頭的傳輸量由 1,658,896 降至 544 位元組，重建結果逐像素一致。向量化比對後，包含編碼、傳輸和接收的行程 CPU 時間中位數，ARM64 容器由每幀 476 降至 61 微秒，x64 容器由 364 降至 61 微秒。另以兩種架構的容器執行 WebKit 開頁、點擊及舊協定測試。

原始像素和色段增量都直接從畫格基底送出，索引與封包表頭一起暫存。通道持續可寫時省去每幀的增量緩衝區，通道塞滿時只複製尚未送出的內容。ARM64 與 x64 Linux 容器以 800 × 480 畫格交錯重播七輪，每輪 1,000 幀。兩種原始像素增量省去每幀 19,244 或 131,072 位元組，色段增量省去 12,008 位元組。這些數字只計新增的增量暫存，畫格基底仍保留。128 KiB 原始像素增量的每幀準備及傳送 CPU 時間中位數，ARM64 由 35.68 降至 33.33 微秒，x64 由 49.69 降至 46.37 微秒。色段場景在 ARM64 由 1.94 增至 2.50 微秒，x64 維持約 2.4 微秒。封包逐位元組相同，實際 WebKit Canvas 在點擊、縮放、再點擊後的重建畫格也完全一致。 [Linux writev 說明](https://man7.org/linux/man-pages/man2/writev.2.html)

以 WebKit 繪製 800 × 480 密集 Canvas，再實際點擊更新其中 10 × 7 像素。含表頭的單次更新由 1,536,016 降至 19,260 位元組。ARM64、x64、Local_NVidia 的原生沙箱及 P10 Cortex-A55 相容客體皆核對全部 384,000 個像素。各版交錯量測三輪，每輪三次點擊。從送出點擊到收到更新，Local_NVidia 的中位數維持 16 毫秒，P10 客體在同一 ARM64 Linux 主機以 TCG 執行時由 235 降至 223 毫秒。閒置後第一張更新走完整畫格，實體 P10 耗時待測。

Chrome 與 WebView 的內容縮小或完全被遮住時，先收完已在傳送的畫格。Chrome 隨後暫停 RFB 更新請求，熄屏時也使用此路徑。WebView 延後確認最後一幀，讓引擎只保留最新待送畫格。還原視窗時可先繪出已保存的畫布，並立即恢復請求或確認。網頁仍可在背景執行。[RFB 畫格請求規格](https://www.rfc-editor.org/rfc/rfc6143.html#section-7.5.3)

以 Chrome 158.0.8127.107 與 TigerVNC 在 Linux 容器交錯測試 48 毫秒變色的本機頁面。每版測量六次，隱藏後先等 300 毫秒，再量 1.2 秒。ARM64 的畫面傳輸中位數由 41,880 位元組降到零，x64 由 41,892 位元組降到零。還原後收到下一個不同顏色的中位數分別由 29.83 降至 6.97 毫秒，以及由 25.48 降至 11.69 毫秒。兩種架構的 Chrome 均完成還原後的點擊，x64 兩輪點擊中位數由 60.01 變為 66.11 毫秒。P10 相容客體的 WebView 在同一量測區間由中位數 456 位元組降到零。x64、ARM64 與 P10 相容客體均通過 WebKit 還原、點擊和縮放，P10 實機耗時待驗證。

同尺寸 WebView 畫面保有前一幀色段時，接收端會比對新舊色段的顏色與像素數，略過分割、合併後仍相同的前後綴。多個直欄交錯更新時，接收端用固定 128 位元組的索引佇列，將起點相隔一列且同寬的區段各自向下延伸。中斷或改寬時另開分區，超過 128 個分區或變更太密時仍可連續同步。首次顯示與尺寸改變維持整層更新。

桌面合成器確認圖層版本、格式、範圍和畫布引用後，可分別比對同一步距的兩到四個稀疏矩形。縮放時依照畫布實際引用的來源索引裁切。遇到遮擋造成順序改變、單列引用跨越多個來源列或分區步距不一致時，沿用一般比對。單一寬矩形仍能縮小比較範圍，超過前後邊界所含像素的四分之三時，歷史圖層改用一次連續複製。

`tests/webview_columns_benchmark.c` 重播 1280 × 720 的兩條 8 像素直欄，交替執行修改前後的版本各七輪，每輪每種情境 96 幀。下表為每幀程序 CPU 時間中位數，單位為微秒，含色段展開、分區、桌面差異比對及歷史畫格同步。測量不含傳輸、GPU 執行和面板呈現。縮放案例將來源寬度映射到 943 像素。兩個版本的輸出更新面積相同，原尺寸的歷史圖層同步範圍由 921,518 降至 11,520 像素。

| 測試站台 | 原尺寸雙欄 | 縮放雙欄 | 單欄對照 | 寬 1180 像素的單欄 |
| --- | ---: | ---: | ---: | ---: |
| NVIDIA | 165.67 → 23.93 | 769.27 → 39.67 | 17.40 → 17.75 | 119.21 → 109.12 |
| AMD2-2 | 256.18 → 25.94 | 843.08 → 42.90 | 26.96 → 27.45 | 128.37 → 120.26 |
| P10 | 9002.77 → 1092.17 | 23256.39 → 2933.80 | 470.79 → 441.52 | 6228.96 → 4971.72 |

用 `tests/webview_receive_smoke.c --live-solid` 在 RTX 4060 Ti 和 Radeon 8060S 的原生 WebView 各測 12 幀。960 × 600 純色背景的兩條直欄同時變色，分別寬 8 與 6 像素、高 584 像素。兩站每幀都從 18,688 位元組的色段資料得到兩個分區，共 8,176 像素，按分區更新的副本與完整畫格逐像素一致。

`tests/webview_rle_benchmark.c` 透過 Linux 本機通訊端傳送 1920 × 1080 的單色背景與色塊，計算接收與回覆的程序 CPU 時間。ARM64 容器交錯測試五輪，每輪每種情境 256 幀。完整色段封包只改 3 個像素時，每幀回報的範圍由 2,073,600 縮至 3 個像素，耗時中位數由 265.79 降至 1.29 微秒。另以既有 P10 畫格回放七輪，計算機、卡片與控制項的增量套用時間中位數分別由 14.50、36.21、3.87 降至 14.02、33.18、3.77 微秒。兩種測試的計時範圍不同，均未包含實機 GPU 合成及顯示延遲。

桌面收到增量後，從前一幀色段定位變動的像素範圍。替換色段驗證完成才寫入畫布並更新編碼基底。保留的首尾無需重新比對，只有尾端位置改變時才搬移該段，收包暫存僅容納本次增量。測試重播先前擷取的 P10 畫格並逐像素核對。每輪重播 12,000 次，前後版本各量測四至五輪，下表是每幀處理的執行緒 CPU 時間中位數，包含收包暫存配置、驗證與寫入畫布。

| 重播環境 | 計算機 | 卡片 |
| --- | ---: | ---: |
| ARM64 Linux | 17.90 → 9.46 微秒 | 42.74 → 19.12 微秒 |
| Local_NVidia x64 | 10.03 → 5.06 微秒 | 29.53 → 12.88 微秒 |

Local_NVidia 的原生 WPE 沙箱、ARM64 客體和 P10 相容客體均以實際 WebKit 開頁、點擊與改變視窗尺寸，改尺寸後再次點擊可繼續收到增量畫格。

Chrome 與 WebView 在畫格之間回收超過 64 KiB、閒置滿兩秒的解碼暫存。正在收取的資料、可顯示的畫格與 WebView 增量編碼基底均保留。WebView 的回收期限會納入桌面事件迴圈，熄屏時也會喚醒一次完成回收。

以 Linux 通訊端送入兩張不同的原始畫格，閒置 2.2 秒後讀取接收程序的匿名常駐記憶體。每個版本測三輪。Chrome 使用 960 × 520，WebView 使用 1024 × 768。

| 量測環境 | Chrome 閒置匿名記憶體 | WebView 閒置匿名記憶體 |
| --- | ---: | ---: |
| ARM64 Linux | 4,008 → 2,032 KiB | 6,240 → 3,168 KiB |
| Local_NVidia x64 實機 | 3,972 → 2,012 KiB | 6,208 → 3,124 KiB |

回收後第一張完整畫格的測試耗時中位數增加 0.11 至 0.38 毫秒。Chrome 測量經通訊端送出到驗證像素的經過時間，WebView 測量同一段的執行緒 CPU 時間。ARM64 與 P10 相容客體也以 WebKit 檢查點擊、閒置後縮放及再次接收增量畫格。

桌面繪製窗框時會略過稍後由 Chrome 或 App 畫面填滿的底色。載入、失敗及關閉中的畫面由內容繪製程式補上底色。以 960 × 600 邏輯畫布量測五輪，每輪重繪 200 次。一般可見視窗的每幀繪製 CPU 時間中位數如下。

| 量測環境 | Chrome | WebView |
| --- | ---: | ---: |
| ARM64 Linux | 0.205 → 0.160 毫秒 | 0.320 → 0.257 毫秒 |
| Local_NVidia x64 | 0.116 → 0.095 毫秒 | 0.223 → 0.197 毫秒 |

在 960 × 600、1280 × 720 與 1280 × 800 均核對 17 個場景的所有像素及可見圓角的四象限取樣，涵蓋載入、錯誤、視窗重疊、移開遮擋及縮放。個別錯誤畫面的中位數增加最多 16 微秒。計時範圍為桌面畫布繪製。

WebView 以原尺寸顯示，且原生元件未使用該畫格混色時，同尺寸的新畫格會沿用桌面畫布與圖層索引。合成器仍會找出畫格的像素變更範圍。縮放、版面變動及透明元件混色會觸發重繪。以 960 × 600 畫布重播畫格，每一幀變更 5 × 6 像素。兩種方式交錯測試 11 輪，每輪 160 幀，另以 40 對畫格比對輸出像素、反鋸齒與變更範圍。桌面繪製及變更偵測的每幀 CPU 時間中位數，在 ARM64 Linux 由 0.393 降至 0.067 毫秒，在 Local_NVidia x64 由 0.126 降至 0.025 毫秒。

WebView 會把已驗證的增量像素範圍交給合成器。合成器沿用同一版圖層時，僅在該範圍比對像素。全幅更新、尺寸或色彩格式變更、圖層版本不符時，沿用整幀比對。以 864 × 480 圖層每幀變更 5 × 6 像素，在 x64 與 ARM64 Linux 虛擬機分別交錯重播七輪，每輪 500 幀。比對範圍上限從 414,720 縮至 4,325 個像素。每幀損傷區域判定的執行緒 CPU 時間中位數，x64 由 461.4 降至 26.5 微秒，ARM64 由 310.8 降至 17.7 微秒。畫面更新矩形相同，網頁渲染和實機顯示時間另計。

另以先前從 P10 擷取的計算機、卡片與表單畫格重播，x64 與 ARM64 Linux 虛擬機及 Local_NVidia x64 實機的更新矩形、圖層內容在四種面板方向均一致。Local_NVidia 的 Ryzen 7 9700X 交錯重播七輪，每輪重播 250 次，只計有變更的畫格。計算機每幀損傷區域判定的 CPU 時間中位數從 37.8 降至 19.8 微秒，卡片從 9.6 降至 3.6 微秒。表單更新接近整張圖層，前後為 5.3 與 5.3 微秒。這是重播既有實機畫格的結果，計時地點為 Local_NVidia。

Chrome 位於最上層、桌面能直接更新顯示緩衝區時，將接收到的 RFB 矩形映射至視窗內的取樣座標，只重繪受影響的像素。重新佈局、畫格尺寸變更、遮擋與系統浮層出現時沿用完整重繪。Vulkan 和軟體合成共用變更範圍。以 960 × 520 來源和 960 × 600 桌面重播 5 × 6 像素變更，交錯執行 11 輪，每輪 240 幀。桌面繪製與變更偵測的每幀 CPU 時間中位數，在 ARM64 Linux 由 201.51 降至 0.24 微秒，在 Local_NVidia x64 由 130.48 降至 0.17 微秒。這段計時涵蓋接收後的桌面處理，瀏覽器渲染、Vulkan 提交及面板更新另計。另以 40 對畫格核對像素、反鋸齒與旋轉後的面板變更範圍，並以 1280 × 720 和 1280 × 800 驗證縮放。

部分遮擋時，Chrome 與 WebView 只繪製上層最大實心遮擋區周圍的可見畫素。上層窗框保留一像素描邊，圓角外緣仍可取得下層色彩。標題列直接使用窗框內側上緣的 8 × 8 取樣，一次混色後提供給軟體與 Vulkan 合成。畫格沿用現有畫布，分成至多四個可見矩形。每個矩形從原視窗的取樣位置出發，以整數餘數推進縮放座標。各以 960 × 600 畫布交錯測試七輪，每輪重繪 200 次。設定視窗蓋住畫面中央後，每幀桌面畫布繪製 CPU 時間中位數如下。

| 量測環境 | Chrome | WebView |
| --- | ---: | ---: |
| ARM64 Linux | 0.277 → 0.184 毫秒 | 0.398 → 0.202 毫秒 |
| Local_NVidia x64 | 0.136 → 0.114 毫秒 | 0.241 → 0.096 毫秒 |

960 × 600、1280 × 720 和 1280 × 800 的 21 個視窗場景逐像素一致，包含 Chrome 蓋住 WebView、縮放、移開遮擋與可見圓角的四象限比對。另以 1,262 組來源保護頁與裁切案例核對取樣位置。測試用畫格重播桌面繪製，瀏覽器啟動、網頁渲染與傳輸時間另計。

桌面為每列反鋸齒圖塊記住已配置的範圍。矩形、Chrome 畫格或 WebView 圖層覆寫畫布時，只檢查和矩形交會的範圍，並保留矩形外的四象限取樣。索引增加 600 位元組的固定空間。用相同的 21 個場景在 960 × 600、1280 × 720 和 1280 × 800 交錯量測七輪，每輪重繪 200 次，兩個環境各 63 個場景的 CPU 時間中位數均下降。下表為 1280 × 800 的每幀結果。

| 量測環境 | Chrome 部分遮擋 | WebView 部分遮擋 |
| --- | ---: | ---: |
| ARM64 Linux | 0.335 → 0.272 毫秒 | 0.312 → 0.260 毫秒 |
| Local_NVidia x64 實機 | 0.154 → 0.092 毫秒 | 0.179 → 0.126 毫秒 |

兩個環境的畫素與反鋸齒四象限取樣皆一致。ARM64 另以 1920 × 1200 核對 21 個場景，並用同色覆蓋測試核對舊取樣已清除。量測範圍為桌面重繪 CPU 時間，P10 實機耗時尚待測量。

2026-12-03 在 P10 以同一份唯讀系統碟、相同的兩個虛擬 CPU 和 320 × 200 測試頁，依舊、新、新、舊的順序各自冷啟動客體。調整畫格傳輸後，可操作首幀的中位數是 89.90 與 90.27 秒，第一次點擊至變色是 13.51 與 13.55 秒，差異落在兩輪的波動範圍。四輪都在關閉時回收客體，結束後可用 RAM 約 3.27 GiB。

ARM64 套件會依客體實際使用的 Mesa 編譯選項，準備一般模式與 `GALLIVM_PERF=nopt` 的唯讀著色器快取。用同一台 P10 再做四輪交叉測試，只更換快取，第一次點擊到變色的中位數從 13.61 秒降至 2.57 秒。開啟到可操作首幀仍約 90 秒（原先 89.75 秒、調整後 89.98 秒）。完整映像內多使用 192 KiB。關閉 WebView 後兩種模式都會釋放客體。

P10 的軟體模擬客體可在啟動 WebView 時加快共享函式庫的符號查找。建置完整包和增量包時會檢查 Debian ARM64 的 libc6 版本；客體啟動時再核對 libc、原載入器及候選檔的 SHA-256。目前驗證的版本為 `2.43-7`。符合時只在本次客體內唯讀掛載加速版，版本更新或檔案不符時沿用 Debian 隨附的載入器。

桌面合成器在首幀之後比對像素與圖層，只提交受影響的面板區域，含半透明圖層的模糊邊界。Rust 服務初始化期間即可開啟桌面，WebView 預設在開啟 HTML App 時啟動，縮小視窗會保留頁面，關閉後會釋放記憶體。管理員可建立 `/etc/agenticos/webview-prewarm` 空檔並重啟桌面，讓 WebView 在可用 RAM 達 1 GiB 時預熱，以縮短首次開啟的等待。開啟 Chrome 會暫停背景預熱。移除標記檔並重啟桌面即可恢復按需啟動。P10 開關時鐘視窗，修改前後各取 24 次畫面提交，中位數由 147 降為 40.5 毫秒。從 Linux 核心啟動到桌面首幀，原版量到 3.120 秒，新版五次 eMMC 重開機為 2.920 至 3.154 秒，中位數 2.953 秒。加入視窗載入狀態後最近一次量到 2.970 秒。

Google Chrome 來自 Google 簽章套件。具備所需桌面元件及程序命名空間的 Linux 主機可直接執行，P10 使用獨立的本機 Linux 客體。瀏覽器以獨立帳號保存設定，返回、重新整理與網址列可直接在 Chrome 內操作。在視窗標題上點滑鼠右鍵、用手指長按後放開，或按 Shift+F10，即可從「Chrome 工具」開啟系統整合功能。觸控鍵盤可從系統狀態列開啟。客體在專屬 D-Bus 工作階段啟動 Chrome，純虛擬顯示器使用軟體繪製。畫面透過私有通道傳送 Hextile 分塊或原始像素。一次 ARM64 發行映像的驗收，從連上顯示服務、開啟版本頁到讀取測試網頁，共收到 1,096 個 Hextile 矩形。整段的像素資料為 1,395,934 位元組，對應 15,921,092 位元組的原始像素。[Google Chrome 軟體庫金鑰](https://www.google.com/linuxrepositories/) · [RFB 畫面編碼規格](https://www.rfc-editor.org/rfc/rfc6143#section-7.7.4)

每次封裝都會重新向已驗簽的套件庫取得穩定版，Debian 的相依套件可重用建置快取。設定 `AGENTICOS_CHROME_OUTPUT_DIR` 可把驗證包輸出到另一個目錄，方便和現行套件比對。

桌面把點擊、鍵盤，以及接收端要求的畫格排入同一個傳送佇列。工作執行緒維持原順序。客體暫停接收時，桌面仍能操作其他視窗。佇列滿載時會關閉該連線，避免瀏覽器只收到按鍵或指標的半組事件。

2026-12-03 比較 Chrome 158.0.8127.88 與 158.0.8127.107。P10 使用同一份 100 Hz 客體核心、單一虛擬 CPU 與相同測試頁，各用一份全新設定碟冷啟動一次。啟動到工具列由 183.94 秒降至 168.55 秒，啟動到測試頁可操作由 243.81 秒降至 228.00 秒，第一次點擊到變色由 2.27 秒降至 1.33 秒。Local_NVidia 使用 x64 套件與 KVM，Chrome 158.0.8127.107 從啟動到同一測試頁可操作為 1.37 秒，點擊到變色為 16 毫秒。ARM64 和 x64 候選套件分別為 457.53 與 471.35 MiB，比前版少 11.98 與 12.18 MiB。[Google Chrome 穩定版公告](https://chromereleases.googleblog.com/2026/12/stable-channel-update-for-desktop.html)

在缺少 KVM 和 PID 命名空間的舊 Linux 主機上，Chrome 客體使用單執行緒 TCG，依已執行的指令數推進客體計時。這讓瀏覽器的子程序能在預設期限內啟動。具備 KVM 的主機優先使用硬體虛擬化。客體透過 DHCP 使用 QEMU 的 DNS 轉送，也會取得主機網路設定中的備援 IPv4 DNS。[QEMU 指令計時](https://www.qemu.org/docs/master/devel/tcg-icount.html)

要查目前執行身分能否連到 KVM，可執行 `agenticos-monitor kvm --json`，或問 Agent「這台機器能查到 KVM API 版本嗎？」結果包含有效 UID、裝置開啟或版本查詢的狀態，以及核心回報的 API 版本。P10 隨附的 Linux 3.18.120 核心在建置時關閉了虛擬化支援。

Chrome 客體啟動工具列與本機頁面時，會在背景取得或更新 DHCP 租約。只有區域網路的租約也能生效，後續租約可更新預設閘道與 DNS。開發驗證中，ARM64 硬體虛擬機的人為 DHCP 延遲為 25 秒，可點擊本機頁面的時間從 26.09 秒縮短至 0.85 秒。

Chrome 接收端會把預讀區內完整的 Hextile 矩形整理為最多 16 個背景色帶和 8 個細節格。細節格可包含彩色子矩形、沿用的前景色或原始像素。先檢查整塊資料是否收齊及能否容納，再依序繪製細節並裁掉未變動的邊界。所有區域都確認後才推進讀取位置，一次上鎖提交。資料分段或超過容量時，由一般解碼器從原處接手。兩條路徑共用旗標判讀、顏色繼承及幾何邊界檢查。

以 Linux x86-64 及 ARM64 回放錄製的 7 批啟動、59 批分區更新、52 批捲動畫面。每批接收位置、重繪通知與整張畫格的累積像素指紋均與調整前一致。前兩組的矩形動態暫存峰值由 260,848 降至 8,704 位元組，密集捲動維持 261,696 位元組。另有固定容量的堆疊結構，區塊與像素 8,648 位元組、來源描述 192 位元組、變動區 1,216 位元組。這些數字不含畫布、GPU 或程序的其他記憶體。

對 `tests/browser_damage_benchmark.c` 的測試程式傳入 `--mixed`，可在 959 × 68 的矩形內重播純色、兩格、八格及 240 格細節。每輪 1,000 次，交錯執行前後版本各七輪，取每次接收端 CPU 時間中位數。兩格細節時，NVIDIA 站台由 6.424 降至 2.733 微秒，AMD2-2 由 10.510 降至 4.260 微秒，P10 由 175.266 降至 50.341 微秒。240 格時逐次回到一般解碼器。純色案例沿用原有處理流程，AMD2-2 此次量到 3.985 至 4.173 微秒。這是接收與比對成本，不能用來換算瀏覽器幀率。

編譯 `tests/browser_framebuffer_smoke.c` 時加上 `-DAGENTICOS_TEST_BROWSER_SANDBOX`，即可從獨立的測試用 `$HOME/browser-profile` 目錄執行 `--chrome`、`--chrome-viewport` 和 `--chrome-motion`，第二個參數為原生 Chrome 啟動器。沙箱內使用 `/tmp/browser` 對應該目錄。未指定此旗標時，沿用原本的暫存資料夾。

較早的純色帶基準測試中，NVIDIA 站台交錯重播三輪，每輪 500 次 900 × 560 雙欄合成矩形，重複畫面的每次 CPU 時間中位數由 57.07 降至 25.75 微秒，左上色塊更新由 56.94 降至 25.20 微秒。這兩組輸入都不需展開 2,016,000 位元組的整塊暫存。量測僅涵蓋接收端，不含網路、瀏覽器排版與桌面合成。可用 `tests/browser_damage_benchmark.c` 重播。

Chrome 的接收端依矩形大小配置暫存區，將同一列連續的 Hextile 純背景色塊一起填色。在 P10 上重播從 960 × 520 的 Chrome 測試頁擷取的 66 個矩形，七幀畫面逐幀一致。五輪各重播 120 次，每次重播的接收執行緒 CPU 時間中位數由 11.30 降至 8.60 毫秒。這段資料需要的解碼暫存容量由 1,996,800 降至 261,120 位元組，實測程序常駐記憶體約為 2.1 MiB。

Chrome 桌面接收端支援 RFB CopyRect。當顯示伺服器指出新位置與既有畫面相同，桌面會直接搬移那塊像素。在隨 Chrome 提供的 Xtigervnc 上，移動測試視窗、在視窗內捲動、再移動視窗，共三次畫面變化的傳輸量從 116,363 降到 817 位元組。四張 960 × 520 畫面都與 X 伺服器的畫素逐點相同。使用真正的 Chrome 測量，浮動視窗拖曳的三輪傳輸量中位數從 324,166 降到 80,765 位元組。正式最大化視窗的滾輪捲動均走 Hextile。[RFB CopyRect 規格](https://www.rfc-editor.org/rfc/rfc6143.html#section-7.7.2)

Chrome 接收端遇到密集更新，會先檢查外接矩形能否縮小。兩個對角都變動時直接保留整區。固定側欄、頁首和頁尾只有在逐列確認相同後才會略過。中央取樣只用來決定是否直接查找外框，沒有取樣到的像素仍受完整比對保護。上下捲動、水平重疊搬移與單色背景沿用原有列距和複製方向。

NVIDIA 站台以 `tests/browser_damage_benchmark.c` 在 960 × 600 畫面交錯重播新舊版本，每版八輪、每輪 400 次。每次以 CopyRect 上捲一列，依登記範圍同步索引圖層，再補入底列。左右各固定 320 像素時，每次同步由 575,040 降為 191,680 像素，CPU 時間中位數由 81.95 降為 48.24 微秒。各固定 160 像素時同步 383,360 像素，CPU 時間由 54.88 增為 58.69 微秒。無側欄時由 54.91 變為 54.94 微秒。另測原始矩形含固定側欄與頁首的接收端處理，登記範圍由 576,000 降為 317,440 像素，CPU 時間由 32.91 增為 44.42 微秒。以上不含網頁排版、傳輸或 GPU 輸出。

Chrome 接收端對小於全畫面六分之一的區域裁掉相同邊界後，若仍有至少 16,384 個像素，長寬比達四倍的區域沿長軸分成兩塊。其餘區域在中心橫向 16 個像素相同時分成四塊，各自裁切後交給既有區域合併流程。中心取樣只用來決定是否細分，保留奇數寬高的尾端。

`tests/browser_damage_benchmark.c` 的雙點、四角和雙欄案例，需重繪的像素分別從 58,916、70,941 和 65,637 降到 2、5,136 和 442。雙欄的 CPU 判定時間中位數在 NVIDIA 由 4.338 增至 6.256 微秒，在 AMD2-2 由 4.583 增至 6.743 微秒。測量範圍僅含變更偵測，實際幀率還取決於合成與顯示成本。

當 Chrome 兩張畫格的列距都等於比較寬度時，前一列右側與下一列左側相鄰。x86-64 接收端在確認 CPU 支援 AVX2 且作業系統保存 YMM 暫存器後，會合併驗證寬度合計至少 64 像素的側欄。首列左側與末列右側各自檢查，跨列區間遇到差異就回到逐列裁切。其他處理器、局部更新的不同列距與單色背景沿用通用流程。這項最佳化不另配置畫格暫存。

NVIDIA 站台以 `tests/browser_damage_benchmark.c` 交錯測量上版逐列比對和新版跨列比對，每版八輪，每輪 400 次。960 × 600、兩側各 160 像素時，單獨比對邊界的 CPU 時間中位數從 11.94 降到 5.61 微秒。含 CopyRect 搬移及索引圖層同步時，兩側各 160 像素從 57.47 降到 51.43 微秒，各 320 像素從 47.26 降到 34.74 微秒。無側欄時不進入新路徑，從 54.29 變為 54.47 微秒。這些測量不含網頁排版、傳輸和 GPU 輸出。

Chrome 現可用 RRE 傳送純色矩形，照片與複雜內容仍優先使用 Hextile。P10 在區網測試頁連續點擊六次，關閉客體診斷探針後，從收到更新標頭至收齊像素的中位數由 1.516 降到 0.569 秒。從送出點擊算起，後五次的中位數由 4.288 降至 3.676 秒；首次點擊由 6.227 增至 6.902 秒。

收到整塊純色時，Chrome 的原生接收執行緒可以直接寫入畫布。P10 重播實際點擊資料，每幀的接收端 CPU 時間由 454 降至 350 微秒。960 × 520 單色畫面更新所需的區域暫存由 1,996,800 位元組降至零。含文字的混合畫面仍會按需使用暫存。

Hextile 解碼器會一次讀取同一格的子矩形，再依序填色。用真正的最大化 Chrome 滾輪操作錄製畫面，在 P10 交錯回放五輪，接收執行緒 CPU 時間的中位數在單格捲動時從 86.41 降到 34.85 毫秒，連續四格捲動時從 168.89 降到 66.81 毫秒。每個操作結束都核對全畫面像素。計時只涵蓋接收和解碼。

實際 Chrome 捲動這個文字頁時，約 91% 的 Hextile 子矩形只有一個像素。接收端會直接取得已在緩衝區的單位元組旗標，並沿列距填入只有一像素寬的色塊。在 P10 交錯重播六輪後，單格捲動的接收與解碼 CPU 時間由 34.95 降至 30.38 毫秒，四格由 66.87 降至 58.25 毫秒。四個操作階段各自核對全部 499,200 個像素。

Hextile 解碼器直接讀取既有的 16 KiB 接收緩衝區，資料不足才補讀。每格最多 1,530 位元組的子矩形清單可直接解析。完整的 16 × 16 色塊採固定寬度填背景，獨立色彩的單像素子矩形可直接寫入，邊緣格與較大的子矩形都會核對幾何範圍。[RFB Hextile 規格](https://www.rfc-editor.org/rfc/rfc6143.html#section-7.7.4)

以先前從 P10 擷取的 960 × 520 啟動及捲動畫面交錯重播八輪，每輪十次。下表為每次重播的接收執行緒 CPU 時間中位數。x64 與 ARM64 分別逐位元組核對七個啟動畫格及 52 個捲動畫格。矩形暫存峰值在啟動與捲動分別為 261,120 和 261,696 位元組。

| 量測環境 | 啟動片段 | 捲動片段 |
| --- | ---: | ---: |
| ARM64 Linux | 1.095 → 1.027 毫秒 | 8.867 → 6.841 毫秒 |
| Local_NVidia x64 實機 | 0.886 → 0.903 毫秒 | 6.821 → 4.889 毫秒 |

Chrome 收到大型原始像素矩形時，會直接將剩餘資料讀進目的緩衝區。在 P10 把同一份七幀 Chrome 畫面以原始矩形回放，五輪測得接收執行緒每次回放的 CPU 時間中位數從 15.92 降到 13.88 毫秒。原 Hextile 編碼兩版均約 8.70 毫秒，最後畫面校驗值一致。

Chrome 的慢速畫面更新會分批通知桌面。第一張畫面完成後，已完整收到的矩形可以先顯示，快速收齊的同一批資料只通知一次，空批次也會繼續要求後續更新。將六次 Chrome 點擊的收包時序在 P10 實機重播，從收到更新標頭到第一塊可呈現的色帶，中位數由 570 降至 49 毫秒。既有驗色位置的中位數仍為 570 毫秒，最後的畫面逐像素相同。

Chrome 的 RFB 接收端與桌面合成器之間會保留最多四塊更新區域。分散的區域各自縮放，密集的更新可共用取樣表。以 871 × 451 視窗交錯量測九輪，每輪各重播十次。P10 錄製的 52 幀 Chrome 捲動資料，桌面縮放耗時中位數在 ARM64 Linux 由 1.851 降至 1.828 毫秒，在 Local_NVidia x64 由 1.311 降至 1.193 毫秒。測試頁四角同時變色時，分別由 2.680 降至 0.279、1.953 降至 0.204 毫秒。四角測試的 55 幀合計標記重繪的邏輯像素由 18,284,474 降至 1,568,346。兩種架構各核對 110 幀啟動、捲動與分散更新輸出，局部重繪與整張畫面重新縮放逐像素一致。計時涵蓋桌面縮放處理，實體面板與瀏覽器客體的耗時另計。

Chrome 收齊並解碼大型 RFB 矩形後，會先檢查是否只有局部像素改變，再縮小複製與提交給桌面的範圍。密集變更與一般尺寸的矩形沿用整塊更新。以 960 × 520 的測試來源在兩側各變更一個 3 × 4 像素區域，排除首幀後，871 × 451 的桌面視窗每次重繪範圍由 380,142 降至 406 像素。交錯測試七輪，每輪各重播 15 次。每次回放包含 17 幀，桌面縮放的 CPU 時間中位數在 ARM64 容器由 1.235 降至 0.102 毫秒，x64 容器由 1.443 降至 0.136 毫秒。實際捲動錄製在兩版標記的範圍相同，接收與縮放合計的 CPU 中位數分別由 9.13 增至 9.54、12.24 增至 12.37 毫秒。前後回放均與完整重繪逐像素相符。[RFB 畫面更新格式](https://www.rfc-editor.org/rfc/rfc6143.html#section-7.6.1)

桌面只有一個待更新區域時，可直接判斷是否與新區域合併，沿用原有的重疊規則和 8,192 像素上限。由 P10 的 Chrome 捲動錄製取得 1,005 次合併輸入，其中 424 次符合這條路徑。在 Linux 容器交錯量測九輪，每輪回放各 2,400 次。各輪以每次合併呼叫的平均 CPU 耗時比較，中位數在 ARM64 由 23.86 降至 19.40 奈秒，x64 由 41.37 降至 29.65 奈秒。兩種架構各以 110 幀的啟動、捲動與分散更新回放核對畫面，局部重繪均與完整縮放逐像素一致。這項計時只涵蓋區域合併。

P10 的 Chrome 可與 WebView 共用 100 Hz 客體核心。共用執行環境另附一份含網路模組的 Chrome 開機檔，本次建置占 1.41 MiB。啟動器會檢查兩個套件的基底核心雜湊，並固定本次使用的版本目錄。舊套件或缺少配對檔案時會載入 Chrome 隨附的核心。

100 Hz 客體核心已更新至 `6.18.66-0-virt`。建置以同版 Alpine 的修補檔與組態為基礎，核對除了週期計時器以外的設定一致，並重新產生兩份配對的 initramfs。

2026-12-03 在 P10 以相同唯讀 Chrome 系統碟、全新設定磁碟與隔離區網測試。1,000 Hz 對照組開啟工具列用了 200.50 秒，100 Hz 兩輪分別為 186.89 與 185.27 秒。測試頁第一次點擊至變色由 10.07 秒降至 6.48 與 3.64 秒。關窗至客體退出由 25 秒變為 26 秒，三輪均正常退出。從顯示連線就緒到出現工具列，QEMU 約用滿一個 CPU 核心，這段時間每輪實際讀取儲存裝置共 0 至 4 KiB。主機檔案快取由 Linux 管理。

按 Chrome 視窗右上角的關閉鈕後，桌面可繼續操作。顯示服務會等 Chrome 保存設定並退出，再由客體同步設定磁碟。可在 Chrome 的 Linux 建置環境執行 `sh tests/browser_session_smoke.sh`，驗證顯示連線中斷時的關閉順序。

Chrome 關閉後會將設定碟中至少 1 MiB 的連續閒置區段交還主機。主機檔案系統支援釋放檔案區段時，下次啟動仍可使用同一份設定，實際磁碟占用也會下降。P10 內部儲存使用的舊核心缺少這項能力。若要在 P10 取回空間，可先關閉瀏覽器，再執行 `agenticos-ext4-copy 來源.ext4 新副本.ext4`，建立只包含已用區塊的獨立副本。

2026-12-02 在 P10 關閉預熱、每次重啟客體測量。Chrome 各用全新的測試設定碟，從啟動到收到工具列畫格，原版為 260.84 秒，調整後為 199.73 秒。這台平板的單執行緒指令模擬改用一個 Cortex-A55 虛擬 CPU。Chrome 內容可見時，桌面收到畫格通知就會喚醒，縮放畫面時各列共用水平取樣位置。將 960 × 520 畫面縮放到 871 × 451，三輪實測的每幀中位數由 2.39 降為 1.74 毫秒。[QEMU 指令計時與虛擬 CPU 排程](https://www.qemu.org/docs/master/devel/multi-thread-tcg.html)

Chrome 與縮放中的 WebView 現在會一起處理相鄰的四個像素，相同來源列在放大時可直接重用。P10 冷開 Chrome 載入測試頁後，六次真實點擊的回傳畫面都以 871 × 451 視窗繪製。每幀縮放中位數由 1.829 降至 1.250 毫秒，兩個版本的每一個像素都相同。這次冷啟到頁面可操作為 182.816 秒，後五次從點擊到桌面畫布顯示正確顏色的中位數為 3.557 秒。這段等待主要發生在客體回傳畫面之前。

同機的 WebView 保留兩個虛擬 CPU，在 P10 軟體繪圖客體中縮短 LLVMpipe 編譯著色器的時間。320 × 200 的測試頁以 JavaScript 綁定完成的畫格判定可操作，兩輪原版為 92.35、94.19 秒，調整後為 91.83、90.16 秒。第一次點擊到變色原為 42.84、41.36 秒，調整後為 13.73、13.35 秒。連續點擊的那一輪，後三次的中位數從 0.86 秒增加到 1.26 秒。計時包含新客體啟動，主機檔案快取由 Linux 管理。[Mesa LLVMpipe](https://docs.mesa3d.org/drivers/llvmpipe.html)

WebView 在封裝時也會準備常用控制項、SVG 與 Canvas 的著色器快取。P10 以正式計算機 App 交錯測四次，啟動到按鍵可操作的中位數由 96.22 降至 87.21 秒，啟動到看到第一個計算結果由 104.25 降至 96.50 秒。若從按下第一個按鍵才開始計時，則由 8.02 增至 9.30 秒。這組快取作用於隔離客體內的 llvmpipe，桌面再以 Vulkan 合成視窗。內建快取的檔案內容在 ARM64 合計增加約 250 KiB，在 x64 約增加 102 KiB。

新版快取加入通用選擇面板。P10 的軟體模擬客體取得相符的新版快取後，WebKit 使用 320 × 96 像素分塊；其他平台及舊包使用 WebKit 自選大小。以 P10 預設的 868 × 492 計算機視窗各冷啟動一次，能操作的首幀由 88.41 降到 82.04 秒，從按下第一個按鍵到顯示結果由 4.71 降到 3.19 秒，合計由 93.12 降到 85.23 秒。320 × 200 小窗每種設定各兩輪，首點中位數由 9.36 降到 5.02 秒。分塊前後的透明斜虛線會有局部抗鋸齒取樣差異。在 868 × 492 的兩張對照畫面中，差異像素均少於 0.03%，放大核對未見連續接縫。

建置 P10 WebView 套件時，再用 800 × 480 視窗繪製通用介面，讓唯讀快取涵蓋較大視窗的常用著色器。以同一台 P10 的 868 × 492 計算機視窗交錯冷啟動四次，每版各兩次。可操作首幀中位數由 85.88 降至 78.32 秒，從啟動到顯示第一個按鍵結果由 88.97 降至 81.61 秒。單獨量首點，從按下到顯示結果由 3.10 增至 3.29 秒。QEMU 的峰值常駐記憶體減少 14.8 MiB，關閉 App 後客體退出。

另一次用平板現行啟動器交錯比較 92 與 95 個著色器快取鍵，每版各冷開兩次。可操作首幀中位數為 82.00 與 81.62 秒，首次按鍵到顯示結果為 3.15 與 3.11 秒。95 鍵版本的 QEMU 峰值常駐記憶體中位數少約 18 MiB。這次首幀差距只有 0.39 秒，冷啟動仍約需 82 秒。

P10 實測先還原前一輪的測試分頁，再點關閉。客體約 33 秒後退出，從平板設定磁碟唯讀查得 Chrome 寫入的結束狀態為 `Normal`。X64、ARM64 發行映像各自以全新設定檔測得相同結果。另在 ARM64 開啟兩個 Chrome 視窗並中斷顯示通道，瀏覽器寫入 `SessionEnded`。

TB-X705F 在第一個 DNS 無回應的 Wi-Fi 上完成了觸控測試。正式套件從 eMMC 重新開機後，第 246 秒擷取到 Chrome 工具列。這次僅輸入網域時遇到 HTTPS 升級警告，從網址列重新輸入 `https://example.com/` 後，第 568 秒擷取到網頁內文。另兩次直接輸入完整 HTTPS 網址，分別在第 405、502 秒擷取到內文。點開 Chrome 網站資訊後，實機顯示「Connection is secure」。X64、ARM64 發行映像另在 QEMU 以全新設定磁碟開啟 Chrome 版本頁及同一個 HTTPS 網址。

終端機提供互動式 PTY、捲動、實體與觸控鍵盤，使用一般 Linux 帳號。可用 `ip`、`ss`、`ping`、`traceroute`、`dig`、`host`、`nslookup` 診斷網路，使用 `curl`、`wget` 存取網站，或以 OpenSSH 的 `ssh`、`scp`、`sftp` 連接自己的主機與傳送檔案。`ssh-keygen` 可建立登入金鑰。主控台及 Agent 可用 `metrics` 取得本機感測資料，用 `netinfo` 取得介面位址。

### 影片生成

在「應用程式」→「影音」開啟「影片生成」。可設定提示詞、解析度、片長及選填的起始與結尾影格。模型與解析度可能需要大量記憶體，可先按「估算記憶體」。同一帳號一次執行一個影片工作，關閉視窗後仍可重新開啟查看進度或取消。完成的有聲 WebM 影片會儲存在 `~/Videos/AgenticOS`，可從 App 開啟資料夾。

以 `scripts/build-linux-h3.sh X64` 或 `scripts/build-linux-h3.sh ARM64` 建置對應的 Alpine 原生引擎。將產生的壓縮檔解到桌面執行帳號的 `~/.local/share/agenticos/h3`，或由管理員解到 `/opt/agenticos/h3` 供全系統使用。引擎依賴 `libstdc++`、`libgcc`、`libgomp`、`vulkan-loader` 及相容的 Vulkan 驅動。[H3 引擎與上游版本](https://github.com/nihui/h3-ncnn-vulkan/releases/tag/20261201)

在「模型與影像 → 下載模型」可選擇文字轉影片（約 127.5 GB），或加上首尾影格模型（約 130.4 GB）。App 會先檢查可用空間，再顯示下載與校驗狀態。暫停後，選回相同的目錄及模型組合即可續傳。模型預設放在 `~/.local/share/agenticos/h3/models/h3`，也可透過「瀏覽」選取其他以 `h3` 結尾的絕對路徑。首尾影格支援 PNG、JPEG 與 WebP。[模型檔案與授權](https://huggingface.co/nihui-szyl/h3-ncnn) · [H3 影像讀取格式](https://raw.githubusercontent.com/nihui/h3-ncnn-vulkan/999ff0f103dcb24936e283babb376a697807be1f/src/image_io.cpp)

原生檔案選擇視窗支援選檔或選資料夾、限制副檔名、切換隱藏項目與輸入絕對路徑。目錄在背景讀取，完成後以清單呈現。按 Esc 或關閉視窗會取消選擇。確認時由檔案服務使用桌面帳號核對檔案類型與存取權限，再將路徑傳回開啟視窗的應用程式。[macOS 檔案選擇面板](https://developer.apple.com/documentation/appkit/nsopenpanel) · [Windows 檔案選擇對話框](https://learn.microsoft.com/en-us/windows/win32/shell/common-file-dialog)

終端機可用 `agenticos --video probe` 檢查環境，加上 `--keyframes` 可檢查首尾影格模型。使用 `agenticos --video download-models text|keyframes [模型目錄]` 下載或續傳。以 `agenticos --video estimate --prompt 'A rotating red teapot'` 估算記憶體，或以 `generate` 產生影片。加入 `--output` 可指定 WebM 或 MKV 的絕對路徑。

### 文字輸入與剪貼簿

取得焦點的欄位顯示閃爍的插入游標。持續編輯長文字時，欄位會保留末端在可視範圍內。點狀態列的鍵盤圖示可顯示或收起螢幕鍵盤，切換時保留目前輸入欄位。若鍵盤蓋住正在編輯的欄位，文字末端與游標會顯示在鍵盤上方，密碼與金鑰沿用欄位的遮蔽顯示。系統欄位共用右鍵選單與四語標籤。可用 Ctrl+C、Ctrl+V 或 Command+C、Command+V 複製整個一般文字欄位或貼上純文字。觸控可使用螢幕鍵盤上方的剪貼簿按鈕。API 金鑰、密碼及金庫的敏感輸入只提供貼上。

一般欄位的插入游標每次閃爍最多改寫 44 個邏輯像素。游標出現在新位置時立即點亮，超出視窗內容範圍時保留可見部分。局部更新會合併滑鼠、插入游標與等待動畫的區域，並沿用既有的 Vulkan 或軟體輸出。被上層視窗完全覆蓋的區域會停止更新。游標跨越圖層索引或抗鋸齒輪廓時沿用完整繪製。

VirtualBox 透過 Linux 的 `vboxguest` 驅動交換 UTF-8 文字及點陣圖片。可從 VirtualBox 的「裝置 → 共用剪貼簿」設定方向。從宿主機複製圖片後，可在檔案管理員貼上並儲存為 PNG，也可貼到小畫家。從小畫家複製畫布時，也會提供點陣圖片給宿主機。宿主機傳入的點陣資料上限為 32 MiB。x64 使用核心套件內的驅動，ARM64 附上與隨附 Linux 核心 ABI 相符的模組。[Oracle VirtualBox 共用剪貼簿](https://docs.oracle.com/en/virtualization/virtualbox/7.2/user/guestadditions.html)

Chrome 與原生工具視窗可用 Ctrl+C、Ctrl+V 互相複製純文字，也能從視窗標題選單的「Chrome 工具」執行複製與貼上。系統會在使用者發出貼上指令時，透過 Chrome 的本機顯示通道提供這次要貼上的文字。Chrome 完成複製後，文字進入系統剪貼簿，可貼到對話、文字編輯器和終端機。文字支援四種系統語言，沿用 16 KiB 的容量限制。[RFB 剪貼簿協定](https://github.com/rfbproto/rfbproto/blob/master/rfbproto.rst#extended-clipboard-pseudo-encoding)

使用支援圖片剪貼簿的 Chrome 套件時，從小畫家或截圖工具複製圖片後，可按 Ctrl+V 或從「Chrome 工具」執行貼上，把圖片貼到可接收圖片的網頁欄位。若要把網頁圖片帶回桌面，先在 Chrome 選「複製圖片」，再從「Chrome 工具」選「匯入 Chrome 已複製的圖片」。匯入後可貼到小畫家或檔案管理員。圖片使用 PNG，上限約 3 MiB。系統只在操作時傳輸圖片，螢幕鎖定、操作取消或剪貼簿更新時會捨棄過期的結果。[X11 選取資料與分段傳輸](https://xorg.freedesktop.org/archive/X11R7.6/doc/xorg-docs/specs/ICCCM/icccm.html#INCR_Properties)

使用支援匯入的 Chrome 套件時，從「Chrome 工具」選「匯入下載」，可把預設下載資料夾內已完成的檔案匯入桌面帳號的 `~/Downloads/Chrome`，並在檔案管理員開啟。匯入時會顯示等待動畫。同名檔案會加上編號，已匯入的版本可以重複辨識。Chrome 的原始下載可繼續從 Ctrl+J 管理。使用較早的瀏覽器套件時，「Chrome 下載」會開啟瀏覽器的下載頁。

支援上傳準備的 Chrome 套件可從「Chrome 工具」選「準備上傳檔案」，再由系統檔案選擇器選取一或多個檔案，系統將副本放在 Chrome 私有的 `Uploads` 資料夾。開啟網頁的上傳欄位時，可從 Chrome 家目錄內的 `Uploads` 選取檔案，再由使用者送出。傳輸沿用 Chrome 的本機通道，檔案只在選取確認後開始複製。同名檔案會自動加編號。

在 Chrome 視窗內可用滑鼠拖曳選取文字或移動網頁的捲軸，也可使用滾輪與右鍵選單。拖曳時即使指標移出視窗，放開按鍵也能結束操作。在標題列按右鍵可開啟系統視窗選單。滑鼠指標由桌面繪製，可獨立於 Chrome 畫格更新。顯示通道忙碌時會合併連續的指標移動，按鍵及滾輪事件依序傳送。[RFB 指標事件](https://github.com/rfbproto/rfbproto/blob/master/rfbproto.rst#pointerevent)

Chrome 會依 AgenticOS 視窗內容區的實際尺寸調整內部顯示。改變視窗大小時，網站依新寬度重新排版，保留原有的網站縮放偏好。超過 1920 × 1200 的內容區按比例調整內部畫格。顯示服務拒絕尺寸時，沿用既有畫格縮放。[RFB ExtendedDesktopSize](https://github.com/rfbproto/rfbproto/blob/master/rfbproto.rst#extendeddesktopsize-pseudo-encoding)

檔案管理員與小畫家共用 AgenticOS 桌面剪貼簿。在檔案管理員選取檔案或資料夾後按 Ctrl+C，可到其他分頁或視窗按 Ctrl+V 貼上。搜尋結果也能使用 Ctrl+C、Ctrl+X 或右鍵選單。複製單張圖片檔後，可在小畫家貼到畫布。在小畫家複製畫布後，可貼到另一張畫布，或貼到檔案管理員另存 PNG。目的資料夾已有同名的剪貼簿圖片時，系統會自動加編號。鎖定螢幕時會清除 AgenticOS 工作階段內的剪貼簿。檔案與資料夾可在 AgenticOS 內複製或移動。

檔案管理員的複製、製作副本和 `agenticos --files copy` 共用 Linux 複製流程。支援 reflink 的磁碟區可用寫入時複製共用資料區塊，後續寫入各自保存。跨掛載點時，來源檔案系統若能指出稀疏檔空洞，系統只複製有資料的區段並保留邏輯大小。節省的空間取決於目的檔案系統對稀疏檔的支援。其他檔案沿用串流複製。進度以邏輯位元組計算，副本會在完整寫入後才出現在目的目錄。ARM64 與 x64 容器把 256 MiB 稀疏映像從 tmpfs 複製到 overlayfs 時，副本配置量皆由 256 MiB 降到 8 KiB，逐位元組比對相同。[Linux reflink](https://man7.org/linux/man-pages/man2/ioctl_ficlonerange.2.html) · [Linux 稀疏檔區段](https://man7.org/linux/man-pages/man2/lseek.2.html)

從左上系統選單或螢幕鍵盤上方的記錄圖示開啟「剪貼簿記錄」，也可按 Ctrl+Super+V，或在桌面帳號執行 `agenticos --clipboard-history`。啟用後，記錄會保留本次桌面工作階段最多 20 筆不同的複製文字。輸入關鍵字可搜尋全部文字，點選結果或按 Enter 可重新複製整筆內容，再用 Ctrl+V 貼上。VirtualBox 主機傳入的貼上文字沿用一般貼上流程。[macOS 剪貼簿記錄](https://support.apple.com/en-hk/guide/mac-help/mchl40d5b86b/mac) · [Windows 剪貼簿記錄](https://support.microsoft.com/en-us/windows/apps/using-the-clipboard)

要合併多筆文字，點第一筆右側圖釘旁的選取圖示，或用方向鍵移到該筆後按 F8。接著可直接點其他列或按 F8 加入、移出選取。左側數字表示複製順序。搜尋詞改變時仍保留已選項目，包括目前被篩掉的文字。按 Enter 或上方複製圖示，會依選取順序以換行串接，再用 Ctrl+V 貼上。按 Esc 取消選取，再按一次關閉視窗。

上方顯示選取筆數與合併後的 UTF-8 位元組數，含分隔換行。超過 16 KiB 時保留原剪貼簿，可取消部分項目後再複製。切換範圍或記錄清單變動時會取消選取，避免依舊位置取錯文字。合併僅供桌面操作，MCP 狀態查詢仍不會取得文字。

點選「全部／已釘選／未釘選」可切換範圍，也可按 F7 順向切換或 Shift+F7 反向切換。切換時保留搜尋詞。沒有搜尋詞時，右側顯示目前範圍的筆數與記錄容量。搜尋時則顯示符合筆數與目前範圍的總筆數。取消釘選會把該筆移回一般記錄。若要批次清除，請切換至「全部」。

```sh
agenticos --clipboard-history pinned
agenticos --clipboard-history unpinned
agenticos --clipboard-history all
agenticos --clipboard-history status --json
```

前三條指令開啟對應的篩選頁。Agent 可透過本機工具或 MCP 呼叫 `desktop_open_clipboard_history`，指定 `view` 為 `all`、`pinned` 或 `unpinned`。工具只回傳開啟結果與請求的檢視，不提供記錄內容或清除操作。記錄關閉時會顯示啟用提示。唯讀工具 `desktop_clipboard_history_status` 和 `status --json` 回傳開關 `enabled`、總筆數 `count`、釘選筆數 `pinned`、容量 `limit`、記錄狀態 `recording`、暫停狀態 `paused`、模式 `pause` 及剩餘秒數 `remaining_seconds`，不會取得文字、檔名、圖片或搜尋詞。這些操作均要求桌面已解鎖，且不會自動啟用記錄。

按 F5 暫停或恢復，Shift+F5 輪切時長。記錄只在新增入口檢查暫停狀態，切換模式保留項目版本、釘選和合併選取。桌面小工具收起預覽，放開時只會複製按下時已顯示且版本相符的項目。倒數使用系統休眠計時來源。桌面通道保留 `cstatus` 的六位元組格式。`cstatus2` 的第二個位元組為 2，另附模式一位元組（0 正常、1 手動、2 至 4 依序代表 5、15、60 分鐘）及大端序兩位元組剩餘秒數。只有唯讀狀態查詢遇到舊版拒絕時才降版。變更回覆包含同一份狀態，桌面鎖定或記錄關閉時拒絕。[操作與工具說明](docs/clipboard-merge.md#暫停新增記錄)

點項目右側的圖釘，或選取後按 F6，可釘選或取消釘選。釘選項目排在最前方，後續複製會優先淘汰最舊的未釘選項目。20 筆都已釘選時，新複製的文字仍可正常貼上，取消釘選即可讓後續複製加入記錄。可移除單筆、清除全部，或點工具列的時鐘圖示只清除未釘選項目。在已解鎖的桌面帳號可執行 `agenticos --clipboard-history clear` 或 `agenticos --clipboard-history clear-unpinned`，指令只回報操作狀態。所有記錄都暫存於記憶體，鎖定螢幕、關閉記錄或結束桌面工作階段時會一併清除。

在已解鎖的桌面帳號可用 `指令 | agenticos --clipboard-text set` 將 UTF-8 文字複製到桌面剪貼簿，再用 `agenticos --clipboard-text get` 原樣輸出有效的剪貼簿文字。指令保留換行與 Tab，CRLF 沿用桌面剪貼簿的換行正規化，並共用 16 KiB 上限。啟用剪貼簿記錄且未暫停時，複製的文字也會列入記錄。[Windows 終端機剪貼簿寫入](https://learn.microsoft.com/windows-server/administration/windows-commands/clip) · [PowerShell 剪貼簿讀取](https://learn.microsoft.com/powershell/module/microsoft.powershell.management/get-clipboard)

### 憑證金庫

在「系統設定 → 系統 → 憑證金庫」可透過原生視窗新增、檢視、編輯或刪除 HTTPS 網址、IP、SSH 與 SFTP 項目。終端機可用 `/opt/agenticos/agenticos --vault` 管理同一份金庫。Agent 需要憑證時會呼叫 `vault_request` 開啟金庫視窗，預填名稱、類型、目的地及連接埠。使用者先核對目的地，再於視窗內輸入帳密、權杖或填入本機私鑰路徑。同名項目與預填目的地不符時，金庫要求改用其他名稱。SSH 和 SFTP 需要從可信管道核對主機公鑰，再填入公鑰的類型與 Base64 欄位。

按 Tab 或 Shift+Tab 可在清單、輸入欄和操作按鈕間移動，藍框標示目前焦點。在清單或選項中用上下方向鍵移動，Home／End 跳到首尾，Page Up／Page Down 切換憑證清單頁面。Enter 開啟已選憑證的詳細內容，Enter 或空白鍵可執行取得焦點的按鈕。確認畫面起始焦點在「取消」，要確認時先按 Tab。[macOS 鍵盤操作](https://support.apple.com/en-au/guide/mac-help/mchlc06d1059/27/mac/27) · [Windows 鍵盤操作指南](https://learn.microsoft.com/en-us/windows/apps/design/accessibility/keyboard-accessibility)

金庫以本機密語經 Argon2id 衍生金鑰，並用 AES-256-GCM 加密保存。視窗遮蔽敏感欄位，這些欄位可貼上但無法複製。每次授權一個項目，有效期五分鐘。可用「結束授權」、關閉金庫視窗或鎖定螢幕立即結束授權，CLI 則可按 Ctrl+C 結束。金庫透過本機 Unix socket 核對程式身分，Agent 僅能列出已授權的名稱和類型，或取得該項目的連線驗證結果。[Argon2id 規格](https://www.rfc-editor.org/rfc/rfc9106.html)

HTTPS 執行 HEAD 並回報狀態碼。SSH 驗證主機公鑰及登入，SFTP 另驗證檔案傳輸子系統是否可用。兩者回傳連線狀態。一般 IP 項目用於本機記錄，可在金庫查看。Agent 開啟輸入視窗後會說明正在等待。使用者授權後，可回到對話請 Agent 重試。

### 切換 AI 供應商

在「系統設定 → 連線 → AI 供應商」選擇另一家供應商後，可保留或移除目前的設定。畫面以「已儲存」標示保留的供應商，選取後可直接啟用。新供應商還未設定時，完成金鑰與模型設定後才切換。切換成功時會一次更新使用中的供應商及保留清單。

### 桌面 Agent 對話網頁

[對話網頁安裝與管理](linux/chat-web/README.md) 說明如何在 x86-64 設備獨立管理 HTTP 8080 與 HTTPS 8443。兩者預設關閉。網頁沿用設備擁有者的登入帳密，透過桌面 Agent 的 `--reply-send`、`--reply-live`、`--conversation-search` 與 `--conversation-history` 接續對話。生圖和改圖使用相同工作階段，無須提供模型 API 金鑰。

### 本地 AI 對外 API

安裝並啟動本地模型後，從安裝完成頁或「系統設定 → 連線 → AI 供應商 → 本地 AI」開啟「對外 API」。開關預設關閉。開啟後，畫面會顯示區網 Base URL，例如 `http://192.168.1.20:17866/v1`，可點旁邊的複製圖示。點金鑰旁的圖示可查看獨立的對外 API 金鑰。相容 OpenAI 的用戶端可填入這個網址與金鑰，並用 `GET /v1/models` 查詢模型 ID。

支援 `POST /v1/chat/completions`、`POST /v1/responses` 和 `POST /v1/completions`，並轉送模型服務支援的串流輸出。多媒體輸入需使用內嵌資料，所有請求需帶 `Authorization: Bearer <API 金鑰>`。本機桌面與外部用戶端共用同一個模型。服務使用 IPv4 HTTP，供受信任網段的用戶端連線。

#### 對外生成請求負載

外部排程器可用相同 Bearer 金鑰呼叫 `GET /v1/metrics`。這是 AgenticOS 的擴充端點，不會呼叫模型或占用生成名額。當 `busy` 為真時可先選其他 Provider。查詢結果不保留名額，實際送出時仍要處理 HTTP 429。這項統計只涵蓋經過對外 API 的生成請求，無法判斷直接使用本機模型的工作是否正在執行。

| 欄位 | 意義 |
|---|---|
| `completed` | 上游回傳 HTTP 2xx 且回應串流已讀完的次數 |
| `failed` | 取得名額後驗證失敗、上游錯誤或讀取回應失敗的次數 |
| `cancelled` | 生成工作在取得結果前被取消或中斷的次數 |
| `busy_rejections` | 因名額已滿而回傳 429 的次數 |
| `last_duration_ms` | 上一次從取得名額到釋放的毫秒數 |
| `last_http_status` | 上一次上游 HTTP 狀態碼，未收到回應標頭時為 `null` |

在「本地 AI」的對外 API 頁面按 F5 或點選重新整理，即可查看查詢當下的忙碌狀態、最近一次請求的耗時與 HTTP 狀態碼。視窗高度足夠時，頁面也會顯示已完成、失敗、取消與因忙碌而拒絕的次數。顯示金鑰時會暫時隱藏統計，重新整理會收起金鑰。

計數從對外 API 程序啟動起算。模型清單、統計查詢與未通過身分驗證的請求不計入。本機使用 `agenticos --local-ai-status --json` 的 `external_api`，或透過 MCP 呼叫無參數的 `local_ai_api_load`。MCP 的 `enabled` 代表已設定啟用，`load` 為 `null` 表示目前無法確認負載。系統只在 `/run/agenticos-local-ai/api-load.json` 保留最新統計與程序識別資訊，不寫入金鑰、提示詞或回覆。

AgenticOS 防火牆開啟時會依實際監聽狀態加入或移除 TCP 17866 的服務規則。可在防火牆的服務規則中暫停放行。關閉「對外 API」開關會停止監聽，明確開啟後的設定會保留到下次開機。系統管理員也可使用 `agenticos --local-ai-api status`、`on`、`off` 或 `key`。

### 桌面輸入法

狀態列的鍵盤選單依系統語言提供輸入法。繁體中文提供倉頡、注音（大千式）與智慧注音，日文提供羅馬字轉平假名與片假名，韓文提供羅馬字轉韓文。單按左或右 Shift 可在英文與所選輸入法間切換，Shift 搭配字母仍用於大寫。

在「系統語言」、「鍵盤 → 輸入方式」和「語音設定」中，可用方向鍵或 Tab／Shift+Tab 移動焦點。按 Enter 或空白鍵套用反白項目，Esc 關閉視窗。在輸入方式分頁選取其他輸入法或「顯示螢幕鍵盤」後，仍可繼續操作鍵盤視窗。藍色外框代表鍵盤焦點，勾號代表目前正在使用的選項。

倉頡與注音（大千式）組字時可用 ↑、↓ 前後翻頁，或用 Tab 前往下一頁。按 1 至 5 選取當頁的字。一般注音輸入聲調或手動翻頁後才把數字當作選字鍵。智慧注音沿用大千鍵位，每個音節以聲調收尾，一聲按空白鍵。它使用內建詞頻判斷前後詞組，預覽會隨後續輸入重新選字。按 ↑ 或 ↓ 循環切換最後一個音節的同音字，方括號標示目前選擇。Tab 或螢幕鍵盤的「›」開啟候選列，再按可翻頁。按 1 至 5 或點選候選字可直接確認整段。按 Enter 或空白確認，Esc 先取消選字，再按一次取消組字。未選字時，音節結束後再按一次空白也可確認。日文按 Tab 切換假名，日文與韓文按 Enter 或空白鍵確認組字。桌面的可編輯欄位可用 Ctrl+C 和 Ctrl+V。終端機的剪貼簿捷徑見[終端機常用命令](#終端機常用命令)。

使用螢幕鍵盤組字時，點候選列的「‹」「›」可往前、往後翻頁，點字即可確認。日文的「ア」會把組字切到片假名，「あ」切回平假名。點候選列右側的「×」取消組字。智慧注音選字中先回到原本的整句預覽，再點一次才取消整段。組字時按完成鍵會先確認文字，保留鍵盤供繼續輸入。

### 檔案管理

檔案清單按名稱排序時，會把檔名中的連續數字當成一個數值，例如「第2集」排在「第10集」前。左側目錄樹、檔案選擇視窗與依名稱排列的搜尋結果也採用相同規則。快速預覽切換前後檔案時，沿用當前清單的順序。終端機可用 `agenticos --files --sort natural:asc list 目錄` 或 `natural:desc`，也可在條件搜尋指定 `sort:natural:asc`。終端機省略排序選項時沿用原本的檔名順序。 [Windows 檔名中的數值排序](https://learn.microsoft.com/en-us/windows/win32/api/shlwapi/nf-shlwapi-strcmplogicalw) · [GNU 檔名版本排序](https://www.gnu.org/software/coreutils/manual/html_node/Using-version-sort-in-GNU-Coreutils.html)

系統工具套件提供標準 `git`。在終端機可執行 `agenticos --git-status /絕對/目錄` 取得 JSON，或請 Agent「查 Git 工作樹狀態」。`cli.host_git_status` 以桌面帳號讀取分支、提交、與本機追蹤分支的差距，以及已暫存、未暫存、未追蹤和衝突項目。每次附上最多 24 個相對於工作樹根目錄的路徑，更名附原始路徑，非 UTF-8 路徑另附原始位元組。未追蹤的目錄按 Git 的預設方式合併列出。

在 Git 工作樹點選「已暫存」、「未暫存」、「未追蹤」或「衝突」統計卡可篩選變更。再點一次或按 Esc 回到全部，Tab 和 Shift+Tab 可切換分類。同時有兩側修改的檔案會出現在已暫存和未暫存兩類，開啟時優先顯示所選分類的差異。衝突獨立計算。命令列範例為 `agenticos --git-status /絕對/目錄 --filter staged`，可用分類為 `all`、`staged`、`unstaged`、`untracked`、`conflicts`。Agent 可用 `cli.host_git_status_filter`，提供 `path` 和 JSON 字串 `request`，例如 `{"filter":"staged"}`。篩選會在分頁前執行，`matched_paths` 為符合條件的總數。續讀請維持相同分類，命令列在分類後加上起始索引和識別碼，Agent 在原查詢中加入數字 `start` 和字串 `anchor`。

桌面每頁最多顯示 256 筆工作樹變更，以左右方向鍵或右下角箭頭翻頁。按 Enter 查看檔案差異，按 Esc 回到原頁。命令列將上一頁的 `next_start` 和 `anchor` 依序附在目錄後續讀。Agent 呼叫 `cli.host_git_status_page`，提供相同的 `path`、`anchor` 及以 `next_start` 為值的 `start`。`counts` 是整份清單的統計，`omitted` 是後續筆數，`next_start` 為空時已讀完。清單識別碼涵蓋工作樹根目錄、外部轉換停用狀態和 Git 回報的分支及路徑狀態，檔案內容改變但狀態相同時，識別碼可能維持不變。若清單已變更，按 F5 或重新查詢第一頁。查詢期間 Git 停用選擇性的索引寫入及外部轉換指令。套用自訂轉換的工作樹可能與終端機直接執行 `git status` 的結果不同，輸出會標示 `filters_disabled`。子模組回報提交變更。 [Git 工作樹狀態格式](https://git-scm.com/docs/git-status#_porcelain_format_version_2)

在檔案管理員開啟「Git 狀態」後，可點時鐘圖示或按 F6 切換「提交紀錄」。清單每頁在背景載入最多 256 筆提交，顯示主旨、作者與提交時間。按右方向鍵查看較早的提交，按左方向鍵返回，也可以使用右下角箭頭。翻頁期間固定起始 HEAD，按 F5 回到最新紀錄。選取後按 Ctrl+C 或點複製圖示，可複製完整提交識別碼。終端機可用標準的 `git log`，或用 `agenticos --git-history /絕對/目錄` 取得每次最多 32 筆的 JSON。將 `next_start` 和 `anchor` 依序附在路徑後可續讀同一個 HEAD 的紀錄。Agent 可用唯讀工具 `cli.host_git_history` 查詢最近 16 筆，再呼叫 `cli.host_git_history_page`，傳入相同的 `path`、原始 `anchor` 與上一頁的 `next_start` 作為 `start`。當 `next_start` 為空時停止，起始索引上限為 200,000。三個入口皆讀取本機資料，不會向遠端抓取物件。[Git log 手冊](https://git-scm.com/docs/git-log) · [Git 輸出欄位](https://git-scm.com/docs/pretty-formats)

提交紀錄的分段按鈕可切換「全部」、「第一父系」、「僅合併」、「本機分支」和「版本標籤」，也可按 Tab 或 Shift+Tab 循環切換。「第一父系」遇到合併時只沿第一個父提交回溯。「僅合併」列出所有可達的合併提交。切換篩選會從最新版本重新讀取。終端機可用 `agenticos --git-history /專案目錄 --filter first-parent` 或 `--filter merges`。Agent 可呼叫 `cli.host_git_history_filter`，傳入絕對目錄 `path` 和內容為 `{"filter":"merges"}` 的 `request` 字串。續頁時保留篩選條件和回傳的 `anchor`，把 `next_start` 填入 `start`。單一檔案的歷史使用獨立查詢。

「本機分支」按分支名稱排列，以星號標示目前分支，箭頭指向已設定的上游。按 Enter 可檢視該分支最新提交的差異，按 Esc 回到清單。此操作不會切換分支或連線。終端機可執行 `agenticos --git-history /專案目錄 --filter branches`，Agent 可用同一工具傳入 `{"filter":"branches"}`。每個 `commits` 項目含 `branch`、`current` 和選填的 `upstream`。分離 HEAD 時所有項目的 `current` 都是 false。清單的 `anchor` 是整份結果的摘要，查詢提交差異請使用各列的 `id`。若翻頁期間清單有變動，請重新整理。

「版本標籤」依 Git 版本順序由大到小顯示本機標籤，例如 v10 排在 v2 之前。輕量標籤顯示提交主旨，附註標籤優先顯示最外層的附註主旨。按 Enter 檢視最終提交的差異，按 Esc 回到原清單。指向檔案或目錄的標籤不列入提交紀錄。查詢只讀取本機資料，不驗證簽章。

終端機可執行 `agenticos --git-history /專案目錄 --filter tags`，Agent 可透過 `cli.host_git_history_filter` 傳入 `{"filter":"tags"}` 的 `request` 字串。每列的 `tag` 為標籤名稱，`tag_id` 為標籤直接指向的物件編號，`id` 為解析後的提交編號，`subject` 為提交主旨。只有附註標籤提供 `annotation` 主旨。續頁須沿用原來的 `anchor`，若標籤被替換或增刪，請從第一頁重讀。

在工作樹選取檔案，按 F7 或點工具列的「檔案歷史」，可查看該檔案的提交紀錄。已暫存的更名會從原檔名查起。按 Esc 返回工作樹。終端機可執行 `agenticos --git-history /專案目錄 --file src/main.rs`。檔名以工作樹根目錄為基準，按原字元比對。歷史更名由 Git 依內容相似度判斷，大幅改寫後可能無法追溯。

Agent 使用 `cli.host_git_file_history`，傳入工作樹內的絕對目錄 `path`，以及 JSON 字串 `request`，例如 `{"file":"src/main.rs"}`。非 UTF-8 檔名可改用 `file_hex`。續讀時保留相同檔名，在 JSON 中加入 `start` 與 `anchor`，分別使用上一頁的 `next_start` 和首次查詢的版本識別碼。

若要查出某幾行最後由誰修改，可指定工作樹內的絕對目錄、相對於工作樹根目錄的檔名、起始行與行數。例如查詢第 20 至 27 行時執行

```sh
agenticos --git-blame /home/user/project src/main.rs 20 8
```

本機 Agent 可用 `cli.host_git_blame`，傳入相同的目錄 `path`，以及 JSON 字串 `request`，例如 `{"file":"src/main.rs","first":20,"count":8}`。非 UTF-8 檔名可改用 `file_hex`。行號從 1 開始，每次可查 1 至 32 行。預設採用查詢時的 HEAD，行號以該提交為準，不含工作樹尚未提交的編輯。要固定版本，可在命令最後加上完整提交編號，或於 `request` 中加入上次回傳的 `anchor`。

結果的 `ranges` 依行號排序，每段列出起始行 `first`、行數 `count`、來源提交 `id`、作者 `author`、主旨 `subject`、當時的檔名 `original_file` 和原始起始行 `original_first`。檔案更名後，來源檔名可能和查詢檔名不同。輸出不含原始碼行。

在 Git 差異視窗選取一行，按 **B** 或點選區塊導覽旁的時鐘，可查看來源提交的前 12 碼、作者及主旨。底部顯示當時的檔名與行號。再按一次可回到區塊計數。查詢在背景執行，切換選取行會取消舊查詢。查到來源後，點時鐘左側的複製按鈕可取得完整提交識別碼。**Ctrl+C** 仍複製選取的差異文字。

按 **G** 或點選來源摘要旁的向右箭頭，可查看該提交變更的所有檔案。選取檔案後按 **Enter** 開啟差異，按 **Esc** 或點返回箭頭逐層回到原本的分頁、捲動位置和選取範圍。返回時保留當時的差異內容，按 **F5** 可重新讀取。為限制記憶體用量，最多保留四層來源導覽。已在這條路徑上開啟的來源提交不會再顯示跳轉箭頭。

終端機先用 `agenticos --git-diff . unstaged 路徑` 取得差異，再以相同條件加上 `--page 起始索引 anchor --origin 頁內索引`。本機 Agent 使用 `cli.host_git_diff` 時，在原本的 `request` 中帶回該頁的 `start`、`anchor`，並將 `origin` 設為 `lines` 陣列從零開始的索引，包含標頭在內。每個介面應沿用自己取得的分頁。回傳的 `anchor` 識別差異，`attribution.anchor` 是追查起點，`attribution.ranges[0].id` 才是該行的來源提交。差異已變動時須重新讀取。

提交差異的新增行及前後文依該次提交查詢，刪除行則追溯第一個父提交。工作樹與暫存區的新增行尚無來源提交，其他行僅在差異舊側檔案與 HEAD 內容相同時追查。若檔案已有暫存變更，可切換至暫存差異查詢。差異內容已變更時請按 F5 重新整理後再查詢。

在「提交紀錄」選取一筆，點右箭頭或按 Enter，可以查看這筆提交新增、修改、刪除和更名的檔案。更名會顯示原路徑與新路徑。按 Esc 或返回圖示可回到原選取位置。合併提交以第一個父提交為比較基準，初次提交與空樹比較。桌面每頁顯示最多 256 筆，頁尾列出檔案範圍與總數。使用左右方向鍵或右下角箭頭翻頁，按 Enter 查看選取檔案的差異，按 Esc 回到原頁與選取位置。終端機可用 `agenticos --git-commit /絕對/目錄 完整提交識別碼` 取得 JSON，並將 `next_start` 附加在識別碼後續讀。Agent 可用 `cli.host_git_commit_changes`，起始索引從 0 開始。查詢沿用本機權限，淺層複製缺少比較所需物件時會回報無法讀取。[Git diff-tree 手冊](https://git-scm.com/docs/git-diff-tree)

在檔案管理員的目錄樹、資料夾或檔案列表空白處按右鍵，即可開啟「Git 狀態」。視窗查詢時會顯示等待動畫，完成後以卡片顯示已暫存、未暫存、未追蹤與衝突數量，並可捲動查看最多 256 筆路徑。頂端圖示提供重新整理及開啟工作樹根目錄，查詢以唯讀方式執行。

在「Git 狀態」或「提交紀錄 → 變更檔案」選取一列，按 Enter 或點「檔案差異」圖示可逐行檢視。若同一檔案有已暫存與未暫存改動，先顯示工作樹內容，按 Tab 可切換。長差異可用左右方向鍵或箭頭圖示翻頁，按 Esc 回到原檔案列。行號欄顯示變更前後的位置。用滑鼠或方向鍵選取一行，可按 Enter 或定位圖示在原生文字編輯器開啟工作樹檔案。已暫存與歷史差異須核對工作樹內容是否與所比較的目標版本相符。開啟時會再檢查檔案版本，避免載入後續改動造成的錯誤位置。尚未追蹤的單一檔案也能預覽。以目錄彙整的項目可在 CLI 指定該目錄內的檔名。

差異工具列可選擇每處變更前後各顯示 0、3 或 10 行。預設為 3 行。選 0 可略過未變更的行，選 10 方便核對附近的程式碼。切換時會從首頁重讀，Git 可能將鄰近的變更合併為同一區塊。終端機可附加 `--context 0`，Agent 在 `cli.host_git_diff` 的請求中設定 `context_lines`。兩者都接受 0 到 100 的整數，回傳的 JSON 包含實際使用的 `context_lines`。續讀時須沿用相同行數與 `anchor`。

按 W 或點差異工具列的眼睛圖示，可忽略空白數量的變化與行尾空白。切換後從第一頁重新計算增刪行數與變更區塊。例如 `a  b` 和 `a b` 視為相同，`ab` 和 `a b` 仍有差異。這個選項可能隱藏 Python 等語言的縮排變動，檢查程式語意時可再按 W 顯示完整差異。每次從檔案清單開啟差異均預設顯示全部。

終端機執行 `agenticos --git-diff "$PWD" unstaged src/main.rs --ignore-space-change` 可使用相同篩選。MCP 的 `host_git_diff` 在 `request` JSON 字串中接受 `"ignore_space_change":true`。續頁或追查來源時須沿用相同的空白選項及分頁識別碼。篩選不會更改工作樹或索引。

檔名右側顯示整份差異的新增與刪除行數。行號旁顯示目前區塊與區塊總數。按 `P`、`N` 或點上下箭頭，會跳到選取行之前、之後最近的變更區塊標頭，也能跨頁。若跨頁時檔案已變更，按 F5 從首頁重新讀取。

在差異頁按住 Shift 點選另一行，或搭配上下方向鍵、Home、End、Page Up、Page Down，可向前或向後選取連續行。`Ctrl+A` 選取當頁，按 `Ctrl+C` 或點複製圖示可複製選取的預覽文字。Mac 也能用 Command 代替 Ctrl。預覽保留差異前綴，Tab 會展開為空格，過長的行會以省略號結尾。選取內容超過 16 KiB 時會提示縮小範圍並保留原剪貼簿。翻頁或跳到其他區塊會重新選取單行。提交紀錄與變更檔案清單仍複製完整提交識別碼。

CLI 與 Agent 的 JSON 包含整份差異的 `additions`、`deletions`、`hunk_count`。`hunks_before` 是本頁之前的區塊標頭數。本頁內可搜尋 `kind` 為 `hunk` 的行。頁外最近的標頭位置由 `previous_hunk_start`、`next_hunk_start` 提供，從 0 起算，沒有時為 `null`。跨頁可用該位置取代 `next_start`，並沿用同一個 `anchor`。

終端機執行 `agenticos --git-diff /絕對/目錄 staged 檔案`，或將來源換成 `unstaged`、`untracked`、`commit`。檔名相對於工作樹根目錄，提交差異附加 `--commit 完整提交識別碼`，更名時可用 `--from 舊檔名`。Agent 可使用 `cli.host_git_diff`，以 JSON 指定 `scope`、`file`，以及需要的 `commit` 或 `original`，非 UTF-8 檔名可以 `file_hex` 或 `original_hex` 傳入。命令列以 `--page next_start anchor` 續讀。Agent 則在請求加入 `start` 和 `anchor`。如果內容已變更，要從第一頁重新讀取。每行回傳 `old_line` 和 `new_line`，行號從 1 起算，無對應位置時為 `null`。Agent 可用 `cli.host_file_open_at` 開啟已核對的工作樹檔案與行號。差異查詢使用本機 Git，停用外部差異驅動、文字轉換及工作樹的自訂過濾指令，並保留 Git 索引。預覽上限為 4 MiB，超長的行會截短並在 JSON 標記。[Git diff 手冊](https://git-scm.com/docs/git-diff)

在檔案管理員選取 TTF、OTF、TTC 或 OTC 後，按空白鍵或 Enter 可預覽字型。預覽顯示名稱、樣式、字形數與實際字樣。字型有對應的字形時，會顯示英文、繁中、日文或韓文樣本。字型集合可按字型切換圖示，或用 Page Up／Page Down 瀏覽。預覽上限為 64 MiB。字形外框在背景程序反鋸齒點陣化，再交由桌面的既有圖層流程顯示。字型也有獨立的「十六進位」檢視。[ttf-parser](https://docs.rs/ttf-parser/0.25.1/ttf_parser/) · [tiny-skia](https://docs.rs/tiny-skia/0.12.0/tiny_skia/)

從圖片預覽右下角的「匯出圖片」圖示，可選 PNG、JPEG 或 WebP。可保留原始尺寸，或等比例縮至長邊最多 1920 或 1024 像素。另存時顯示進度並可取消，已存在的檔名會保留原內容。動態圖片匯出靜態的預覽畫格，JPEG 使用白色背景。匯出把方向套用到畫素，產出新圖片。命令列可用 `agenticos --files image-export 原圖 輸出.webp 1024x1024`，並用 `agenticos --files image-info 原圖` 讀取格式、尺寸、方向與透明度資訊。Agent 可用 `cli.host_image_info` 查詢桌面帳號可讀取的圖片。[image 圖像操作文件](https://docs.rs/image/0.25.10/image/enum.DynamicImage.html)

在 Linux 終端機執行 `agenticos --files font-info 字型檔 [字型索引]` 可取得 JSON 格式的名稱、樣式、字型版本與字形數。索引從 0 開始。Agent 可查詢「字型檔資訊」，使用桌面帳號讀取相同資料。`sample_languages` 代表字型包含對應的試排字形。

從左上角系統選單或 Dock 開啟「檔案」。拖曳視窗邊緣或四角可調整尺寸。「檔案」在寬視窗左側顯示個人資料夾和檔案系統，點箭頭可展開子資料夾，點名稱可定位，點「更多資料夾」可載入同層後續項目。縮到窄視窗時會收起左欄，讓主清單保有足夠寬度。

在寬視窗按 F6 可在左側欄和檔案清單之間切換。藍框標出左側焦點。用上、下方向鍵或 Page Up／Page Down 移動，Home 可移到垃圾桶。右方向鍵可展開資料夾或移到第一個子項目，左方向鍵可收合或移到上層。按 Enter 可開啟資料夾、磁碟或垃圾桶，選到「更多資料夾」時會載入下一頁並將焦點移到新增的第一項。

左側欄取得焦點時，Shift+F10 會開啟所選項目的選單。複製、剪下、貼上、取得資訊與更名等快捷鍵沿用該選單允許的操作。按 Esc 或再次按 F6 可回到檔案清單。

在資料夾的右鍵選單按「加入常用資料夾」，或點路徑列右側的書籤圖示，即可將目錄存成左欄捷徑。可直接開啟捷徑或用右鍵在新分頁開啟。移除捷徑只會修改檔案帳號的本機設定。若資料夾移動或暫時找不到，原捷徑仍可移除。常用資料夾最多 32 項，也可用 `agenticos --files favorites` 列出，或用 `favorite-add`、`favorite-remove` 加入與移除。側欄捷徑參考 Finder 的常用項目。[Finder 側欄](https://support.apple.com/guide/mac-help/mchl83c9e8b8/mac)

從檔案工具列點時鐘圖示或按 Ctrl+Shift+O（Command+Shift+O）可查看「最近開啟」。清單按最近使用排列，每個本機帳號最多保留 32 個檔案路徑。檔案管理員和 `xdg-open` 共用紀錄，重複開啟會把原項目移到最上方。空白鍵快速預覽時不寫入紀錄。可從清單開啟檔案、定位上層資料夾或取得檔案資訊。按「清除紀錄」只會清除捷徑。終端機可用 `agenticos --files recent` 列出，或用 `agenticos --files recent-clear --yes` 清除。[Finder 最近使用項目](https://support.apple.com/en-euro/guide/mac-help/mchlp2305/mac)

也可從左上系統選單的「最近開啟」直接叫出可搜尋的清單，或從已解鎖的桌面帳號執行 `agenticos --recent-files`。支援用檔名與路徑搜尋。按 Enter 開啟目前結果，按 Shift+Enter 或點資料夾圖示可在檔案管理員定位。搜尋結果依最近開啟順序顯示，並略過隱藏路徑。[macOS 系統選單的最近使用項目](https://support.apple.com/guide/mac-help/mchlp2724/mac) · [Windows 檔案總管的最近使用項目](https://support.microsoft.com/en-us/windows/experience/fileexplorer/file-explorer-in-windows)

終端機可用 `agenticos --files recent-json '報告'` 讀取同一份搜尋結果。省略關鍵字時列出所有可見紀錄。Agent 可透過 `cli.recent_files` 查詢。非 UTF-8 路徑會額外附上原始位元組的十六進位編碼。

在搜尋結果或「最近開啟」點「在資料夾中顯示」，會依照分頁的排序載入目標所在頁並選取項目。終端機可執行 `agenticos --reveal 路徑` 在新分頁做同樣的操作。指定隱藏項目時會在該分頁開啟隱藏項目顯示。符號連結會選取原來的連結名稱，即使目標已移除。若桌面搭配舊版檔案服務，會開啟所在資料夾並提示更新。[Apple Spotlight 的 Finder 定位](https://support.apple.com/en-euro/guide/mac-help/mh26783/mac)

側欄「掛載位置」顯示已掛載的磁碟區、虛擬機共享資料夾與 SMB、NFS 等網路磁碟。點選項目可開啟，右鍵可在新分頁開啟或複製路徑。掛載或卸載時清單會自動更新，開啟前會核對掛載 ID 和路徑。終端機可用 `agenticos-monitor volumes` 或 `agenticos-monitor volumes --json` 取回完整清單，Agent 也可查詢同一份資料。[Finder 裝置與位置](https://support.apple.com/en-euro/guide/mac-help/mchlp1039/27/mac/27)

點路徑列的「前往資料夾」可貼上 `smb://nas/Share/Reports`、`nfs://nas/exports/team` 或 Windows UNC 路徑 `\\nas\Share\Reports`。請使用掛載時的主機名稱或 IP。檔案管理器會開啟已掛載的對應資料夾，並提示格式錯誤或尚未掛載。終端機可用 `agenticos-monitor network-location 'smb://nas/Share/Reports'` 查出本機路徑，`--json` 另提供掛載 ID 與原始路徑位元組。Agent 可呼叫 `cli.resolve_network_location` 查詢。此操作沿用目前帳號的掛載與權限。

以 Linux 6.18.66 在 x64 與 ARM64 虛擬機掛載 SMB 3.0 及 NFS v3，驗證路徑欄與 CLI 能開啟有空白名稱的資料夾，以及卸載、符號連結與子掛載覆蓋時的提示。

外接 USB 磁碟及讀卡機出現在側欄時，可以點磁碟區或右側加號，確認後掛載並開啟。插拔通知由 Linux 提供，探測和掛載期間會顯示等待動畫。目前辨識 ext2／ext3／ext4、FAT、exFAT 與 NTFS，需有相應的核心檔案系統驅動。掛載位置為 `/run/media/agenticos-volumes/裝置名稱`。終端機可用管理員權限執行 `agenticos-monitor external-volumes --json`，再將同一列的 `path` 與 `token` 傳給 `agenticos-monitor mount-volume`。掛載前會重驗裝置身分，寫入受媒體的唯讀狀態及檔案權限限制。[Linux sysfs](https://docs.kernel.org/admin-guide/sysfs-rules.html) · [Linux blkid](https://man7.org/linux/man-pages/man8/blkid.8.html) · [Linux 掛載介面](https://man7.org/linux/man-pages/man2/mount.2.html)

掛載確認視窗可開啟「以唯讀方式掛載」，終端機對應的選項為 `agenticos-monitor mount-volume /dev/裝置 掛載識別碼 --read-only`。系統會以獨占、唯讀方式開啟來源，再建立由核心管理的唯讀 loop 裝置。此掛載發出的寫入會在區塊層被拒絕。ext2／ext3／ext4 也會略過日誌重播。最後一個掛載卸載且相關描述元關閉後，核心會自動釋放 loop 裝置。再次掛載時可重新選擇模式。[Linux loop 裝置](https://man7.org/linux/man-pages/man4/loop.4.html) · [ext4 掛載選項](https://docs.kernel.org/admin-guide/ext4.html)

以 Linux 6.18.66 在 x64 與 ARM64 虛擬機驗證了 USB 熱插拔通知、ext4 分割區掛載與卸載、舊識別碼拒絕和 FAT 唯讀掛載。

掛載於 `/media`、`/mnt` 或 `/run/media` 的一般磁碟區可從側欄圖示或右鍵選單卸載。確認視窗顯示掛載路徑，預設選項為「取消」。卸載時會核對掛載 ID，遇到使用中的磁碟區會顯示提示，已卸載的位置會從側欄移除，正在瀏覽該位置的分頁會回到個人資料夾。安裝套件媒體與平板韌體掛載位置受保護。管理員也可使用 `agenticos-monitor unmount-volume MOUNT_ID PATH` 卸載。[Linux 卸載介面](https://man7.org/linux/man-pages/man2/umount2.2.html)

按 Ctrl+Shift+0 可回到上次使用且仍開啟的檔案總管分頁，再按一次即可往返。重新排列分頁仍保留使用順序。尚未瀏覽其他分頁時，按鍵會保留目前畫面。

右側分頁列可同時開啟最多八個分頁。從檔案清單、搜尋結果或側欄選取一個資料夾後按 Ctrl+Enter 或 ⌘+Enter，即可在新分頁開啟並保留原分頁。也可在資料夾的右鍵選單選「在新分頁開啟」。點新增圖示或按 Ctrl+T 可在新分頁開啟目前的資料夾。按 Ctrl+Tab 切換分頁，搭配 Shift 可反向切換。Ctrl+Page Up 和 Ctrl+Page Down 也可循環切換，Ctrl+Shift+1 至 Ctrl+Shift+8 可按目前順序直達指定分頁。編號超出已開啟的分頁數時維持原選取。按 Ctrl+W 或點分頁的關閉圖示可關閉分頁。每個分頁各自保留資料夾、捲動位置、搜尋結果和預覽，並共用左側目錄樹與檔案剪貼簿。資料夾讀取和搜尋可在分頁切換後繼續。

在檔案管理員的分頁上按右鍵，可將該分頁向左或向右移一格，也能移到最前或最後。到達邊界後，對應方向會停用。右鍵選單可按 Home 或 End 跳到第一個或最後一個可用項目。可用滑鼠或觸控左右拖曳分頁標籤，藍色線會標出放置位置。拖曳時可把分頁放到左右箭頭，向該方向移到相鄰的隱藏分頁。按 Esc 可取消拖曳。用鍵盤時，按 Ctrl+Shift+Page Up／Page Down（也可用 Command）可左右移動目前分頁。移動會保留作用中分頁，以及各分頁的捲動位置、排序和已開啟的內容。終端機可用 `agenticos --file-tabs move 3 1` 將第 3 個分頁移到第 1 個位置。[macOS 分頁排列](https://support.apple.com/en-sg/guide/mac-help/mchla4695cce/mac)

關閉分頁後，點分頁列的復原圖示，或按 Ctrl+Shift+T（Command+Shift+T），可依關閉的反向順序重新開啟。系統保留最近八個分頁的資料夾或垃圾桶位置、捲動起點、排序與隱藏檔選項。關閉搜尋或預覽分頁後會回到它的資料夾。這份紀錄保留到關閉檔案管理員視窗為止。[Microsoft Edge 的分頁復原捷徑](https://support.microsoft.com/en-gb/edge/keyboard-shortcuts-in-microsoft-edge)

對分頁按右鍵，或按 Ctrl+Shift+F10 開啟目前分頁的選單。可在右側複製一個分頁、關閉左右側或其他分頁，也可重開最近關閉的分頁。複製會沿用資料夾或垃圾桶的捲動位置、排序、隱藏檔和圖示設定。從搜尋或預覽複製時會開啟其原資料夾。[Windows 檔案總管的分頁複製](https://blogs.windows.com/windows-insider/2024/07/11/releasing-windows-11-builds-22621-3951-and-22631-3951-to-the-release-preview-channel/) · [Safari 的分頁關閉選單](https://support.apple.com/en-asia/guide/safari/ibrw27660e60/mac)

終端機可執行 `agenticos --file-tabs duplicate` 複製目前分頁，或加上分頁編號指定來源。`close`、`close-left`、`close-right` 和 `close-others` 都以分頁編號指定操作對象，編號從 1 開始。用 `agenticos --file-tabs reopen` 可重開最近關閉的分頁。

分頁列的書籤圖示可儲存整組配置，開啟圖示可載入配置並取代目前的分頁。鍵盤可用 Ctrl+Alt+S 儲存，Ctrl+Alt+O 載入。每個本機帳號保存一組配置，包含資料夾、垃圾桶、作用中的分頁、捲動位置、排序和隱藏檔設定。從預覽或搜尋儲存時，記錄該分頁原本的資料夾。載入前請先完成背景檔案操作，再回到資料夾或垃圾桶。原先的分頁可從「重新開啟上次關閉的分頁」取回。移除或卸載的位置會在載入清單時顯示讀取錯誤。

命令列使用 `agenticos --file-layout save`、`open` 或 `show --json`。配置保存在本機帳號的 `~/.local/state/agenticos/file-layout`，檔案權限為 `0600`，非 UTF-8 路徑也可完整還原。Agent 可用唯讀工具 `cli.saved_file_layout` 查詢已保存的分頁類型、排序及作用中位置，回覆省略資料夾路徑。

在已解鎖的桌面執行 `agenticos --file-tabs --json`，可取得目前開啟的檔案管理員分頁、作用中的分頁、目錄、載入狀態和可重新開啟的數量。Agent 可用唯讀工具 `cli.file_manager_tabs` 查詢同樣資料，協助辨別使用者正在瀏覽的資料夾。非 UTF-8 路徑另附 `directory_hex` 以保留原始位元組。

按一下還原按鈕可重開最後關閉的分頁。按右鍵會列出最近八筆可還原的位置，由新到舊排列，可用方向鍵選取後按 Enter。清單開啟期間若原項目已經還原或過期，該列會停用。

支援分頁 ID 的桌面會在每個分頁附上 16 碼的 `tab_id`。重新排列或切換目錄時 ID 不變。同一路徑可以有多個不同 ID，關閉再重開或還原配置會分配新 ID。舊版桌面沒有這個欄位，請勿將位置編號當作 ID。

| 操作 | 終端機指令 | 本機 MCP |
| --- | --- | --- |
| 在檔案視窗內選中分頁 | `agenticos --file-tabs focus ID`（也可填 `recent`、`previous`、`next`、`first`、`last`） | `file_focus_tab` |
| 向左、向右、移到最前或最後 | `agenticos --file-tabs move-id ID left`，方向可換成 `right`、`first`、`last` | `file_place_tab` 的 `position` 使用相同方向，成功時附上 `previous_position` 及 `tab_count` |
| 移到左起第二格，保留原選中分頁 | `agenticos --file-tabs move-id ID 2` | `file_place_tab` |
| 在右側開啟同一位置並選中新分頁 | `agenticos --file-tabs duplicate-id ID` | `file_duplicate_tab` |
| 關閉指定分頁，保留最後一頁 | `agenticos --file-tabs close-id ID` | `file_close_tab` |
| 列出最近關閉的分頁 | `agenticos --file-tabs closed --json` | `file_closed_tabs` |
| 從關閉紀錄還原指定位置並選中 | `agenticos --file-tabs reopen-id ID` | `file_reopen_tab` |

唯讀查詢會在 `closed_tabs` 傳回分頁 ID、位置種類與資料夾。垃圾桶不提供原始目錄，非 UTF-8 路徑另附 `directory_hex`。查詢不會開啟視窗或消耗還原紀錄。可使用清單中的 `tab_id` 還原手動關閉的分頁。

關閉後回傳的 `closed_tab_id` 可用於還原，`tab_id` 則是目前選中的分頁。還原時把 `closed_tab_id` 當作輸入參數 `tab_id`。還原成功後會取得新 ID，原 ID 不能重複使用。視窗保留最近八筆可還原位置，關閉視窗時清空。指定紀錄不存在時會拒絕操作，保留其他紀錄與目前分頁。

將 ID 換成查到的 `tab_id`，指令末尾加 `--json` 可取得結果。MCP 使用 `tab_id` 字串，移動時另傳 `position` 字串。複製分頁會沿用檢視、排序與隱藏檔偏好，磁碟上的檔案維持原樣。成功回覆中的 `tab_id` 是新分頁，`source_tab_id` 是來源。若結果未確認，先查詢分頁清單，避免重複開啟。

檔案視窗預設隱藏以點號開頭的檔案和資料夾。點路徑列右側的眼睛圖示，或按 Ctrl+H、Shift+Command+句點，可切換目前分頁的顯示方式。新分頁沿用來源分頁的設定，可單獨切換。目錄樹、排序分頁、搜尋與相鄰預覽均使用目前分頁的設定。仍可在路徑欄直接輸入隱藏目錄，或點選先前保存的常用捷徑。終端機可用 `ls -a` 顯示點號項目。僅更新桌面時，舊版檔案服務沿用原有清單與排序能力，待服務一併更新後才顯示切換圖示。[GNOME 隱藏檔說明](https://help.gnome.org/gnome-help/files-hidden.html)

路徑列左側提供後退、前進與上一層。可按 Alt+←／→，或 Command+[／] 前後切換，按 Alt+↑ 或 Command+↑ 回到上層。每個分頁保留最近 32 個目錄位置與離開時的捲動進度。從較早的位置開啟新資料夾會建立新的前進路徑。歷程中的資料夾已移除時，畫面顯示原因並停在目前位置，再按一次可繼續瀏覽。[Windows 檔案總管快速鍵](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows) · [macOS Finder 快速鍵](https://support.apple.com/en-sg/102650)

路徑列可點選任意顯示的上層資料夾。空間不足時保留目前資料夾及最近的層級，點「⋯」或按 Alt+↓ 可查看從目前資料夾到根目錄的完整清單。用方向鍵、Page Up／Page Down 選擇，按 Enter 開啟或 Esc 返回。點目前資料夾、路徑列右端的編輯圖示，或按 Ctrl+L，可輸入絕對路徑、相對路徑或以 `~/` 開頭的路徑。終端機可用 `xdg-open .` 開啟同一個工作目錄。[Finder 路徑列](https://support.apple.com/en-mide/guide/mac-help/mchlp1774/mac/1000)

在一般目錄清單點選「名稱」「類型」「大小」或「修改時間」欄首，即可排序整個資料夾。再點同一欄切換升序或降序，箭頭顯示目前方向。類型欄辨識資料夾、符號連結及特殊項目，並顯示一般檔案的副檔名。依類型排序時，同類檔案再依名稱排列，副檔名的英文字母大小寫視為相同。也可按 F7 切換類型排序。資料夾會排在前面，修改時間用本機時區顯示。新分頁沿用開啟時的排序，之後可各自切換。捲動載入後續項目、定位檔案與跨段快速預覽都沿用該分頁的排序。[Finder 排序方式](https://support.apple.com/guide/mac-help/sort-and-arrange-items-in-the-finder-mchlp1745/mac)

在終端機可用 `agenticos --files --sort kind:asc list 目錄` 依同一規則查閱清單。改用 `kind:desc` 可倒序。`--file-tabs --json` 也會回報分頁的 `sort_by`。

在一般資料夾可在工具列選擇大圖示、小圖示或列表。Ctrl 或 Command 搭配 1 切換大圖示，搭配 2 切換列表，搭配 3 切換小圖示。圖示依目前排序排列，並隨視窗寬度調整欄數。方向鍵可移動選取，空白鍵可預覽，滑鼠和觸控可開啟、選取或拖放。每個分頁可獨立設定，儲存分頁配置與重新開啟分頁都會保留檢視方式。[Finder 檢視方式](https://support.apple.com/en-gb/guide/mac-help/mchldaafb302/mac) · [Windows 檔案總管](https://support.microsoft.com/en-gb/windows/experience/fileexplorer/file-explorer-in-windows)

終端機可用 `agenticos --file-tabs view icons` 、`agenticos --file-tabs view small-icons` 或 `agenticos --file-tabs view list` 切換目前分頁。以 `agenticos --file-tabs --json` 查閱時，`presentation` 顯示各分頁的資料夾排列設定。Agent 可透過唯讀工具 `cli.file_manager_tabs` 取得同一份狀態。

拖曳檔案側欄分隔線後，放開滑鼠會儲存寬度，按 Esc 可取消拖曳。終端機可執行 `agenticos --file-tabs sidebar 240` 設定寬度（160 至 460 像素），或以 `sidebar default` 還原為 192 像素。視窗變窄時會自動縮小或隱藏側欄，放大後恢復偏好寬度。

`agenticos --file-tabs --json` 與唯讀工具 `cli.file_manager_tabs` 會提供下次開啟的檢視方式 `preferred_presentation`、偏好寬度 `sidebar_width` 和實際寬度 `visible_sidebar_width`。側欄未顯示時實際寬度為 0。舊版桌面省略這三個欄位。

圖示檢視會在背景為可見的 PNG、JPEG、WebP、BMP 和 GIF 逐張產生圖片縮圖。畫面保留比例及圖片記錄的方向，動態圖片顯示首個畫格。讀不到或解碼失敗時會顯示一般檔案圖示。切換資料夾、最小化檔案視窗、鎖定或熄屏時會釋放縮圖。桌面最多在記憶體保留 24 張縮圖，像素緩衝區上限為 216 KiB。Vulkan 合成時可共用一個縮圖來源。

ARM64 和 x64 Linux 虛擬機通過縮圖比例、損壞檔案回退、跨頁載入及檔案改寫後更新。擷取一張 960 × 600 檔案視窗，以 Apple M4 Pro 的 Vulkan 重新合成後，狀態列下方 549,120 個像素與軟體輸出逐一相同。

終端機可執行 `agenticos --files thumbnail-png 圖片.jpg 256 > 縮圖.png`。長邊預設上限為 128 像素，可指定 1 至 512。原圖片較小時保留原始尺寸。

拖曳檔案清單欄首之間的分隔線可調整相鄰欄寬。拖曳時會顯示預覽線，放開後套用，按 Esc 可取消。點兩下分隔線可依畫面上可見的項目調整左欄。按 Ctrl+加號可一次調整各欄，按 Ctrl+0 恢復預設欄寬。同一桌面工作階段的分頁共用欄寬，視窗變窄時會限制最小欄寬。[Finder 欄寬操作](https://support.apple.com/en-euro/guide/mac-help/mchlp1745/27/mac/27) · [Windows 檔案總管快捷鍵](https://support.microsoft.com/en-au/accessibility/windows/keyboard-shortcuts-in-windows)

可在系統的「鍵盤快捷鍵」搜尋「欄寬」，或執行 `agenticos --shortcuts search 欄寬 --json` 查閱這兩個操作。

Linux 檔案管理員以核心目錄通知追蹤開啟的資料夾。從終端機或其他程式新增、移動、刪除檔案或完成寫入時，畫面會合併同一批通知並更新目前分頁。切到其他分頁時會補上累積的變更。清單保留排序、捲動起點及仍有效的選取。背景作業、選單和拖放結束後再重新讀取。網路磁碟及其他未送出本機通知的檔案系統可用 F5 重新整理。

透過救援 USB 單獨更新桌面時，若仍使用舊版檔案服務，檔案視窗會繼續按名稱瀏覽。可切換的排序欄首會在檔案服務一併更新後出現。

在左側目錄樹的資料夾按滑鼠右鍵，目標資料夾會反白，名稱會顯示在側欄右方的選單頂部。較長的選單會把導覽、新增、剪貼簿及更多操作放入子選單，第一層保留開啟、新分頁、重新整理、重新命名、取得資訊及移入垃圾桶等操作。點有箭頭的項目或按 → 可展開，按 ← 或 Esc 回到上一層。選單可捲動，也可用方向鍵選擇、Enter 執行。目標項目在背景更新後消失時，該選單的操作會停用。剪下或複製單一資料夾後，來源資料夾及其子目錄的「貼上」會停用。

「開啟上層資料夾」會在目前分頁開啟右鍵目標的上一層，並記錄瀏覽歷程。對側欄的「垃圾桶」按右鍵，可開啟或重新整理垃圾桶，也可選擇「清空垃圾桶」。清空前會顯示確認視窗，預設選擇取消。

對常用捷徑或磁碟區選「重新整理」，會更新正在瀏覽該位置的所有分頁，保留各分頁的瀏覽歷程與捲動位置。常用捷徑也可複製其指向的資料夾、建立子資料夾，或貼上從其他位置複製、剪下的項目。從垃圾桶畫面新增或貼上時，右側會保留垃圾桶清單與目前選取的位置。

在清單或圖示檢視選取一個或多個項目後，按右鍵選「複製到資料夾…」或「移動到資料夾…」，再用系統資料夾選擇器指定目的地。左側目錄樹的一般資料夾也可用「傳輸」選單執行。操作會保留原有剪貼簿，並顯示進度及完成、失敗的數量。目的地有同名項目時，兩端都保留原有內容。終端機可用 `agenticos --files move 來源 目的資料夾` 執行相同的移動。[Windows 檔案總管的目的地選擇](https://ptgmedia.pearsoncmg.com/images/9780789752284/samplepages/078975228X.pdf#page=51)

剪下貼上與「移動到資料夾」支援跨磁碟。系統先把資料寫到目的磁碟的暫存目錄，核對來源後再公開目的項目。目的地寫入完成後，才移除相符的來源。公開前可以暫停或取消。同一資料夾樹內的硬連結會在目的檔案系統支援時保留，符號連結保留原始指向，時戳與標籤由目的檔案系統可表示的格式保存。遇到子掛載點時會停下。若目的地已儲存但來源清理失敗，系統會提示檢查來源。來源原名被占用時，尚存部分會留在來源旁的 `.agenticos-move-*` 資料夾，終端機錯誤訊息會顯示位置。[GNU mv 的跨檔案系統行為](https://www.gnu.org/software/coreutils/manual/html_node/mv-invocation.html)

從檔案視窗的「檔案傳輸」圖示或系統選單的「應用程式」開啟獨立進度視窗。各分頁發起的複製、移動和拖放會在同一處顯示，關閉原分頁或檔案視窗後仍可查看。可按某筆作業的取消圖示，或用方向鍵選取後按 Enter。取消時會保留已完成的項目。視窗在同一次桌面工作階段內保留最近八筆結果，包含同名衝突和其他失敗原因。[Microsoft 的進度視窗指引](https://learn.microsoft.com/en-us/windows/win32/uxguide/progress-bars)

點傳輸列的暫停圖示可在下一個檢查點暫停單筆複製、移動或拖放，再點播放圖示繼續。在「檔案傳輸」視窗可先用方向鍵選取，再按空白鍵切換暫停與繼續。原分頁的進度區也提供同一按鈕及 F6。暫停期間可操作其他作業，或取消正在暫停的傳輸。繼續沿用本次桌面工作階段內的傳輸進度。[Microsoft CopyFile2 的進度控制](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nc-winbase-pcopyfile2_progress_routine)

在已解鎖的桌面，執行 `agenticos --file-transfers --json` 可查詢作業識別碼、狀態與進度，再用 `agenticos --file-transfers pause 識別碼 --json`、`resume` 或 `cancel` 控制指定作業。命令先回報要求已送出，清單中的 `paused` 或 `running` 表示工作程序已切換。清單有後續項目時會提供 `next_offset`，可用 `--offset` 查詢。

熄屏時，檔案傳輸與批次作業共用一個 Linux epoll 描述元。主事件迴圈收到進度或結果後即處理，螢幕維持關閉。最後一條作業通道關閉後即釋放描述元。通道已結束但子程序仍待回收，或核心拒絕登錄事件時，暫用 80 毫秒的等待上限。待機期間沒有檔案作業時，沿用原本的喚醒時限。[Linux epoll 手冊](https://man7.org/linux/man-pages/man7/epoll.7.html)

選取檔案、資料夾或符號連結後，可用右鍵「製作副本」或按 Ctrl+D／Command+D 在原位置建立副本。左側目錄樹的一般資料夾也有這個操作。副本以 `報告 (copy).txt` 命名，遇到同名項目便尋找下一個可用編號。完成的內容一次公開，即使兩次操作同時執行也會各自取得名稱。批次部分失敗時，失敗項目會保留選取以便重試。終端機可執行 `/opt/agenticos/agenticos --files duplicate 路徑`，標準輸出會顯示副本路徑。[Finder 的副本操作](https://support.apple.com/en-euro/guide/mac-help/mh26885/mac)

右側清單和左側目錄樹的「建立符號連結」會在來源旁新增連結，例如 `報告 (link).txt`。同名時會自動編號。可一次處理多個已選項目，部分失敗時仍可重試。連結記錄來源的絕對路徑，移動連結後仍可開啟同一路徑。終端機可用 `agenticos --files symlink 路徑` 採用相同命名規則，或用標準 Linux 指令 `ln -s 來源 連結名稱` 指定名稱與位置。[Finder 的替身操作](https://support.apple.com/guide/mac-help/create-and-remove-aliases-on-mac-mchlp1046/27/mac/27) · [GNU Coreutils 的符號連結說明](https://www.gnu.org/software/coreutils/faq/coreutils-faq.html)

複製檔案或資料夾後，可在目的資料夾的右側清單右鍵選「貼上為符號連結」，也可從左側目錄樹的「剪貼簿」子選單使用。支援單選與多選，同名時自動編號，並可在其他資料夾重複貼上。命令列可用 `ln -s -- /來源/檔案 /目的/連結名稱` 指定連結名稱。[Linux ln(1) 手冊](https://man7.org/linux/man-pages/man1/ln.1.html)

在目錄清單或搜尋結果選取一個符號連結，使用右鍵的「顯示連結目標」、Ctrl+R 或 Command+R，可在目前分頁選取最終目標。「取得資訊」也提供同一個連結圖示。搜尋結果出現後即可操作。解析在背景執行，可按 Esc 取消。目標已移除、連結循環或目錄無法讀取時會顯示原因。目標是隱藏項目時，分頁會顯示隱藏檔以便定位。終端機可用 `agenticos --reveal --follow-link 路徑` 在新分頁定位。Agent 可用 `cli.readlink` 查詢連結記載的路徑，或用 `cli.realpath` 查詢已存在的最終目標。[Finder 的原始檔案快捷鍵](https://support.apple.com/en-lb/102650)

在同一資料夾選取項目後，可用右鍵「將選取項目移入新資料夾」或 Ctrl+Alt+N，輸入新資料夾名稱後確認。可收納跨頁選取的檔案、資料夾及符號連結。移動在同一檔案系統內更名，遇到同名資料夾時可在原畫面改名重試。畫面會回報已移入和失敗的數量，無法移動的項目留在原處。命令列可用 `agenticos --files group-selection . 新資料夾 檔名一 檔名二`，有失敗項目時回傳非零結束狀態。[Finder 的收納操作](https://support.apple.com/guide/mac-help/mh26885/mac)

「搜尋此資料夾」會以選取的資料夾為搜尋範圍，返回後會回到原分頁的位置。「重新整理」會重新讀取選取資料夾的子目錄，並更新右側所有正在瀏覽該資料夾的分頁。「在終端機開啟」會以該資料夾為新終端機分頁的工作目錄，並沿用終端機的 Linux 帳號。

對檔案或資料夾按右鍵，或從「取得資訊」開啟「彩色標籤」，即可分別加入或移除紅、橘、黃、綠、藍、紫、灰色標籤。清單會在名稱欄顯示圓點，編輯頁會顯示每種顏色的名稱及已套用狀態。「搜尋 → 依標籤搜尋」從目前資料夾遞迴列出命中結果，逐筆顯示並沿用隱藏項目設定。標籤使用檔案系統的 `user.agenticos.tag.*` 擴充屬性，重新命名與同磁碟移動時會保留。檔案管理員複製到支援該屬性的磁碟區時也會帶上標籤。[Apple Finder 標籤](https://support.apple.com/en-euro/guide/mac-help/mchlp15236/27/mac/27)

終端機可執行 `agenticos --files tags 項目`、`agenticos --files tag-add 項目 blue`、`agenticos --files tag-remove 項目 blue` 和 `agenticos --files search-tag 目錄 blue`。`tags-json` 和 `search-tag-json` 會輸出 JSON。Agent 可透過 `cli.host_file_tags` 查閱單一項目，或透過 `cli.host_tag_search` 依顏色查詢資料夾。查詢沿用桌面帳號權限。

多選同一資料夾的檔案或子資料夾，再用右鍵開啟「彩色標籤」，可查看每色已套用的項目數。選「套用」或「移除」後按顏色，介面會顯示變更、未變更與失敗的數量，返回時保留選取。若項目在預覽後遭替換，請重新開啟標籤。命令列可用 `agenticos --files tags-batch . 檔名一 檔名二` 查詢統計，或執行 `agenticos --files tag-batch . add blue 檔名一 檔名二` 批次加入藍色。兩者輸出 JSON，寫入失敗時會列出參數中的項目序號，並以非零狀態結束。

在檔案清單按 Ctrl+Z／Command+Z，或在右鍵選單選「復原更名」，即可預覽並確認復原目前資料夾最近一筆已記錄的單檔或批次更名。只有成功更名的項目會列入。若更名後的檔案已變更或被替換，或同批復原無法讓出原名，系統會在寫入前停止。執行途中遇到新衝突時，已完成的復原保留，剩餘項目可以在排除衝突後重試。紀錄存於桌面帳號，最多保留 16 個資料夾的最近一筆更名，總大小上限為 4 MiB。[Windows 復原捷徑](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows)

終端機可用 `agenticos --files rename-undo-status 目錄 --json` 查閱紀錄識別碼及可復原、原名被占用和已變更的數量，再執行 `agenticos --files rename-undo 目錄 紀錄識別碼`。Agent 可用 `cli.host_rename_undo_status` 查閱同一份狀態。紀錄只涵蓋 AgenticOS 檔案操作所做且成功保存紀錄的更名。

使用滑鼠或方向鍵選擇，按 Enter 執行，按 Esc 關閉。畫面較矮時可用滾輪、拖曳選單捲軸，或讓方向鍵帶動選單捲動。

選取一般檔案或資料夾後，可用右鍵選單的「壓縮成 ZIP」或清單上方的 ZIP 按鈕建立壓縮檔。同一資料夾中的多選項目會合併為一份 `Archive.zip`，包含跨列表頁面選取的項目。選取單一項目時沿用來源名稱。有同名項目時會加上流水號。壓縮期間可查看已完成項目數與已讀取的資料量，並在公開結果前取消。終端機執行 `agenticos --files zip 路徑 [路徑…]` 可使用相同的打包規則，並輸出新 ZIP 的路徑。[macOS 壓縮與解壓縮](https://support.apple.com/guide/mac-help/zip-and-unzip-files-and-folders-on-mac-mchlp2528/mac)

檔案總管雙擊支援的封存檔會開啟[壓縮檔管理員](apps/archive/README.md)，可指定解壓目的地。下列快速預覽操作可在檔案總管按空白鍵使用。

開啟 ZIP、TAR、TAR.GZ、TGZ、TAR.ZST 或 TZST 時，可用捲軸或方向鍵瀏覽封存內容，也可按空白鍵快速預覽。清單顯示項目及原始大小，ZIP 還會顯示每個項目的壓縮後大小。按「解壓縮」將結果放到封存檔所在的目錄。只有一個可獨立放置的最外層檔案或資料夾時，會直接放出該項目。包含多個最外層項目時，以資料夾收納。

選取一個一般檔案後，可點「解開所選檔案」圖示，或按 Enter 將它解到封存檔所在的資料夾。有同名檔案時會加上流水號。背景解壓縮顯示進度，可按 Esc 取消。封存檔變更時，須先重新整理清單。右下角的「全部解壓縮」則解開整份封存檔。

在 Linux 終端機執行 `agenticos --files archive-list-json 封存檔` 可取得最多 24 筆清單。下一頁使用 `next_start` 與 `revision` 作為第二、第三個參數。使用 `agenticos --files archive-extract 封存檔 項目索引 版本識別碼` 可解出清單上的單一檔案。`agenticos --files archive-unpack 封存檔 [版本識別碼]` 可解開整份封存檔，並輸出結果路徑。Agent 可透過「列出壓縮檔內容」查詢相同清單，使用桌面帳號的讀取權限。

在封存檔清單點右上角的驗證圖示，或按 F7，可就地檢查 ZIP、TAR、TAR.GZ、TGZ、TAR.ZST 與 TZST。檢查會顯示進度，可按 Esc 或「取消」。ZIP 比對各項目的 CRC-32，TAR.GZ 與 TGZ 也會讀到 gzip 串流末端以核對 CRC-32。TAR 檢查項目標頭、資料長度及結尾的零區塊。TAR.ZST 還會讀到 Zstandard 串流末端，核對各壓縮畫格內提供的校驗值。驗證以串流讀取，直接丟棄解碼後的資料。終端機可執行 `agenticos --files archive-test 封存檔`，Agent 可用 `cli.host_archive_verify`。JSON 回報封存格式、已檢查的項目數與位元組、是否核對 CRC-32，以及版本識別碼。Zstandard 的格式欄位為 `tar_zstd`。[GNU tar 格式說明](https://www.gnu.org/software/tar/manual/tar.pdf#page=213) · [Zstandard 串流格式](https://www.rfc-editor.org/rfc/rfc8878.html)

壓縮和解壓縮由一般 Linux 帳號在背景執行，完成後才公開結果。支援一般檔案、資料夾和封存範圍內的相對符號連結。TAR 也可解開指向同一封存內一般檔案的硬連結。檔案與資料夾會保留封存格式可表示的修改時間，每個封存最多讀取 65,536 個項目。壓縮過的 TAR 在背景串流讀取，預覽及翻頁會顯示等待動畫。Zstandard 的解碼視窗上限為 128 MiB。遇到加密、無效路徑、未支援的壓縮方法或磁碟空間不足時，桌面會顯示原因。[Zstandard 解碼器](https://docs.rs/zstd/0.13.3/zstd/stream/read/struct.Decoder.html#method.window_log_max)

終端機可用標準的 `unzip -l 檔案.zip` 或 `unzip 檔案.zip`，也可用 `tar -tf 檔案.tar` 和 `tar -xf 檔案.tar`，gzip 版本對應 `tar -tzf 檔案.tar.gz` 和 `tar -xzf 檔案.tar.gz`。BusyBox 的 ZIP 清單可能以問號顯示非 ASCII 檔名，解壓時會還原原始檔名。

ARM64 與 x64 Linux 虛擬機均以含中文檔名的 TAR.ZST 核對桌面預覽、跨頁、單檔與整包解壓縮，以及 Agent 驗證。另以包含多個 Zstandard 壓縮畫格的封存檔測試，並核對校驗值損壞或版本識別碼過期時的結果。

在檔案清單、搜尋結果、垃圾桶或目錄樹選「取得資訊」，可查看類型、路徑、權限、UID、GID、時間與已配置空間。擁有者與群組有對應的本機名稱時，會和數字識別碼一起顯示。清單項目也可使用 Ctrl+I、Command+I 或 Alt+Enter。符號連結會顯示連結本身及目標文字，即使目標已不存在。垃圾桶項目會顯示原始路徑與移入時間。終端機可用 `stat -- 路徑` 查閱同一類 Linux 屬性。[macOS 取得資訊](https://support.apple.com/en-mide/guide/mac-help/mchlp1774/mac/1000)

一般檔案或資料夾的「取得資訊」可點底部的存取控制清單圖示，或按 F8 展開 ACL。畫面在背景以桌面帳號查詢，完成後捲到權限清單。清單會顯示使用者與群組的數字識別碼、權限遮罩、`#effective` 有效權限及資料夾的預設 ACL。再次按下可收合，下次展開會重新讀取。系統會核對檔案身分，以免顯示替換後的項目。終端機可用 `getfacl -pn -- 路徑`，Agent 可透過工具搜尋取得 `cli.getfacl`。[Linux getfacl 手冊](https://man7.org/linux/man-pages/man1/getfacl.1.html)

從「取得資訊」點「顯示延伸屬性」或按 F9，可在背景讀取一般檔案或資料夾的屬性名稱與位元組數。畫面顯示前 32 項與總數，收合後再展開會重新讀取。屬性大小無法取得時顯示「—」。命令列可用 `agenticos --files xattrs-json 路徑` 查閱，以 `next_start` 作為下一頁的起始索引。Agent 可用 `cli.host_file_xattrs` 依絕對路徑查詢，從 `start` 為 0 開始。系統在每次查詢內核對檔案身分與變更時間。分頁期間新增或移除屬性時，項目位置可能移動。標準 Linux 亦可用 `getfattr -h -m - -- 路徑` 列出名稱。[Linux listxattr](https://man7.org/linux/man-pages/man2/listxattr.2.html) · [Linux getfattr](https://man7.org/linux/man-pages/man1/getfattr.1.html)

在「取得資訊」按「編輯權限」，可調整自己擁有的檔案或資料夾，分別設定擁有者、群組及其他使用者的讀取、寫入與執行權限。資料夾的執行位元顯示為「進入」。按「套用」才修改單一項目，資訊頁會重新顯示核心回報的權限。若項目被替換或權限已被其他程序更改，需重新開啟「取得資訊」再確認。終端機可用標準的 `chmod` 操作同一組權限，例如 `chmod g+w 報告.txt`。[Finder 權限介面](https://support.apple.com/en-gb/guide/mac-help/-mchlp1203/mac) · [GNU 權限語法](https://www.gnu.org/software/coreutils/manual/html_node/Setting-Permissions.html)

在「編輯權限」右上角點「變更群組」，可選擇桌面帳號所屬的群組，再按「套用」。操作限於帳號自己擁有的一般檔案或資料夾，變更前會重新核對項目身分、權限版本和群組成員資格。畫面最多列出 128 個群組。終端機可用標準的 `chgrp 群組 檔案`。[Linux 檔案群組權限](https://man7.org/linux/man-pages/man2/chown.2.html)

一般檔案的「取得資訊」提供「SHA-256 校驗」。檔案會在背景分段讀取，畫面顯示進度，可取消或重新計算。完成後可複製校驗值，或貼上 64 個十六進位字元比對，英文字母大小寫皆可。校驗時若檔案被改寫、移除或替換，系統會捨棄摘要。終端機可執行 `sha256sum -- 安裝映像.iso`，Agent 可透過 `cli.host_file_sha256` 查詢，同一讀取流程也支援 Agent 的停止操作。[GNU Coreutils 檔案校驗手冊](https://www.gnu.org/software/coreutils/manual/coreutils.html)

對 `SHA256SUMS` 或副檔名為 `.sha256`、`.sha256sum`、`.sha256sums` 的檔案開啟「取得資訊」，可點「驗證 SHA-256 清單」圖示或按 V。桌面在背景顯示驗證進度，可取消或重試；完成後可捲動查看雜湊不符、缺失或無法驗證的項目。清單支援 GNU `sha256sum` 與 `SHA256 (檔名) = 摘要` 格式，上限為 1 MiB、4,096 筆。路徑以清單所在目錄為起點，只讀取範圍內的一般檔案。符號連結、跨掛載點和指向上層的路徑都會列為問題。[GNU 校驗清單格式](https://manpages.debian.org/bookworm/coreutils/sha256sum.1.en.html)

終端機可用 `agenticos --files verify-sha256 SHA256SUMS` 檢查，若有項目未通過會回傳非零狀態。用 `agenticos --files verify-sha256-json SHA256SUMS` 可取得各種結果的計數、`verified` 和問題明細。Agent 可透過唯讀工具 `cli.host_verify_sha256_manifest` 以桌面帳號權限查詢絕對路徑，最多回傳 16 筆明細。

在檔案清單選取檔案或資料夾後，從右鍵選單點「建立 SHA-256 清單」。掃描時顯示等待動畫，開始讀取檔案後顯示進度，可按 Esc 取消。資料夾會納入其中的一般檔案。成功時在目前目錄建立 `SHA256SUMS` 並選取它。已有同名檔案時，另存為 `SHA256SUMS 2.sha256` 等可直接驗證的檔名。若項目超出上限、讀取時變更，或遇到連結、特殊檔案及其他掛載點，系統會中止並保留原有檔案。[GNU sha256sum 手冊](https://manpages.debian.org/bookworm/coreutils/sha256sum.1.en.html)

終端機可用 `agenticos --files create-sha256 /下載/SHA256SUMS 安裝.iso 文件` 建立清單。來源路徑相對於輸出所在目錄，也可指定 `.` 讀取該目錄。用 `agenticos --files sha256-manifest /下載 安裝.iso 文件` 可把清單直接輸出至標準輸出。Agent 的 `cli.host_generate_sha256_manifest` 以桌面帳號產生相同文字，回傳上限為 32 KiB。含非 UTF-8 名稱時，以 `manifest_hex` 保留原始位元組。產出的清單可以用 AgenticOS 或在基準目錄執行 `sha256sum -c SHA256SUMS` 驗證。

從一般檔案的「取得資訊」選「比較檔案」，或按 F6，再選擇第二個檔案。比較在背景逐位元組進行，可取消、重試或換檔。結果顯示兩檔大小、內容是否相同，以及第一個差異的位元組位置和行號，兩者從 1 起算。若共同內容完全相同但其中一檔較短，會指出哪一檔先結束。偵測到檔案在讀取期間被修改或替換時，會要求重試。終端機可使用 `cmp -- 檔案一 檔案二`，也可用 `agenticos --files compare-json 檔案一 檔案二` 取得結構化結果。Agent 可依兩個絕對路徑呼叫 `cli.host_file_compare`，Linux 會以桌面帳號的權限讀取。Agent 只會取得兩檔大小、比較結果及差異位置。

兩個檔案有差異時，可點「逐行差異」圖示或按 F7。比較使用系統的 `diff`，以紅色和 `-` 標示移除行，以綠色和 `+` 標示新增行。可捲動，並用複製圖示或 Ctrl+C 複製畫面所載入的差異。支援每檔最多 1 MiB、50,000 行的 UTF-8 文字，預覽顯示最多 16 KiB 的完整行。終端機可用 `diff -u -- 舊檔 新檔` 查看完整結果，或用 `agenticos --files text-diff-summary 舊檔 新檔` 取得新增、移除和差異區段數。Agent 可查詢「逐行差異」，從 `cli.host_text_diff` 取得相同統計。[BusyBox 指令手冊](https://busybox.net/downloads/BusyBox.html#diff)

逐行差異的上下箭頭或鍵盤的 ←／→ 可在預覽的差異區段間跳轉。也可點差異列選取該段。工具列的 `−行號` 和 `+行號` 分別開啟第一個檔案的首個移除行與第二個檔案的首個新增行，對應 F8／F9。開啟沿用原生編輯器的 64 KiB 上限及未儲存確認，並核對比較時記錄的檔案版本。檔案變更時可按 F5 重新比較。[VS Code 差異導覽](https://code.visualstudio.com/docs/sourcecontrol/staging-commits)

`text-diff-summary` 與 `cli.host_text_diff` 的 `change_ranges` 提供最前 24 段的兩側範圍及從 1 起算的 `first_removed`、`first_added`。某一側沒有該類變更時欄位為 `null`，`ranges_truncated` 表示還有其他區段。工具回傳行號及統計，Agent 取得使用者指示後可透過 `cli.host_file_open_at` 開啟指定檔案的差異行。[GNU Diffutils 統一差異格式](https://www.gnu.org/software/diffutils/manual/html_node/Detailed-Unified.html)

從資料夾的「取得資訊」選「比較資料夾」，或按 F6，再選擇第二個資料夾。差異會在背景逐筆列出，可捲動、取消、重試或換資料夾。比較包含隱藏項目，以相對路徑配對，檢查一般檔案的內容、項目類型及符號連結記載的目標。單側有整個子資料夾時只列一筆，符號連結不會被展開。無法讀取的項目、特殊檔案及超出深度上限的子資料夾會顯示「未確認」。掃描上限為兩側合計 32,768 個目錄項目，桌面最多顯示 256 筆差異或未確認項目。

終端機可用 `diff -qr -- 目錄一 目錄二` 或用 `agenticos --files compare-tree-json 目錄一 目錄二 [結果筆數]` 取得 AgenticOS 的結構化結果。Agent 可呼叫 `cli.host_directory_compare`，提供兩個絕對路徑，以桌面帳號的權限比較，最多回傳 16 筆。JSON 的 `limited` 表示掃描達上限，`rows_truncated` 表示明細有省略。無法確認相同且沒有已知差異時，`equal` 為 `null`。[GNU Diffutils 目錄比較](https://www.gnu.org/software/diffutils/manual/html_node/Comparing-Directories.html)

在一般資料夾的「取得資訊」按「計算目錄用量」，會以 `agenticos-monitor disk-usage` 的掃描器在背景加總配置空間，並列出用量最大的 16 個直屬項目。條形長度表示該項目占目錄總配置空間的比例。點資料夾可在新分頁開啟，點檔案旁的複製圖示可複製完整路徑。也可用方向鍵選取項目，再按 Enter 執行對應操作。可重新計算或取消掃描，返回「取得資訊」可查看讀取錯誤、略過的掛載點及循環數。硬連結共享的區塊只計一次，稀疏檔案依已配置空間計算。[macOS 儲存空間設定](https://support.apple.com/guide/mac-help/change-storage-settings-mchl3d437fbc/mac)

在一般檔案或資料夾的「取得資訊」選「使用此項目的程序」，或按 U，可查看程序名稱、PID、目前持有的檔案描述元數量，以及工作目錄、執行檔和記憶體映射等用途。選取一列後按 Ctrl+C 可複製 PID 和程序名，F5 可重新查詢，Esc 返回「取得資訊」。掃描在背景執行，可取消。系統以裝置及 inode 比對，硬連結會指向同一物件。資料夾查詢對應該目錄本身。結果只涵蓋目前帳號能讀取的程序，介面會標示受限的掃描。終端機可執行 `agenticos-monitor file-users 路徑 --json`，Agent 可查找唯讀工具 `cli.file_users` 並提供絕對路徑。[Windows File Locksmith](https://learn.microsoft.com/en-us/windows/powertoys/file-locksmith) · [Linux procfs 檔案描述元](https://man7.org/linux/man-pages/man5/proc_pid_fd.5.html)

從左側「掛載位置」的右鍵選單選「使用此磁碟區的程序」，可在背景逐筆查看占用者。卸載遇到磁碟忙碌時也會開啟此清單。終端機可執行 `agenticos-monitor volume-users /media/磁碟區 --json`，Agent 可使用 `cli.volume_users` 並提供磁碟區內資料夾的絕對路徑。系統以掛載 ID 區分相同磁碟的繫結掛載與巢狀掛載，並檢查程序根目錄。讀取權限不足或達到掃描上限時，會標明部分結果。[Linux 掛載 ID](https://man7.org/linux/man-pages/man2/statx.2.html) · [Linux 程序映射權限](https://man7.org/linux/man-pages/man5/proc_pid_map_files.5.html)

核心未提供 `statx` 掛載 ID 時，系統使用 `/proc/self/fdinfo` 取得同一種掛載 ID，適用於 P10 的 3.18 板級核心及限制 `statx` 的環境。缺少 `map_files` 或權限不足時，查詢仍列出能確認的檔案描述元和目錄等用途，並標示部分結果。[Linux fdinfo](https://man7.org/linux/man-pages/man5/proc_pid_fdinfo.5.html)

在用量排行點資料夾旁的分析圖示，或選取後按右方向鍵，可在新分頁直接分析子資料夾。關閉該分頁即可回到上層的已完成排行。掃描時會顯示已掃描項目數與累計配置空間，取消重新掃描時仍可查看上次結果。終端機可用 `agenticos-monitor disk-usage /資料夾 --json --progress`，進度會送到標準錯誤，最後的 JSON 仍由標準輸出回傳。

同一次掃描也會列出整棵目錄樹中實際占用空間最多的 16 個一般檔案。點「大型檔案」或按 Tab 切換排行，點列旁的資料夾圖示可在新分頁選取檔案，複製圖示可複製完整路徑。桌面只列出能以完整路徑開啟的檔案，目錄總用量仍涵蓋其餘項目。[macOS 大型檔案檢視](https://support.apple.com/guide/mac-help/change-storage-settings-mchl3d437fbc/mac)

從用量排行切到「重複檔案」會開始背景掃描。結果依內容分組，列出每份檔案的大小、組別及副本數。點資料夾圖示或選取後按右方向鍵可顯示檔案位置，按 Ctrl+C、Enter 或點複製圖示可複製路徑。F5 可重新掃描，Esc 可返回直屬項目排行。桌面顯示最多四組，每組最多四條路徑。

掃描包含隱藏檔，依大小篩選後比對 SHA-256，略過空檔、符號連結及其他掛載點，同一 inode 的硬連結只計一次。畫面顯示的邏輯大小是每組保留一份後其餘副本的位元組合計。共享區塊、稀疏檔及其他檔案系統特性會影響實際可釋放的空間。掃描有時間、走訪項目與讀取量上限，達到上限會標示部分結果。過程中變更或讀取失敗的檔案會計入讀取錯誤。[Linux openat2](https://man7.org/linux/man-pages/man2/openat2.2.html)

終端機可執行 `agenticos-monitor disk-duplicates /目錄 --json --progress`。結果由標準輸出回傳，進度送到標準錯誤。非 UTF-8 路徑另有 `path_hex`。Agent 可查找 `cli.directory_duplicate_files`，以目前桌面帳號權限掃描絕對路徑。桌面、CLI 和 Agent 共用同一份唯讀掃描器。

在「檔案」開啟資料夾資訊並分析用量後，點「空資料夾」或按 Tab 切換頁籤。這份清單與其他用量排行來自同一次掃描，最多顯示 16 筆能用完整路徑開啟的結果。點資料夾或按 Enter 可在新分頁開啟，按 Ctrl+C 或點複製圖示可複製完整路徑。按 F5 重新掃描。搭配舊版掃描工具時，桌面只顯示該版本支援的頁籤。

在同一個用量視窗切到「空檔案」，按 Enter 複製完整路徑，按右方向鍵可在新分頁定位並選取檔案，包括隱藏檔。按 F5 可重新掃描。舊版掃描器不支援時會沿用原有的頁籤。

執行 `agenticos-monitor disk-usage /資料夾 10 --empty-files --json` 或呼叫 `cli.directory_empty_files`（絕對路徑 `path` 和字串 `limit`，範圍 1 至 16）。`empty_files.count` 是邏輯長度為零的一般檔案總數，`empty_files.largest` 依配置空間由大至小列出相對路徑，大小相同時依路徑位元組排序。硬連結只算一次，符號連結、特殊檔和長度大於零的稀疏檔不列入。相對路徑長達 4096 位元組時只計數。可併用 `--empty-dirs`，兩份結果來自同一次走訪。請核對 `read_errors` 與 `skipped_mounts`。空檔案可能是應用程式使用的標記，查詢不會修改檔案。

執行 `agenticos-monitor disk-usage /資料夾 10 --empty-dirs --json` 或呼叫 `cli.directory_empty_folders`（`path` 為絕對路徑，`limit` 為 1 到 16）可唯讀尋找空子資料夾。`empty_directories.count` 是確認為空的子目錄總數，不含起點。`largest` 依實際配置空間列出相對路徑，同大小依路徑位元組排序，長達 4096 位元組的路徑只計數。含隱藏檔、連結或空子目錄的資料夾都不算空。讀取失敗不列入，請一併查看 `read_errors` 與 `skipped_mounts`。可搭配 `--files` 在同次掃描取得大型檔案排行。

執行 `agenticos-monitor disk-usage /資料夾 10 --files --json` 可查詢前十名，`largest_files` 使用相對於指定目錄的路徑。Agent 可用 `cli.directory_largest_files` 取得相同排行。符號連結不會展開，硬連結資料只列一次，稀疏檔案依已配置區塊排序。

在同一個用量排行點「檔案類型」，或按 Tab 切換，可按已配置空間查看各類別的容量、項目數及占目錄總量的比例。類別依副檔名判斷，包含圖片、音訊、影片、文件與日誌、壓縮檔、安裝套件、磁碟映像、模型權重、程式碼與設定及其他檔案。硬連結檔案另列，避免同一資料以不同副檔名出現時重複計入。「資料夾與連結」包含根資料夾本身和掃描中已計入的非一般檔案。寫入時複製的檔案各自依檔案系統回報的配置區塊統計。[macOS 儲存空間分類](https://support.apple.com/guide/mac-help/change-storage-settings-mchl3d437fbc/mac)

用 `agenticos-monitor disk-usage /資料夾 --types` 可列出類型。加上 `--json` 可取得各類別的 `allocated_bytes` 與 `items`，搭配 `--files` 可取得各類別的 `files_count` 和 `largest_files`，路徑後可指定每組 1 至 16 筆。Agent 可用 `cli.directory_file_types` 查詢摘要，或用 `cli.directory_file_rankings` 搭配 `group_by` 設為 `type` 或 `age`，取得每組 1 至 8 筆。桌面可點選有箭頭的類型，或用上下鍵選取後按 Enter 展開前八筆。按 Esc 回到分類總覽。類型和排行共用同一次掃描，畫面沿用既有進度和取消操作。

用量排行的「修改時間」將一般檔案依最後修改時間分組，並顯示各組的檔案數、已配置空間及占一般檔案總量的比例。點任一分組或以方向鍵選取後按 Enter，可查看該組最多八個大型檔案，並開啟所在位置或複製完整路徑。按 Esc 回到分組總覽。總覽與排行共用一次掃描，硬連結只計一次。[Finder 檔案檢視與分組](https://support.apple.com/guide/mac-help/organize-your-files-in-the-finder-mchle9f0a1b2/mac)

終端機可用 `agenticos-monitor disk-usage /資料夾 --ages --json`。加上 `--files` 可取得每組的大型檔案排行，並可在路徑後指定 1 至 16 筆上限。Agent 可使用 `cli.directory_file_ages` 查詢分組摘要。期間以掃描開始時間為基準，分為最近 7 天、超過 7 天至 30 天、超過 30 天至 365 天及超過 365 天。未來日期和無法取得的修改時間各有一組。讀取權限與掛載範圍沿用原本的用量排行。[Linux statx 修改時間欄位](https://man7.org/linux/man-pages/man2/statx.2.html)

原生元件共用圓角選取色塊、樹狀縮排與細捲軸。清單超出可視範圍時，可拖曳滑塊、點捲軸軌道、轉動滑鼠滾輪，或按 Page Up／Page Down。捲軸閒置約 1.5 秒後隱藏，移入捲軸區、再次捲動或拖曳時顯示。滑鼠在左欄時，滾輪只捲動資料夾樹狀檢視。目錄清單先顯示資料夾，再列出一般檔案與大小。選取後按「開啟」或 Enter 可進入資料夾，或預覽文字與圖片。按 F2 或「更名」可修改名稱。名稱重複時會保留原有檔案。[Apple 樹狀檢視](https://developer.apple.com/design/human-interface-guidelines/outline-views) · [Apple 捲動檢視](https://developer.apple.com/design/human-interface-guidelines/scroll-views) · [Pixel UI 桌面示範](https://www.youtube.com/watch?v=j0sSBe7RcR0)

圖片預覽支援 PNG、JPEG、WebP、BMP 和 GIF，動畫顯示第一格。開啟後會依圖片比例置中、顯示原始像素尺寸，並依圖片記錄的方向調整顯示。按「返回」或 Esc 可回到原來的目錄或搜尋結果。圖片在背景處理，透明區以白底顯示。解碼上限為 64 MiB、2,400 萬像素及每邊 8,192 像素。UTF-8 文字預覽會顯示檔案開頭 8 KiB。[FastFileViewer](https://github.com/VaderChen/FastFileViewer) · [Rust 圖片解碼](https://docs.rs/image/latest/image/)

在目錄或搜尋結果選取檔案後，按空白鍵可開啟或關閉快速預覽。預覽中可按左右方向鍵，或點「上一個」「下一個」切換。會沿用原清單的順序，目錄可跨頁，關閉後會保留最後瀏覽的項目。遇到無法讀取或預覽的檔案，會顯示原因並可繼續切換。[Apple Quick Look 操作](https://support.apple.com/en-gb/guide/mac-help/mh14119/27/mac/27)

預覽 UTF-8 CSV 或 TSV 時，點上方的表格圖示或按 T，即可在純文字與表格之間切換。表格加上列號與欄位字母，第一列照原檔顯示。方向鍵可選取儲存格，Ctrl+C 可複製其中的文字。捲軸用來瀏覽列，下方箭頭可橫向瀏覽欄位，右上方的上一個與下一個圖示可繼續預覽同一資料夾的其他檔案。按 F5 可重新讀取表格。CSV 支援引號內的逗號、雙引號和換行，TSV 以 Tab 分欄並保留引號。公式會顯示為文字。[CSV 格式說明](https://www.rfc-editor.org/rfc/rfc4180)

終端機可執行 `agenticos --files table-preview 檔案.csv` 取得 JSON，Agent 可用 `cli.host_table_preview` 查詢指定的絕對路徑。兩者沿用與桌面相同的預覽上限，每次讀取開頭最多 1 MiB、128 列及 24 欄，每格最多保留 192 個 UTF-8 位元組，全部欄值合計最多 16 KiB。預覽達到上限時，桌面會提示只顯示部分內容，JSON 則分別標示列、欄及儲存格是否縮短。

按空白鍵或 Enter 可在檔案視窗預覽 PDF。底部顯示目前頁數和總頁數，可用翻頁圖示、Page Up 或 Page Down 切換 PDF 頁面。每次在背景繪製一頁，載入時顯示等待動畫，可按 Esc 返回。預覽支援 64 MiB 以內、無須輸入密碼的 PDF。翻頁時若檔案已變更，需重新開啟。標準安裝從套件庫取得 Poppler。使用獨立桌面封存檔安裝時，可用 Alpine 的 `apk add poppler-utils` 補齊。終端機可用 `pdfinfo ./文件.pdf` 查頁數、`pdftotext ./文件.pdf -` 擷取文字，或用 `pdftoppm -f 1 -l 1 -singlefile -png ./文件.pdf 預覽` 匯出第一頁。[Alpine Poppler 套件](https://pkgs.alpinelinux.org/package/v3.24/main/aarch64/poppler-utils)

二進位檔案的快速預覽會顯示位元組偏移量、十六進位值及可列印的 ASCII。文字和圖片預覽也可點底部的「十六進位」切換。每次讀取 256 個位元組，可用捲軸查看該段，或按底部箭頭及 Page Up／Page Down 前後瀏覽。點「跳至」或按 G，可以輸入十進位或以 `0x` 開頭的偏移量。Ctrl+C 會複製目前這段的十六進位值。偵測到檔案在翻頁之間變更時，系統會要求重新讀取。[Windows PowerShell Format-Hex](https://learn.microsoft.com/en-us/powershell/module/microsoft.powershell.utility/format-hex?view=powershell-7.6)

終端機可使用 `hexdump -Cv -s 512 -n 64 檔案`，也可執行 `agenticos --files hex 檔案 0x200 64`。AgenticOS 命令預設讀 256 個位元組，一次最多輸出 4,096 個位元組。[BusyBox hexdump](https://busybox.net/downloads/BusyBox.html)

要建立空白檔案，可在資料夾的右鍵選單或右側清單選「新增檔案」。終端機可執行 `agenticos --files create-file 路徑`，同名項目會保留。開啟文字預覽後，按「編輯文字」可在原生視窗編輯多行文字，使用滑鼠選取、系統輸入法及 Ctrl+C、Ctrl+X、Ctrl+V。按「儲存」或 Ctrl+S 套用文件，預覽會自動重新載入。關閉或改開其他檔案時，編輯器會詢問如何處理未儲存的內容。[macOS 純文字文件操作](https://support.apple.com/en-lamr/guide/textedit/txtee6663a0e/mac)

從左上角系統選單選「文字編輯器」可直接開始未命名的文件。工具列的「新增」與「開啟」也可用 Ctrl+N 和 Ctrl+O 操作。首次儲存時可選擇資料夾與檔名，新文件使用 UTF-8 和 LF 換行。新建或開啟其他檔案前，可選擇儲存、捨棄或取消。若選取的檔案無法開啟，原本的內容會留在編輯器。

原生視窗支援 64 KiB 以內的 UTF-8 純文字，儲存時保留既有 UTF-8 BOM、LF 或 CRLF 換行、權限及可讀寫的延伸屬性。檔案服務以一般 Linux 帳號在原目錄準備內容，核對原檔版本後以原子換檔儲存。若原檔已被外部修改，編輯器會提示並保留緩衝區。硬連結及其他帳號擁有的檔案可預覽，儲存由系統拒絕。

點工具列的放大鏡或按 Ctrl+F，可在目前文件搜尋單行文字。搜尋會區分大小寫並標示目前符合項目。點上下箭頭或按 F3／Shift+F3 循環查看。選取一段單行文字後開啟搜尋列，可直接用它搜尋。Ctrl+H 會展開取代欄。可選擇逐筆或全部取代，也可用 Ctrl+Enter／Ctrl+Shift+Enter 執行。全部取代若會超過文件上限，會在變更前提示。文件內可按 Ctrl+Z 恢復最近的編輯，按 Ctrl+Shift+Z 重做，整批取代算一次編輯。搜尋與取代欄沿用系統輸入法及剪貼簿。按 Esc 可回到文件。[macOS TextEdit 搜尋與取代](https://support.apple.com/guide/textedit/find-and-replace-text-txtef6cfde1a/mac) · [Windows 文字編輯快捷鍵](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows)

點「跳到指定行」圖示或按 Ctrl+L，輸入 `42` 或 `42:7` 後按 Enter。搜尋列關閉時也可按 Ctrl+G。行欄從 1 起算，欄號按 Unicode 碼位計算，Tab 算一欄。定位會捲動到指定位置，超出範圍時保留游標並提示。定位到目前文件時會使用已開啟的內容，包括尚未儲存的變更。[VS Code 的行欄定位](https://code.visualstudio.com/docs/configure/command-line)

文字編輯器右下角顯示游標行號與欄號，按一下可開啟或收起定位欄。選取文字時，狀態列也會顯示選取行數和 Unicode 字元數。視窗縮窄時會先省略選取行數，再縮成行號與欄號，空間不足時優先保留未儲存與錯誤提示。輸入法顯示組字預覽時，暫時隱藏右側統計。桌面與 CLI 共用統計，文件版本與選取兩端都相同時會重用計算結果。

在同一個定位欄輸入 `12-18` 可選取第 12 到 18 行，包括中間的換行，保留第 18 行之後的換行。`12-12` 只選第 12 行的內容，若該行空白，游標停在行首。範圍須由小到大，不可混用欄號。超出文件範圍時，編輯器保留原來的選取。定位本身不會修改文件或增加復原紀錄。

在文件內選取文字後，按 `Tab` 可在每個非空行的行首加入一個定位字元，顯示寬度為四格。按 `Shift+Tab` 可移除一個行首定位字元或最多四個前導空格。選取若剛好結束在下一行行首，該行保持原樣。未選取時，`Tab` 在游標處插入定位字元，`Shift+Tab` 減少當行縮排。也可以用 `Ctrl+]` 增加或 `Ctrl+[` 減少當行或選取範圍的縮排。整次操作可用 `Ctrl+Z` 復原、`Ctrl+Shift+Z` 重做，並保留選取方向。

在文件內按 `Alt+↑` 或 `Alt+↓` 會將游標所在行往上或往下搬移一行。加按 `Shift` 會在上方或下方建立副本，游標跟著移到副本。若有選取文字，這些操作會涵蓋選取範圍碰到的整行，終點正好落在行首時排除該行。搬移到首尾邊界後再往外移動不會更動文件。搬移與複製均保留剪貼簿內容，可一次復原整段變更。

終端機可執行 `agenticos --open-result text-editor '/home/agenticos/notes.txt' --at 12-18`。Agent 可將 `12-18` 傳入 `cli.host_file_open_at` 的 `location`。用 `agenticos --editor-position --json` 或 `cli.desktop_text_position` 核對時，`anchor_line`、`anchor_column` 是選取的固定端，`line`、`column` 是游標端，`selected` 表示兩端是否不同。請等待載入及未儲存提示結束後再核對。查詢不會傳回文件內容。

`selected_lines` 計算選取涵蓋的行數，兩端順序不影響結果，終點位於行首時排除該行。`selected_characters` 計算 Unicode 純量值，換行與 Tab 各算一個，組合字可能包含多個純量值。`selected_bytes`、`document_bytes` 和 `document_lines` 分別表示選取區的位元組數、整份文件的位元組數與行數。統計以編輯器內的 UTF-8 文字為準，含尚未儲存的修改，CRLF 載入後按 LF 計算。已載入文件且未選取時，選取統計為 0。CLI 會依桌面支援的協定逐級查詢，第二版可從選取端點推算行數，第一版只有游標位置。無法取得的統計回傳 `null`。

終端機可執行 `agenticos --open-result text-editor '/home/agenticos/notes.txt' --at 42:7` 要求開啟檔案並定位。`agenticos --editor-position --json` 會查閱目前的路徑、行欄及載入或確認狀態。Agent 可用 `cli.host_file_open_at` 送出定位要求，再用 `cli.desktop_text_position` 核對結果。若前一份文件有未儲存變更，定位會等待使用者確認切換。

點「另存副本」或按 Ctrl+Shift+S，可在共用檔案選擇視窗指定資料夾和檔名。原檔發生外部修改時，Ctrl+S 也會開啟同一個視窗。副本取自編輯器緩衝區，沿用開啟時的文字格式，以目前帳號的私有權限建立。遇到同名檔案、資料夾或符號連結時，請換一個名稱。即使在確認後才出現同名項目，原子建立也會保留該項目。另存完成後，編輯器切換到新檔，後續儲存會更新副本。[macOS TextEdit 的另存副本](https://support.apple.com/en-az/guide/textedit/txtee6663a0e/mac)

文字預覽的終端機圖示可另開分頁執行 `vi`。按 `i` 開始輸入，按 Esc 後輸入 `:wq` 並按 Enter 即可儲存離開。編輯器正常結束時會關閉編輯分頁並更新文字預覽。若編輯時已切換至其他工作中的視窗，會留在該視窗。

桌面以終端機使用的 Linux 帳號執行檔案操作。終端機直接執行原生的 `ls`、`cat`、`head`、`mkdir` 或 `mv`。AgenticFS 工作區可使用主控台的 `ls`、`cat` 與 `mkdir`。[BusyBox 指令手冊](https://busybox.net/BusyBox.html)

選取檔案或資料夾後，可用工具列、右鍵選單或 Ctrl+C、Ctrl+X 複製或剪下。切換到目的地後按「貼上」或 Ctrl+V。目錄樹右鍵選單開著時，快捷鍵會直接作用在反白的資料夾。Command 鍵也可使用同樣的捷徑。複製完成後可貼到另一個資料夾，移動完成後會清除待移動狀態。複製會保留符號連結的原始指向。檔案或目錄同名時，貼上會保留目的地原有項目。內嵌 WebView 的網頁欄位也使用 Ctrl+C 與 Ctrl+V。

右鍵選「貼上並保留兩份」，或按 Ctrl+Shift+V／Command+Shift+V，可在同名時將這次貼上的項目存成另一個名稱。例如 `報告.txt` 可貼成 `報告 (copy).txt`，該名稱已存在時會繼續編號。可一次貼上多個檔案、資料夾或符號連結，也可從目錄樹的剪貼簿子選單執行。無衝突的項目沿用原名。目的地若在提交的瞬間被其他程序使用，會再找下一個名稱。CLI 可用 `agenticos --files copy --keep-both 來源 目的目錄` 或 `agenticos --files move --keep-both 來源 目的目錄`，沿用桌面轉移規則。

在資料夾的檔案清單可按 Ctrl 或 Command 點選多個項目，也可按住 Shift 點選一段範圍。Ctrl+A、Command+A 或右鍵的「全選」會選取當前清單中符合隱藏項目設定的所有項目。每次最多選取 1,024 項，捲動或切換分頁會保留各分頁的選取。右鍵點已選項目可對整組複製、剪下或移入垃圾桶。批次操作結束會顯示成功與失敗的數量，並更新受影響的目錄分頁。剪下後貼上若有部分失敗，可將尚未搬移的項目貼到其他位置。[Finder 選取操作](https://support.apple.com/en-euro/guide/mac-help/mchlp1378/27/mac/27)

選取一個有副檔名的一般檔案後，從右鍵選單的「更多」選「選取同類檔案」，或按 Ctrl+Shift+J（Command+Shift+J）。例如從 JPG 可一併選取同一資料夾的 PNG、WebP 等圖片。分類沿用檔案搜尋規則，未辨識的格式只選同副檔名。選取會跨頁並沿用排序與隱藏檔設定，排除目錄和符號連結。超過 1024 筆時保留原選取。

在一般資料夾中，可直接從「更多操作」選取空檔案、無副檔名檔案或符號連結。對應的 `agenticos --file-selection` 與 MCP `desktop_file_selection` 動作依序為 `empty-files`、`no-extension`、`links`。三者都依目前分頁的排序和隱藏檔設定跨頁選取，不需先選基準檔。空檔只包含大小為零的一般檔案。無副檔名包含尾端為句點的檔名，以及顯示隱藏檔時的 `.env`。符號連結包含失效連結，選取時不會跟隨目標。

終端機可用 `agenticos --file-selection same-category --json`，本機 MCP 使用 `desktop_file_selection` 的 `same-category` 動作。收到 `pending: true` 時，等 `info` 回報完成再以 `selected_files` 查閱結果。

在資料夾或垃圾桶點工具列的勾選圖示，或按 F8，可開啟目前分頁的勾選模式。用手指或滑鼠點選整列可切換勾選，鍵盤也可用方向鍵移動焦點，再按空白鍵勾選。跨頁仍可累加選取，並沿用複製、移動或還原等批次操作。按 Esc 或再點一次工具列圖示會結束勾選模式，保留已選項目。從同一個已解鎖的桌面帳號可執行 `agenticos --file-selection --json` 查詢模式及選取數量，或傳入 `on`、`off` 切換。[Windows 檔案總管的項目核取方塊](https://support.microsoft.com/en-us/windows/experience/fileexplorer/file-explorer-in-windows)

檔案清單和垃圾桶都可按 Ctrl+Shift+I 反向選取，或按 Ctrl+Shift+A 取消選取。右鍵點已選項目可使用相同的操作。反向選取涵蓋整份清單，沿用隱藏項目設定。若結果超過 1,024 項，系統會提示並保留原選取。[Windows 檔案總管的選取方式](https://www.noc.edu/wp-content/uploads/2024/04/Windows11_WhatsNew_QuickRef.pdf#page=1)

多選後按 Ctrl+I、Command+I，或從右鍵選單點「取得資訊」，可查看跨頁的選取摘要。資料夾與垃圾桶共用這個畫面，返回後保留選取。摘要列出檔案、資料夾、符號連結和無法讀取的項目數。檔案大小與配置空間以所選的一般檔案為範圍。相同 inode 的硬連結各自計入項目數和邏輯大小，配置空間合計一次。個別資料夾可從單選的「取得資訊」計算目錄用量。終端機可執行 `agenticos --files selection-info 路徑…` 或 `agenticos --files selection-info-json -- 路徑…`。

需要 Agent 幫忙統計時，可提供要合計的檔案絕對路徑，並詢問「這些檔案大小合計是多少？」Agent 可從工具目錄找到 `cli.host_file_selection_info`。此工具沿用選取摘要的統計規則，以桌面帳號權限讀取中繼資料，回傳分類數量、邏輯大小與配置空間。路徑以 `paths_json` 傳入 JSON 字串陣列，每次最多 1,024 個路徑，編碼上限為 32 KiB。

選取多個項目後，按 F2、點「批次更名」，或在右鍵選單選「更名」。可加入前綴、加入後綴或取代檔名中的文字。檔案副檔名會保留，資料夾則使用完整名稱。預覽表可捲動查看所有項目，名稱被占用或來源變更時，請調整規則並重新預覽。套用時，檔案系統若在操作期間拒絕個別項目，畫面會統計結果並保留失敗項目的選取。終端機可先執行 `agenticos --files rename-preview . suffix -備份 a.txt b.txt`，再以首列的預覽識別碼執行 `agenticos --files rename-apply . 識別碼 suffix -備份 a.txt b.txt`。[Finder 批次更名](https://support.apple.com/en-gb/guide/mac-help/mchlp1144/27/mac/27)

選「連續編號」可指定共同名稱、起始編號、編號位置和分隔符號，依選取順序產生新名稱。共同名稱留空可保留每個項目的原名。分隔符號預設為 `-`，留空則直接相連。起始編號輸入 `001` 時會保留三位寬度，例如 `旅行-001.jpg`、`旅行-002.png`。預覽會列出實際順序，可沿用「復原更名」。終端機可用 `agenticos --files rename-preview . number 旅行 001 after a.jpg b.png`，再把同一組參數與預覽識別碼交給 `rename-apply`。將 `after` 換成 `before` 可在名稱前面加編號。[Finder 批次更名格式](https://support.apple.com/en-gb/guide/mac-help/mchlp1144/27/mac/27)

可用 `agenticos --find-tools '只預覽批次更名，不要套用批次更名' --json` 查找 `host_rename_preview`。查詢「查看上次批次更名能否復原」會找到 `host_rename_undo_status`。一般與按需 MCP 搜尋也採用相同規則。若唯讀工具未獲授權，這些查詢會回傳空清單。明確點名的工具仍依權限查找。搜尋本身不會修改檔案。

若要保留每張相片的名稱，可執行 `agenticos --files rename-preview . number-with '' 001 before _ 山景.jpg 夜景.png`，預覽結果為 `001_山景.jpg` 和 `002_夜景.png`。本機工具 `host_rename_preview` 的 `request` 可傳入 JSON 字串 `{"mode":"number","start":"001","position":"before","separator":"_","names":["山景.jpg","夜景.png"]}`。省略 `text` 會保留各自原名，省略 `separator` 則使用預設分隔符號。確認預覽後才能以相同請求及其 `token` 呼叫 `host_rename_apply`。

同批項目如果會依序讓出名稱，可直接重新編號。例如將 `照片-001.txt` 和 `照片-002.txt` 的起始編號改為 `002`，系統會先將第二個檔案更名為 `照片-003.txt`，再將第一個檔案更名為 `照片-002.txt`。預覽仍依選取順序。外部檔案占用、重複目標或循環換名會顯示衝突。套用與復原都使用核心的禁止覆寫操作。中途發生錯誤時，需等前項讓出名稱的項目會保留原名。 [Linux renameat2 手冊](https://man7.org/linux/man-pages/man2/rename.2.html)

可將右側清單的一個或多個項目拖到資料夾、左側目錄樹、常用資料夾或其他已開啟的資料夾分頁。有效的放置目標會加上描邊並顯示操作。放開時同磁碟移動，跨磁碟複製並保留來源。按住 Alt 放開可複製，按 Esc 可取消。放置沿用原有的同名保護、處理動畫與批次結果，也可以繼續用鍵盤剪貼。[Finder 拖放操作](https://support.apple.com/en-gb/guide/mac-help/mh26885/27/mac/27)

拖曳時將指標停在清單或目錄樹的上、下緣，可自動捲動。長清單會在背景載入後續項目，保留原本選取。等目標出現描邊再放開，即可移動或複製。也可直接拖到側欄已掛載的磁碟區。若換頁期間放開，或拖曳中的目標磁碟已卸載，這次操作會取消。傳輸開始前會再次核對 Linux 的掛載識別碼，整批使用同一個已開啟的磁碟目錄。

複製、剪下後貼上、拖放及製作副本時，檔案視窗底部會顯示已處理的項目數和已複製容量。單一檔案也會顯示百分比。資料夾和批次操作沿用項目數作為進度，資料量隨實際複製更新。「取消」或 Esc 會在下一個檢查點停止。已完成的項目會保留，尚未提交的複製內容會清除。批次取消後可從結果查看完成與未完成的項目。[Windows 傳輸進度介面](https://learn.microsoft.com/windows/win32/uxguide/progress-bars)

終端機可用 `cp -Rn 來源 目的目錄` 複製，或 `mv -n 來源 目的路徑` 移動並保留同名項目。桌面在資料完整複製後才公開目的項目。[BusyBox 指令手冊](https://busybox.net/BusyBox.html)

選取項目後，按 Delete、在右鍵選單選「移入垃圾桶」，或使用視窗按鈕。左欄「垃圾桶」會列出原名稱、移入時間和原始位置。點選項目後按「還原」或 Enter。原位置已有同名項目，或原資料夾已不存在時，檔案會保留在垃圾桶。跨磁碟時使用來源磁碟提供的個人垃圾桶，並保留檔案原有的權限與屬性。[freedesktop 垃圾桶規格](https://specifications.freedesktop.org/trash/latest/)

垃圾桶支援 Ctrl 或 Command 點選、Shift 選取連續範圍，以及 Ctrl+A 或 Command+A 全選。選取以垃圾桶項目識別碼保存，可跨頁選取同名檔案。按「還原」、Enter 或右鍵的「還原」即可整批處理。完成後會顯示成功與失敗數，並保留失敗項目的選取。當救援媒體只更新桌面時，舊版檔案服務可以繼續單項還原。[Finder 多選操作](https://support.apple.com/en-euro/guide/mac-help/mchlp1378/27/mac/27) · [Windows 資源回收筒還原](https://support.microsoft.com/en-us/onedrive/restore-your-onedrive-files.)

CLI 可用 `agenticos --files trash 路徑` 移入垃圾桶，透過 `agenticos --files trash-list` 查詢項目識別碼，再執行 `agenticos --files restore 項目識別碼 [項目識別碼…]`。批次最多 1,024 項。部分失敗時，CLI 會列出相應的識別碼與原因，並以非零狀態結束。清單會合併個人垃圾桶與目前可存取的磁碟垃圾桶。原始位置紀錄缺失的項目會標為「原始位置不明」。

原資料夾找不到，或原位置已有同名檔案時，可在垃圾桶點資料夾圖示、選右鍵「還原至資料夾」或按 F7，再選擇同一檔案系統內的目的資料夾。可一次還原多個項目。目的地的同名項目與失敗的垃圾桶項目會保留。終端機可用 `agenticos --files restore-to 目的資料夾 項目識別碼…`。

`agenticos --files trash-list-json [起始項目]` 與 Agent 的唯讀工具 `cli.host_trash_items` 可查項目名稱、原位置、種類、移入時間及識別碼。從 `start=0` 開始，依 `next_start` 續讀。原位置不明時可依清單名稱選擇還原資料夾。

在垃圾桶點放大鏡或按 Ctrl+F／Command+F，可用檔名或原始路徑搜尋，不分大小寫。所有可存取的磁碟垃圾桶都納入查詢。跨頁選取、全選、反向選取和批次還原以符合條件的項目為範圍。點搜尋字詞旁的 × 可回到完整清單。清空垃圾桶可在完整清單中使用。終端機可執行 `agenticos --files trash-search '季報' --json`，將 `next_start` 放在關鍵字後、`--json` 前可續讀。省略 `--json` 會以終端機表格列出結果。[Windows 資源回收筒搜尋介面](https://cbseacademic.nic.in/web_material/Curriculum20/publication/secondary/emp-X.pdf#page=36)

Agent 可使用唯讀工具 `cli.host_trash_search`，提供搜尋文字 `query` 和起始位置 `start`，沿用相同搜尋文字並以 `next_start` 續查。

在垃圾桶按「清空垃圾桶」，確認永久刪除後會在背景處理目前可存取的垃圾桶。確認視窗預設選取「取消」，可按 Esc 離開。完成後顯示移除項目數及錯誤數，同時重新載入其他垃圾桶分頁。CLI 對應命令為 `agenticos --files trash-empty --yes`，出現錯誤時回傳非零狀態。刪除資料夾時會移除符號連結本身，並保留其指向的外部檔案。遇到子掛載點時會保留該掛載內容及仍未移除的垃圾桶項目。[macOS 垃圾桶操作](https://support.apple.com/en-ie/guide/mac-help/mchlp1093/27/mac/27)

點選「搜尋」或按 Ctrl+F、Command+F，可在目前資料夾及其子資料夾搜尋檔案和資料夾名稱。輸入名稱片段後按 Enter，搜尋不分大小寫。找到的項目會逐筆顯示，期間可捲動、停止搜尋、開啟項目或前往所在資料夾。搜尋沿用原生視窗的等待動畫，畫面最多顯示前 512 筆。終端機可用 `find . -iname '*報告*'` 依原生 Linux 語法搜尋。[Windows 檔案總管搜尋](https://support.microsoft.com/en-us/office/foundations-experiences/find-what-you-need-with-microsoft-search?ad=us&rs=en-001&ui=en-us) · [BusyBox find 手冊](https://busybox.net/BusyBox.html#find)

搜尋依終端機帳號的權限列出檔名，符號連結本身可列為結果。遞迴搜尋跳過符號連結所指向的資料夾及 `/proc`、`/sys` 等核心資訊檔案系統。若部分位置無法讀取，會保留已找到的項目並顯示提示。

搜尋視窗可用滑鼠或 Tab 在「名稱」、「文字內容」及「條件」之間切換。Ctrl+Shift+F 或 Shift+Command+F 可直接進入內容搜尋。內容搜尋以單行文字片段比對 UTF-8 檔案，忽略大小寫，逐筆顯示檔案及第一個命中的行號。按 Enter 或空白鍵可從命中處預覽，再按「編輯文字」可將游標移到該行。預覽與編輯器會各自重新比對目前內容，並在文字已移除時顯示提示。若編輯器已開啟同一份文件且有未儲存的變更，會保留目前的編輯內容與游標。搜尋會略過二進位檔、符號連結及超過 2 MiB 的檔案，並沿用目前分頁的隱藏檔設定。終端機可用 `agenticos --files search-content 目錄 文字` 取得「路徑:行號」，或用 `grep -rniF -- '文字' 目錄` 列出相符的行。

在「文字內容」點 **Aa** 可切換是否區分大小寫，點 **.*** 可用正規表示式逐行搜尋。鍵盤可用 Ctrl+I 和 Ctrl+R，Command 也可搭配相同按鍵。例如以 `^ERROR [0-9]+` 找出每行開頭的錯誤代碼。預覽、編輯器定位及重新開啟已儲存的搜尋會沿用這兩個選項。CLI 可用 `agenticos --files search-content 目錄 '^ERROR [0-9]+' --regex --case-sensitive`，或改用 `search-content-json` 取得結構化結果。

「文字內容」的 `|ab|` 按鈕或 Ctrl+B 可切換全字比對。可搭配「區分大小寫」和檔案條件，與正規表示式互斥。搜尋、預覽、編輯器定位及儲存的搜尋共用相同規則。比對時會去除查詢首尾空白，查詢上限 4096 個 UTF-8 位元組。左右不能緊鄰 Unicode 詞字元，例如字母、數字、底線或組合記號。搜尋 `error` 能找到 `(ERROR)`，會略過 `errors` 和 `error_count`。連續漢字視為同一段，要在「年度報告」內找「報告」可關閉全字比對。

終端機可用 `agenticos --files search-content-json 目錄 error --whole-word --filter 'ext:log'`。加上 `--case-sensitive` 可限定大小寫。儲存的搜尋模式分別為 `content-word` 和 `content-word-case`。

在「文字內容」的「檔案條件」輸入 `ext:log depth:2`，即可只搜尋兩層內的 `.log` 檔案。也可加入檔名片段、大小、修改日期或 `scope:volume`。結果逐筆顯示首個命中的行號，可預覽、跳到編輯器，並把文字與檔案條件一起儲存。按 Tab 可從文字欄移到條件欄。終端機可執行 `agenticos --files search-content-json 目錄 'ERROR' --filter 'ext:log depth:2'`。Agent 可用 `cli.host_filtered_text_search`，並指定 `path`、`query`、`filter` 與 `mode`。`scope:volume` 會核對實際開啟的檔案描述元，避免跨入其他掛載點。[Linux openat2 手冊](https://man7.org/linux/man-pages/man2/openat2.2.html)

預設的文字片段搜尋、預覽與編輯器定位共用 Unicode 小寫比對。確認整份檔案是 UTF-8 文字後，沿換行切段轉小寫，找到首筆便停止轉換。這讓早段命中可以更快回傳，也保留希臘文字母等依上下文變化的大小寫規則。單行超過區段大小時會完整處理該行。正規表示式以每行為範圍，支援 Unicode，可接受最長 4096 個 UTF-8 位元組的式子。[Rust 文字大小寫規則](https://doc.rust-lang.org/std/primitive.str.html#method.to_lowercase)

以十份約 1.51 MiB 的合成多語文件在實機暫存檔案系統交錯量測六輪。搜尋第二行出現的詞時，從啟動查詢到第一筆桌面訊息的耗時中位數在 P10 ARM64 由 89.90 降至 15.57 毫秒，在 Local_NVidia x64 由 8.08 降至 1.42 毫秒。完成同批查詢的程序峰值常駐記憶體分別下降 41.9% 與 27.2%。改查檔尾或不存在的片段時，多語文件的總耗時約增加 0.9% 至 3.8%。兩版的桌面、JSON 與預覽結果均逐位元組相同。

「條件」分頁可輸入 `kind:file ext:pdf 季報`，只列出名稱含「季報」的 PDF 檔案。也可輸入 `kind:folder` 查資料夾，或用 `kind:link` 查符號連結本身。類型和副檔名條件放在名稱片段之前，可以一起使用。副檔名比對最後一段，名稱與副檔名均忽略大小寫。符合條件的項目逐筆顯示，只有命中項目會計入結果上限。CLI 可用 `agenticos --files search-filtered 目錄 'kind:file ext:pdf 季報'`，或以 `search-filtered-json` 取得結構化結果。Agent 可搜尋「依副檔名找檔案」，由 `cli.host_filtered_search` 使用同一組查詢規則。[Finder 縮小搜尋範圍](https://support.apple.com/en-hk/guide/mac-help/mh15155/27/mac/27)

在「條件」或「內容」的檔案篩選欄使用 `glob:` 就能比對完整檔名。比如 `glob:季報-????.pdf` 可以找到「季報-2026.PDF」。`?` 比對一個 Unicode 碼位，`*` 比對零個或多個碼位，其他符號按字面比對。比對忽略大小寫，只看各層的項目名稱，不接受路徑。名稱包含空白時，用半形雙引號包住條件值。

多個 `glob:` 只需符合其中一個。符合任一 `-glob:` 的項目都會從結果移除。其他條件仍須全部符合。儲存搜尋與 MCP 的 `host_filtered_search`（`query`）、`host_filtered_text_search`（`filter`）也支援這些規則。

```sh
agenticos --files search-filtered /home/agenticos/docs 'kind:file glob:"季報 *.pdf" glob:*.docx -glob:*草稿*'
agenticos --files search-content /home/agenticos/project TODO --filter 'glob:*.rs -glob:*_test.rs'
```

在檔案管理員的「條件」或「內容」篩選欄輸入 `dir:src`，只搜尋起點下各層名為 `src` 的資料夾內部。比對完整名稱並忽略大小寫，含空格時用雙引號括住名稱。多個 `dir:` 符合任一項即可，`-dir:` 優先排除整個子樹。搜尋起點本身不參與名稱比對，進入符合的資料夾後才開始列出結果，不跟隨符號連結。`depth:` 仍從搜尋起點計算。可儲存為常用搜尋，MCP 的 `host_filtered_search` 與 `host_filtered_text_search` 分別以 `query` 和 `filter` 傳入相同條件。

```sh
agenticos --files search-filtered /home/agenticos/projects 'dir:src dir:"共用 元件" -dir:build ext:rs'
agenticos --files search-content-json /home/agenticos/projects TODO --filter 'dir:src -dir:build ext:rs'
```

要略過整個子資料夾，在「條件」或「內容」的檔案篩選欄輸入 `-dir:build -dir:node_modules -dir:"舊 資料"`。條件放在檔名片段之前，會在每一層比對完整資料夾名稱，忽略大小寫。同名的一般檔案及名稱較長的目錄仍可搜尋。搜尋起點本身不受影響。可儲存為常用搜尋。路徑分隔符、雙引號字元、空名稱、`.` 和 `..` 無效。

```sh
agenticos --files search-filtered /home/agenticos/project '-dir:build -dir:vendor ext:rs'
agenticos --files search-content /home/agenticos/project TODO --filter '-dir:build -dir:"Old Files" ext:rs'
```

MCP 的 `host_filtered_search` 使用 `query`，`host_filtered_text_search` 使用 `filter`，兩者支援相同的排除條件。被排除的子樹不會計入讀取失敗筆數。

搜尋多種文件時，在名稱片段之前重複 `ext:`。例如 `kind:file ext:pdf ext:docx 季報` 可找出名稱含「季報」的 PDF 或 DOCX。要排除檔案，使用 `-ext:bak -ext:tmp`，沒有副檔名的檔案會保留。這些條件只比對檔案與連結的最後一段副檔名，搜尋仍會進入子資料夾。相同條件重複只計一次，同時納入與排除同一副檔名會回報錯誤。逗號視為副檔名的一部分。

桌面「條件」、「文字內容」的檔案條件、儲存的搜尋與本機 MCP `host_filtered_search`（`query`）、`host_filtered_text_search`（`filter`）共用上述規則。終端機範例如下。

```sh
agenticos --files search-filtered-json "$HOME" 'kind:file ext:pdf ext:docx 季報'
agenticos --files search-content-json "$HOME" 'error' --filter 'ext:txt ext:log depth:2'
```

在條件前加入 `depth:1` 只查起點下的直接項目，`depth:2` 再納入下一層。加入 `scope:volume` 只查起點所在的掛載範圍，省略其他掛載的目錄與檔案，包含同一裝置上的 bind mount。範例 `scope:volume depth:2 ext:pdf` 可儲存並重開，也可交給 CLI 或 Agent。新核心用 `openat2` 在開啟項目時核對掛載。P10 的舊核心可使用 `/proc/self/fdinfo` 的掛載 ID 核對。[Linux openat2 手冊](https://man7.org/linux/man-pages/man2/openat2.2.html) · [Linux fdinfo 手冊](https://man7.org/linux/man-pages/man5/proc_pid_fdinfo.5.html)

在「條件」或「內容」分頁，按上方時鐘旁的「修改時間」或「存取時間」切換日期欄位，再按日期按鈕加入條件。兩種日期可同時設定，檔案必須符合兩者。依視窗寬度，每頁最多顯示四個、八個或十二個選項。若日期分頁顯示，按右上角的日曆圖示可依序切換近期日期、週與月、季與年。選取日期後，再按已選取的按鈕即可移除。切換日期會保留其他條件。在「內容」分頁，日期加在檔案條件欄，搜尋文字維持原樣。

以 `accessed:` 查詢檔案系統記錄的最後存取日期，日期語法與 `modified:` 相同。磁碟掛載設定可能停用或延遲存取時間更新，備份、索引和內容搜尋也可能更新紀錄。請先用條件搜尋篩選，再決定是否讀取內容。

日期可用 `=`、`<`、`<=`、`>`、`>=` 比較單日或一段日曆期間。`<last30d` 指最近 30 個日曆日開始前，`>lastmonth` 指上個月結束後。`>=` 從起日算起，`<=` 算到迄日。自訂起訖範圍請直接用 `..`，不要再加比較符號。

「本週」用 `modified:thisweek`，從週一算到今天。「上週」用 `modified:lastweek`，涵蓋前一個週一至週日。「本月」用 `modified:thismonth`，從本月一日算到今天。「上月」用 `modified:lastmonth`，涵蓋上個月一日至月底。例如在 3 月 15 日查「上月」會得到整個 2 月的檔案，查「近 30 天」則會包含 3 月 1 日至 15 日。

「本季」用 `modified:thisquarter`，「上季」用 `modified:lastquarter`。日曆季從 1、4、7、10 月的第一天開始。「今年」用 `modified:thisyear`，「去年」用 `modified:lastyear`。本季與今年只查到今天，上季與去年涵蓋完整期間。每個條件已包含起訖日，請單獨使用。儲存搜尋後再開啟，會以執行時的本地日期重新計算。

`modified:today` 和 `modified:yesterday` 可單獨使用，也可以作為範圍端點，例如 `modified:..yesterday`。以 `modified:last7d` 表示今天及往前六個本地日曆日，排除明天以後的日期。天數可填 1 至 36500。搜尋開始時會取一次當地日期，儲存搜尋則保留相對條件，每次重開重新計算。MCP 的 `host_filtered_search` 使用 `query`，`host_filtered_text_search` 使用 `filter`。

```sh
agenticos --files search-filtered "$HOME" 'kind:file size:>100MB accessed:<last30d sort:size:desc'
agenticos --files search-filtered "$HOME" 'modified:last7d ext:pdf sort:modified:desc'
agenticos --files search-content "$HOME" '交付' --filter 'ext:txt modified:yesterday'
agenticos --files saved-search-add 上月報表 criteria "$HOME" 'modified:lastmonth ext:csv 報表' visible
agenticos --files saved-search-add 近七天文件 criteria "$HOME" 'modified:last7d ext:pdf ext:docx' visible
```

在「條件」分頁可加入 `size:1MiB..10MiB` 及 `modified:2026-12-01..2026-12-08`，依檔案大小和修改日期篩選。範圍包含兩端，可省略其中一端，例如 `size:10MiB..` 或 `modified:..2026-12-08`。單一值表示精確大小或指定的本地日期。大小使用檔案的邏輯長度，可輸入位元組、KB 至 TB、KiB 至 TiB，也可輸入換算為整數位元組的小數，例如 `1.5MiB`。修改日期也可用於資料夾與符號連結本身。可將這些條件與原有的類型、名稱、深度和掛載範圍合併使用並儲存。終端機可用 `agenticos --files search-filtered-json 目錄 'ext:pdf size:1MiB..10MiB modified:2026-12-01..'`，或請 Agent 依檔案大小與修改日期找檔案。[Finder 搜尋條件](https://support.apple.com/en-mt/guide/mac-help/mh15155/27/mac/27) · [Windows 進階查詢範圍](https://learn.microsoft.com/en-us/windows/win32/search/-search-3x-advancedquerysyntax)

Agent 可透過 `cli.host_name_search` 或 `cli.host_text_search` 搜尋指定的本機絕對資料夾。兩個工具都以一般桌面帳號執行並略過隱藏項目。名稱搜尋回傳路徑、類型與查詢狀態，內容搜尋回傳路徑、第一個命中行號與查詢狀態。單次最多回傳 64 個項目，達到時間或結果上限時會標示查詢只完成一部分。CLI 可用 `agenticos --files search-name-json 目錄 名稱片段` 取得相同的名稱查詢格式。

Agent 可搜尋「檔案內容正規表示式」找到 `cli.host_pattern_search`。指定 `path`、`query` 與 `mode`。模式可選 `case-sensitive`、`regex`、`regex-case-sensitive`、`whole-word` 或 `whole-word-case-sensitive`，以桌面帳號權限執行並回傳每個命中檔案的第一個行號。

在搜尋結果點「儲存搜尋」或按 Ctrl+S（Command+S），可用名稱保存目錄、搜尋文字、比對模式及隱藏檔設定。從搜尋表單點「已儲存的搜尋」或按 Ctrl+O（Command+O），可開啟或移除已命名的搜尋。開啟時會依當下的檔案重新搜尋，按 F5 可再查詢一次。每個本機帳號最多儲存 32 組。CLI 使用 `agenticos --files saved-search-list`、`saved-search-run 名稱`、`saved-search-remove 名稱`，也可用 `saved-search-add 名稱 name|content|criteria 目錄 查詢 visible|all` 建立。移除搜尋只會刪除條件。[Finder 智慧型資料夾](https://support.apple.com/en-ie/guide/mac-help/mchlp2804/27/mac/27)

在一般資料夾清單直接鍵入字母或數字，或按 F3、點工具列的「跳至檔名」圖示，即可輸入檔名開頭。欄位支援系統輸入法和貼上。按 Enter 後會依目前排序及隱藏檔設定，在同一資料夾選取第一個符合的檔案或資料夾，必要時跳至對應頁面。比對忽略大小寫，可按 Esc 取消定位。終端機可執行 `agenticos --files prefix-json 目錄 檔名開頭`，取得第一筆命中的路徑、位置與頁首索引，找不到時會輸出 `null`。可加上 `--show-hidden`，也可在子指令前加上 `--sort name:desc` 指定排序。[Windows 檔案總管依鍵入內容選取項目](https://learn.microsoft.com/en-us/answers/questions/4272085/windows-11-folder-sort-by-name-and-go-to-the-first)

### 匯出硬體報告

從系統選單開啟「硬體資訊」，點「匯出全部」或按 F6。系統在背景重新掃描所有分類，並將裝置識別碼、硬體版本、韌體、驅動程式及驅動版本寫為 Markdown。匯出期間可繼續檢視現有清單。完成後點「開啟資料夾」或按 F7，會開啟桌面帳號的 `~/Documents/AgenticOS Reports`。報告以擷取時間與唯一識別碼命名，檔案權限為 `0600`。[macOS 系統資訊](https://support.apple.com/guide/system-information/welcome/mac) · [Windows 系統資訊](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/msinfo32)

終端機可執行 `agenticos-monitor hardware --markdown zh-TW`，把同格式的報告寫到標準輸出。`agenticos-monitor hardware --save-report zh-TW` 會儲存檔案並印出路徑。報告支援 `en`、`zh-TW`、`ja` 和 `ko`。自動化可用 `hardware --json` 讀取結構化資料，Agent 可用 `desktop.list_hardware` 依條件查詢。

### 桌面番茄鐘

桌面番茄鐘 Widget、終端機與本機 MCP 共用同一個專注時段，預設 25 分鐘。隱藏卡片仍會計時，到期時桌面會顯示通知。桌面重新啟動後回到待命。操作前需解鎖桌面。

待命或完成時，點選卡片右下角的時長按鈕，可循環切換 5、15、25、45、60 分鐘。終端機使用 `agenticos --focus-timer set-45` 選擇 45 分鐘，MCP 的 `desktop_control_focus_timer` 也接受 `set-5`、`set-15`、`set-25`、`set-45` 和 `set-60`。選擇後會等待手動開始。進行中及暫停時不可更換時長。重設及下一輪沿用選擇，重新啟動桌面後恢復 25 分鐘。

執行 `agenticos --focus-timer start` 開始。用 `pause` 暫停、`resume` 繼續，或用 `reset` 取消本輪並回到待命。暫停保留毫秒精度。到期後以 `start` 開始新一輪。一般倒數計時器的批次指令不會影響番茄鐘。

執行 `agenticos --focus-timer status --json` 或呼叫本機 MCP `desktop_focus_timer`，可取得狀態 `state`（`idle`、`running`、`paused`、`finished`）、目前階段的總長 `duration_ms` 和剩餘時間 `remaining_ms`。透過 `desktop_control_focus_timer` 的 `action` 傳入上述操作。若連線中斷，先查詢目前狀態，避免重複執行。

#### 四輪專注與休息

預設為單次。點卡片標題列的「單次」切到「四輪」，選好每輪的專注分鐘數，再按播放。前 3 輪各接 5 分鐘短休息，第 4 輪接 15 分鐘長休息。各階段自動銜接，最後停在完成畫面。以每輪 25 分鐘計算，完整循環需 130 分鐘。標題列顯示目前階段和輪次，進度環按目前階段的時間計算。

- 休息時按右下角的「跳過休息」或向右箭頭，就能進到下一輪。如果卡片只有一格高，按標題列的輪次箭頭。跳過最後一次休息會直接完成。
- 在休息時也能暫停。暫停時跳過短休息，下一輪會等你按播放。重設會停止整組循環，保留模式與每輪時長。待命或完成時可切回「單次」。
- 隱藏卡片不會暫停計時。桌面延後更新時從原定交界時間繼續計算，只顯示最近一次通知，並沿用勿擾與螢幕鎖定設定。重新啟動桌面後恢復單次 25 分鐘。

在已解鎖的桌面執行下列命令即可開始四輪循環。只想選模式時，執行第一行即可。

```sh
agenticos --focus-timer cycle
agenticos --focus-timer set-25
agenticos --focus-timer start
agenticos --focus-timer status --json
```

`desktop_control_focus_timer` 的 `action` 接受 `cycle`、`single`、`skip-break` 及原有的開始、暫停、繼續、重設和時長指令。下例在目前的休息階段執行一次跳過。若還在專注中，桌面會拒絕這次操作。

```json
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"desktop_control_focus_timer","arguments":{"action":"skip-break"}}}
```

單次模式仍只回傳原有三個欄位。四輪模式多回傳 `mode`（`cycle`）、`phase`（`focus`、`short_break`、`long_break` 或 `complete`）、`round`（1 至 4）、`rounds`（4）及每輪的 `focus_ms`。完成時 `remaining_ms` 為 0，`duration_ms` 保留末段的 900000 毫秒。以下是第 2 輪短休息暫停時的回覆範例。

```json
{"state":"paused","mode":"cycle","phase":"short_break","round":2,"rounds":4,"focus_ms":1500000,"duration_ms":300000,"remaining_ms":274500}
```

在專案根目錄可直接執行 `cc -std=c11 -O2 tests/focus_cycle_smoke.c -o build/focus-cycle-smoke && build/focus-cycle-smoke`，核對五種時長、每段交界和跨日暫停。

整合測試時單獨將 `linux/shell/desktop-design.c` 以 `-Dhal=controls_test_clock` 編譯，連結 `tests/desktop_controls_smoke.c` 的時鐘與 `tests/window_occlusion_raster.c` 的畫布。在隔離容器中執行 `python3 tests/desktop_controls_smoke.py --cycle-clock` 可逐毫秒推進各階段。正式桌面不接受調整計時時鐘的請求。

### 倒數計時器

「常用時間」預設為 1、3、5、10、15 分鐘，從左到右編號 1 至 5。先調整時、分、秒和選填名稱，再按圖釘、選擇要寫入的格子。按迴轉箭頭後選擇格子，可還原該格的內建時間。選格前可按 Esc 或再按原圖示取消。鍵盤操作使用 Tab 移動焦點、Enter 選取。自訂格以圓點或短線標示。點自訂格會帶入名稱和時長，可繼續調整，按播放才開始倒數。

常用設定獨立存放於 `/etc/agenticos/timer-presets.state`，只有自訂格會寫入。更新時先同步暫存檔再以改名取代舊檔。讀取時檢查版本、每列格號、重複編號、時長及名稱。檔案不完整時使用內建值。既有倒數仍存於 `timers.state`，儲存或還原常用時間不改變任何正在倒數、已暫停或已到期的項目。

[常用時間的命令與 MCP 工具](apps/local-tools/README.md#計時器常用時間)共用已解鎖桌面的計時器通道。啟動時桌面在同一個事件內取得該格設定，使用一般計時器的容量檢查與儲存程序，再回覆新編號。讀取、寫入、還原和啟動可分別授權。若啟動回覆不明，使用 `desktop_timers` 核對，避免重複啟動。

倒數清單上的「全部暫停」、「全部繼續」和「清除已到期」分別作用於進行中、已暫停和已到期的倒數。「重設已暫停的計時器」會將暫停中的項目還原為各自的完整時長，保留暫停狀態。仍在倒數與已到期的項目不受影響。終端機與 MCP 可使用 `reset-paused`。「全部繼續」包含先前個別暫停的項目。終端機可用 `agenticos --timer pause-all --json`，也可改用 `resume-all` 或 `clear-finished`。本機 MCP 的 `desktop_timer_group` 接受相同的 `action`，回傳操作後各狀態筆數。

點狀態列時鐘，或在快速啟動搜尋「計時器」，即可從「日期與時間」同時執行最多八個倒數。用加減按鈕設定 1 秒至 24 小時，可在標題旁輸入計時器名稱，再按「開始計時」。名稱限單行、最多 80 個 UTF-8 位元組。輸入時按 Enter 可直接啟動，使用輸入法時會先確認組字。切換分頁保留草稿，啟動成功或關閉視窗會清空名稱。已建立的名稱會出現在倒數清單、到期通知、`agenticos --timer list --json` 和本機 MCP `desktop_timers` 的 `title` 欄位。每筆可暫停、繼續或移除。點選常用時間後，按 Enter 即可啟動。倒數結束後，點選該列的循環箭頭即可沿用名稱、編號與目前設定的總時長重新開始。用 Home、End、Page Up 或 Page Down 移動選取列，空白鍵依狀態暫停、繼續或重新開始。到期時會顯示通知橫幅，狀態列時鐘會加上提醒點，直到所有已結束的項目都已移除或重新開始。橫幅沿用系統的勿擾與鎖定畫面規則。[macOS 時鐘的計時器](https://support.apple.com/guide/clock-mac/set-timers-apdw3d5aebf9/mac)

需要更多時間時，按倒數列的「+1」，或選取該列後按主鍵盤的 + 鍵或數字鍵盤的 + 鍵。每次會將總時長和剩餘時間一起增加一分鐘。已暫停的計時器仍維持暫停，進行中的倒數繼續計時。到期後重新開始會採用延長後的總時長。倒數已到期或加一分鐘會超過 24 小時時，該列不顯示「+1」。

若要縮短倒數，按該列的「−1」，或選取該列後按主鍵盤或數字鍵盤的減號鍵。剩餘時間必須大於 60 秒。每次會把剩餘時間和總時長一起減一分鐘，保留暫停或執行狀態。複製和重新開始時會使用調整後的總時長。

點一下倒數列的名稱或狀態文字，或選取該列後按 F2，在上方欄位修改名稱。按 Enter 或勾號儲存，按 Esc 取消。留空可清除名稱。改名保留原編號、時長與計時狀態，進行中的倒數會繼續計時。

終端機可用 `agenticos --timer rename 2 '下午茶' --json`。Agent 可呼叫 `desktop_rename_timer` 並傳入 `{"id":"2","title":"下午茶"}`。名稱限單行，最多 80 個 UTF-8 位元組。若回覆未確認，先用 `desktop_timers` 核對。

按倒數列的複製圖示，或在清單選取倒數後按 `D`，即可沿用名稱及完整時長開始另一筆倒數。若曾加時，複本會包含增加的時長。原本的倒數會維持執行、暫停或到期狀態。最多同時保留八筆，達到上限時會提示先移除一筆。

Agent 可呼叫 `desktop_control_timer` 並傳入 `{"id":"2","action":"duplicate"}`。回覆中的 `source_id` 是原編號，`id` 和 `timer` 對應新增的倒數。每次成功都會建立新項目。若回覆未確認，先用 `desktop_timers` 查詢，再決定是否重試。

終端機可用 `agenticos --timer start 300 '泡茶' --json` 新增有名稱的計時器，也可用 `list`、`pause ID`、`resume ID`、`add-minute ID`、`subtract-minute ID`、`reset ID`、`duplicate ID` 或 `cancel ID`。`agenticos --timer restart ID --json` 僅適用於已結束的倒數，重複送出不會重設進行中或已暫停的計時器。Agent 透過 `cli.desktop_timers` 查詢相同清單。設定隨桌面保存在本機。同一次開機以 Linux 開機時計算剩餘時間，跨開機時依已保存的截止時間恢復，暫停的項目保留原剩餘時間。x64 與 ARM64 Linux Smoke 測試涵蓋原生面板、CLI、到期橫幅、服務重啟與模擬跨開機讀取。[Linux CLOCK_BOOTTIME](https://man7.org/linux/man-pages/man3/clock_gettime.3.html)

本機 MCP 可分別開放 `desktop_timers` 查詢、`desktop_start_timer` 建立、`desktop_rename_timer` 改名、`desktop_control_timer` 操作。這四項需要已解鎖的 Linux 桌面。只允許查詢時，請使用 `agenticos --mcp --allow desktop_timers`。

```sh
agenticos --local-tool desktop_start_timer '{"seconds":"300","title":"泡茶"}'
agenticos --local-tool desktop_timers '{}'
```

建立時 `seconds` 為 1 到 86400 的整數字串，無名稱時傳 `"title":""`。控制時提供實際回傳的編號，例如 `{"id":"2","action":"add-minute"}` 會將編號 2 的倒數延長一分鐘。使用 `subtract-minute` 可減一分鐘。`pause` 暫停，`resume` 繼續，`reset` 將任一狀態的倒數恢復為完整時長並暫停，保留名稱與編號。桌面可按「重設並暫停」或選取該列後按 R，重複操作不會開始計時。`restart` 重新開始已到期的倒數，`cancel` 移除指定項目。

建立與控制工具只回傳目標項目。桌面確認後回傳 `state_verified`，取消成功另有 `removed:true`。若回傳 `not_dispatched`，表示要求未送出。若為 `outcome_unknown`，應先用 `desktop_timers` 核對編號、名稱與狀態。內建 Agent 在同一任務收到未確認結果後會攔下相同要求，外部 MCP 用戶端也應避免自動重送。

### 碼表

在「日期與時間」點「碼表」，或按 F6 切換頁籤。碼表可開始、暫停、繼續與歸零。計時中可記錄最多 64 圈，每圈顯示單圈與累計時間，最新一圈置頂。可用滑鼠滾輪、捲軸或 Page Up、Page Down 瀏覽。碼表在關閉視窗、鎖定螢幕及系統休眠時持續計時，重新啟動桌面服務會清除。計時採 Linux 開機時鐘，避免手動校時改變經過時間。[macOS 時鐘的碼表](https://support.apple.com/guide/clock-mac/use-a-stopwatch-apdwf3f9543b/mac)

按 Home 跳到最新一圈，End 跳到最早一圈。記錄分圈後，點右上角的複製圖示或按 Ctrl+C、Command+C，即可將全部已完成的圈次貼到試算表。視窗高度足夠時，主讀數下方另顯示本圈時間。

誤按分圈時，點複製按鈕左側的「撤銷上次分圈」，按 Ctrl+Z 或 Command+Z，或執行 `agenticos --stopwatch undo --json`。每次只移除最新一筆，保留總時間及計時或暫停狀態。下一圈從上一次保留的分圈時間起算。撤銷後統計與後續匯出會更新，已複製的剪貼簿內容維持原樣。

加寬碼表視窗可查看「與前圈差距」。從第二圈開始，以當圈耗時減去前一圈耗時。負值代表變快，正值代表變慢。CLI 文字輸出顯示 `DELTA_MS`，JSON 及 MCP 的每筆分圈包含 `delta_ms`，單位為毫秒。第一圈無比較基準，JSON 回傳 `null`。尚在計時的圈次不列入比較。

使用 `agenticos --stopwatch status --csv > laps.csv` 匯出。剪貼簿以定位字元分欄，CSV 以逗號分欄，兩者都從第一圈開始，依序列出圈次 `lap`、單圈毫秒數 `split_ms` 和累計毫秒數 `total_ms`。尚未記錄分圈時，CSV 只含標題列，介面不會覆蓋剪貼簿。

`agenticos --stopwatch status --json` 回傳狀態、經過毫秒數和依紀錄順序排列的分圈。桌面帳號也可執行 `start`、`pause`、`resume`、`lap`、`undo` 或 `reset`。Agent 可透過 `cli.desktop_stopwatch` 查詢同一份狀態。

本機 MCP 可用 `agenticos --mcp --allow desktop_stopwatch` 只開放查詢。另行開放 `desktop_control_stopwatch` 後，Agent 能在已解鎖的 Linux 桌面以 `{"action":"start"}` 開始計時、用 `lap` 記錄分圈、用 `pause` 暫停、用 `resume` 繼續。用 `{"action":"undo"}` 撤銷上次分圈。沒有分圈時會拒絕撤銷。計時中不能用 `reset` 清空紀錄。成功時 `state_verified` 為真，`stopwatch` 包含操作後的狀態、分圈與統計。遇到 `outcome_unknown` 請先查詢最新圈次與累計時間，以免重複記圈或撤銷。

### 鬧鐘

點狀態列時鐘後選「鬧鐘」，也可在日期與時間視窗按 F7。點加號設定時間與名稱，可選單次、每天、工作日、週末，或逐日調整。未選星期時只響一次。編輯時可預覽下次響鈴日期與時間。已關閉的鬧鐘會保留排程，修改後仍需開啟右側開關。點清單中的鬧鐘可編輯或移除，右側開關可暫停及恢復。鍵盤可用 Tab 選控制項，在清單以方向鍵選鬧鐘、Enter 編輯、空白鍵切換。[macOS 鬧鐘](https://support.apple.com/en-ca/guide/clock-mac/apdwe31bfcbc/mac) · [Windows 鬧鐘與計時器](https://support.microsoft.com/en-us/windows/apps/how-to-use-alarms-and-timers-in-the-clock-app-in-windows)

到點時，時鐘會顯示提示點，音效沿用系統音量，最多播放一分鐘。可從橫幅回到鬧鐘，選「9 分鐘後再次提醒」或「停止鬧鐘提醒」。每週排程會保留下一次響鈴時間。勿擾或鎖定時會隱藏帶名稱的橫幅，鬧鐘仍可發出提示音。

最多可儲存 12 個鬧鐘。時間依排定當下的本機時區計算，夏令時間跳過的時刻會排到下一個符合條件的日期，重複時刻只採用較早的一次。設定和稍後提醒會在重新開機後保留。系統休眠或關機時不會喚醒硬體，已到期的鬧鐘會在桌面恢復後提醒一次。

```sh
agenticos --alarm open
agenticos --alarm add 07:10 weekdays '平日'
agenticos --alarm add 08:30 weekends '週末'
agenticos --alarm add 09:30 mon,wed '例會'
agenticos --alarm list --json
agenticos --alarm disable 1
```

`agenticos --alarm --help` 列出編輯及響鈴控制。Agent 可用唯讀工具 `cli.desktop_alarms` 查閱排程、響鈴和稍後提醒狀態。終端機及工具沿用已解鎖的桌面帳號通道。

Agent 可透過本機 MCP 分別取得下列操作權限。只開放 `desktop_alarms` 時，Agent 只能查詢。

| 工具 | 參數與效果 |
| --- | --- |
| `desktop_add_alarm` | 傳入 `time`、`repeat`、`title`，建立已啟用的鬧鐘並取得編號。 |
| `desktop_edit_alarm` | 加上 `id`，完整替換時間、重複規則和名稱。保留原有啟用狀態，清除響鈴和稍後提醒。 |
| `desktop_control_alarm` | 傳入 `id` 和 `action`。用 `enable`、`disable` 或 `remove` 啟用、停用或刪除。響鈴時可用 `snooze` 延後 9 分鐘，或用 `dismiss` 停止本次響鈴。 |

所有參數均為字串。時間使用桌面當地的 24 小時制 `HH:MM`。重複規則可填 `once`、`daily`、`weekdays`、`weekends` 或 `mon,wed` 等星期組合。名稱限單行、最多 80 個 UTF-8 位元組，無名稱時傳空字串。

工具核對桌面回覆後才會回傳 `state_verified`，只列出操作目標。若收到 `outcome_unknown`，先用 `desktop_alarms` 核對排程與響鈴狀態，避免重複建立。

### 世界時鐘

點狀態列時鐘後選「世界時鐘」，也可在日期與時間視窗按 F12。每張卡片顯示城市、當地日期、24 小時制時間及 UTC 偏移，畫面開啟期間每分鐘更新。與本機日期不同時，城市名稱旁會標示昨天、明天、前天或後天。時差以本機為基準，正號表示比本機快，負號表示比本機慢。窄視窗會將 UTC 偏移移到時間下方，保留分鐘精度。點加號可按城市名稱或 IANA 時區搜尋，選取結果即可加入。每個桌面帳號可保留最多 12 個城市，初次使用會顯示 UTC、台北、倫敦和紐約。

搜尋結果會隨輸入更新。Tab 可在控制項間移動，方向鍵及 Page Up／Page Down 可瀏覽，Enter 可確認搜尋或加入所選城市，Delete 可從常用清單移除目前畫面內反白的城市。常見城市支援繁體中文、英文、日文和韓文名稱。日期、UTC 偏移與夏令時間依本機的 IANA 時區資料計算，系統缺少時區資料時使用內建資料庫。[IANA 時區資料庫](https://www.iana.org/time-zones)

點比較列中央或按 F2，輸入本機日期與時間，例如 `2028-02-29 09:17`，再按 Enter 或「完成」。年份範圍為 1971 至 9999。無效日期和夏令時間跳過的時間會留在欄內供修正。遇到重複時刻時，可點「較早」或「較晚」，鍵盤分別用 Enter 或 Shift＋Enter。編輯時按 Esc 可取消並保留上次比較結果。

若要從其他城市的當地時間換算，可用 `agenticos --world-clock convert 2026-11-01T01:30 紐約 台北 東京 --json` 或 MCP 的 `convert_world_time`。這兩個入口會列出重複時刻的所有結果，詳見[本機工具](apps/local-tools/README.md#跨時區換算)。

安排跨時區會議時，點「−30」或「+30」或按左右方向鍵，每次調整 30 分鐘。按住 Shift 再按左右鍵，每次移動 24 小時。換算以同一個絕對時刻為準，跨越夏令時間時，當地鐘面時間可能跳過或重複一小時。比較期間清單為唯讀，桌面小工具仍使用即時資料。按 Esc 或點「現在」返回即時清單。

用 `agenticos --world-clock list --at 2026-12-31T23:30:00+08:00 --json` 換算所有常用城市的時間。Agent 可呼叫 `cli.compare_world_clocks`，參數 `at` 為含時區偏移或 Z 的 RFC3339 時戳。

終端機可用 `agenticos --world-clock open` 開啟頁籤，或用 `--world-clock search 臺北 --json` 搜尋。`now Asia/Taipei --json` 查詢當地時間，可加 `--at` 以 RFC3339 時戳指定查詢時刻。`list`、`add` 和 `remove` 共用同一份常用清單。Agent 可透過 `cli.world_time` 查時間、`cli.find_world_time_zones` 查時區，並用 `cli.desktop_world_clocks` 讀取常用清單。

### 終端機常用命令

「終端機」啟動 Linux `/bin/sh`。日常診斷使用 `ps`、`top`、`free -h`、`df -h`、`lsblk`、`ip addr`、`ss -lnt`、`lspci`、`lsusb` 等原生工具。需要分頁、結構化資料或 Agent 專用量測時，可另用 `agenticos-monitor --help`。網路與診斷套件把上游執行檔安裝到一般帳號可進入的系統目錄，以原程式接收參數並回傳結果。[BusyBox 指令手冊](https://busybox.net/BusyBox.html)

點分頁列的加號或按 Ctrl+Shift+T，可開啟新的 Shell，最多八個分頁。Ctrl+Page Up／Page Down 可切換分頁，Ctrl+Shift+W 關閉目前分頁。Command+T／W 也可新增或關閉分頁。各分頁從一般帳號的家目錄啟動，分別保留 Shell、輸出紀錄和選取範圍。背景分頁仍可執行，收到新輸出時會顯示圓點。關閉分頁會結束其中所有 Shell，關閉終端機視窗會結束其中所有分頁。

對分頁按右鍵選「重新命名分頁」，或在目前分頁按 Ctrl+Shift+R，可編輯單行名稱。按 Enter 或確認圖示套用，清空名稱可回到原來的編號，按 Esc 取消。名稱可使用系統輸入法，最多 96 個 UTF-8 位元組，在分頁開啟期間有效。[Windows Terminal 分頁重新命名](https://learn.microsoft.com/en-us/windows/terminal/customize-settings/actions#rename-tab)

從已解鎖桌面的使用者帳號執行 `agenticos --terminal-tabs --json`，可查詢分頁編號、自訂名稱、目前分頁與窗格，以及該分頁的 Shell 是否都已結束。Agent 可用唯讀工具 `cli.terminal_tabs` 查詢同樣的資料。

在終端機按 Ctrl+Tab 可前往下一個分頁，Ctrl+Shift+Tab 回到上一個分頁，首尾循環。Ctrl+Shift+9 直接選取最右側分頁。單按 Tab 或 Shift+Tab 仍傳給目前的程式。

在終端機按 Ctrl+Shift+1 至 Ctrl+Shift+8，可按畫面順序選取分頁，保留該頁上次使用的窗格。編號超出目前頁數時維持原選取。

若要依目前排列切換，使用 `agenticos --terminal-tabs focus next keep` 或本機 MCP 工具 `terminal_focus_tab`。分頁參數 `tab_id` 可填 `first`、`last`、`previous`、`next`。桌面收到請求時依當下排列決定目標。`pane` 填 `keep` 保留該分頁最後使用的窗格，或填 `1`、`2` 指定窗格。指定窗格不存在時不切換。若回覆不明，先查詢目前分頁，避免重送後多移動一頁。

指定固定分頁的自動化操作請先用 `agenticos --terminal-tabs --json` 或本機工具 `terminal_tabs` 查詢固定編號。執行 `agenticos --terminal-tabs focus 7 2` 選取編號 7 的第二個窗格。最後一個參數可填 `keep` 保留原窗格，`1` 選左側或上方，`2` 選右側或下方。加上 `--json` 取得回執。MCP 工具 `terminal_focus_tab` 使用字串參數 `tab_id` 和 `pane`。此操作保留排序和窗格放大狀態，不會將背景視窗帶到前景。桌面鎖定、正在重新命名或目標不存在時不切換。回執遺失時，先查詢 `active` 與 `active_pane`。

在終端機分頁上按右鍵，選「分頁向左移」或「分頁向右移」可移動一格。到達邊界時，該方向的選項會停用。也可按 Ctrl+Shift+PageUp 或 Ctrl+Shift+PageDown 移動目前分頁。Ctrl+PageUp 與 Ctrl+PageDown 仍可循環切換分頁。從已解鎖桌面執行 `agenticos --terminal-tabs move-left 3` 或 `agenticos --terminal-tabs move-right 3` 可移動編號為 3 的分頁。請使用 `--terminal-tabs --json` 回傳的 `id`，分頁位置改變後編號保持不變。移動背景分頁不會切換輸入焦點，分割窗格與執行中的 Shell 會一起保留。分頁不存在、已在邊界或正在重新命名時，命令會回報失敗。

若要直接指定順序，執行 `agenticos --terminal-tabs move-to 7 2` 可把編號 7 的分頁放到左起第 2 位。桌面一次完成排列，其他分頁維持相對順序。目標已在指定位置時不會再移動，位置超過現有分頁數時保留原排列。

加上 `--json` 後，命令成功輸出回覆就會以狀態碼 0 結束。呼叫端須核對 `tab_id`、`position` 和 `outcome`。只有 `acknowledged` 表示桌面已確認。若收到 `tab_not_found`、`position_out_of_range` 或 `rejected`，可在修正條件後重試。`not_dispatched` 表示未送出，`outcome_unknown` 則須先查詢目前順序。

Agent 可先用 `cli.terminal_tabs` 取得依畫面順序排列的分頁，再呼叫 `cli.terminal_place_tab`，例如 `{"tab_id":"7","position":"2"}`。若回覆中斷，同一輪或尚未完成的回覆中不會重送結果未確認的相同要求。應再次查詢 `cli.terminal_tabs`，核對該位置的分頁編號。此操作不會把文字送入 Shell。

在終端機點分頁列的復原圖示，或按 Ctrl+Alt+T／Command+Shift+T，可重新開啟上次關閉的 Shell 分頁。名稱、窗格排列、比例、焦點、字級與可取得的工作資料夾會恢復。每個窗格會啟動新的 Shell。原先的程序和輸出隨分頁關閉，工作資料夾已移除時會從個人資料夾啟動。最近八筆配置保留在記憶體，關閉整個終端機視窗時清除。

從已解鎖的桌面帳號執行 `agenticos --terminal-tabs reopen` 也能重新開啟分頁。以 `--status-json` 取得目前分頁及最近關閉的筆數。Agent 可用 `cli.terminal_reopen_status` 唯讀查詢筆數和是否還有空間重新開啟。

在終端機按右鍵選「儲存終端機配置」，可保存一份配置，包括各分頁名稱、分割方向與比例、焦點、字級和可取得的本機工作資料夾。「開啟終端機配置」會在同一視窗新增分頁並啟動新的 Shell。最多八個分頁，空間不足時整份配置都不會開啟。原路徑無法進入時，該窗格會提示並從個人資料夾啟動。儲存資料只有配置，範圍限於桌面帳號，可在重新啟動後使用。終端機也可執行 `agenticos --terminal-layout save`、`open` 或 `show --json`。Agent 可用 `cli.terminal_layout` 查閱已儲存的分頁和窗格配置。[Windows Terminal 的配置還原](https://learn.microsoft.com/en-us/windows/terminal/customize-settings/startup) · [macOS 終端機視窗群組](https://support.apple.com/guide/terminal/use-window-groups-trml15652/mac)

在分頁列右側可將目前分頁左右或上下分割，也可按 Alt+Shift+加號或 Alt+Shift+減號。每個分頁最多兩個窗格，各有獨立的 Shell、PTY、捲動歷史和搜尋。新增窗格時會沿用可取得的本機工作資料夾。點窗格或用 Alt 加方向鍵可切換焦點，鍵盤輸入、剪貼簿、搜尋及工作資料夾查詢都會跟著切換。移動分隔線會調整兩個 PTY 的欄列數，切換分割方向會保留正在執行的 Shell。視窗過小時先顯示目前窗格，可用分頁列右側的切換圖示查看另一個。點分割工具區的關閉圖示或按 Alt+Shift+W 可關閉目前窗格。[Windows Terminal 窗格操作](https://learn.microsoft.com/en-us/windows/terminal/panes)

分割工具列的「⋯」可放大目前窗格、還原分割、交換窗格位置，或把目前窗格移到新分頁。Alt+Shift+Z 可切換放大與還原。放大期間可切換到另一個窗格，兩個 Shell 都會繼續執行。從解鎖的桌面帳號可用 `agenticos --terminal-panes zoom`、`restore`、`swap` 或 `move new` 執行同樣的操作。若要移到已有一個窗格的分頁，用 `--terminal-tabs --json` 取得其 `id`，再執行 `agenticos --terminal-panes move 分頁識別碼`。交換與移動沿用原有的 Shell、PTY、歷程及工作資料夾。放大狀態只適用目前的工作階段。[Windows Terminal 窗格操作](https://learn.microsoft.com/en-us/windows/terminal/panes)

按 Ctrl 或 Command 搭配加號、減號或 0，可放大、縮小或還原目前窗格的文字。按 Ctrl 捲動可調整指標下方窗格，也可點上方工具列的百分比或在輸出區右鍵開啟「文字大小」。新分頁或分割窗格會沿用建立當下的字級，之後可各自調整。縮放會通知目前 Shell 新的欄列數。捲動歷程會保留目前閱讀位置，既有輸出依原來的終端機行保留。[Windows Terminal 字級快捷鍵](https://learn.microsoft.com/en-us/windows/terminal/customize-settings/actions#adjust-font-size) · [macOS 終端機快速鍵](https://support.apple.com/guide/terminal/trmlshtcts/mac)

終端機使用 `TERM=xterm-256color` 與 `COLORTERM=truecolor`，可顯示 256 色、RGB 前景與背景、粗體、底線及反相。Vim 等程式可使用獨立的全螢幕畫面。結束後會回到原本的 Shell 畫面與捲動紀錄。[XTerm 控制序列](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html)

前景終端機在同一個螢幕畫格內合併 PTY 輸出。一般字元或 ANSI 樣式更新只重畫受影響的列、字形可能伸出的範圍，以及游標的舊位置和新位置。變動範圍交給既有的 Vulkan 或軟體合成器。捲動內容、切換替代畫面或改變捲動標記時，會重畫受影響的窗格。搜尋、可見捲軸、工具列狀態變更，以及有其他視窗覆蓋時，會重畫完整桌面。

在 960 × 600 的 Linux 6.18.66 虛擬桌面交錯量測七輪，每輪 120 次單列文字替換。每次交給變更偵測的邏輯畫布範圍由 354,144 降至 38,192 像素。CPU 繪製時間中位數在 ARM64 由 2.622 降至 0.421 毫秒，x64 由 3.462 降至 0.513 毫秒。PTY 讀取、Vulkan 合成與面板刷新另計。Apple M4 Pro 重播兩種架構取得的畫格，在兩種縮放倍率與四種方向下，Vulkan 局部與全幅合成共 16 組逐像素一致。

在 960 × 600 的 Linux 6.18.66 虛擬桌面交錯量測七輪，每輪 80 幀。桌面 CPU 重繪時間中位數在 ARM64 由 0.527 降至 0.109 毫秒，x64 由 7.674 降至 1.254 毫秒。PTY 讀取、GPU 合成與面板刷新另計。Apple M4 Pro 重播終端機畫面，在四種旋轉與三種色彩格式下，局部與全幅 Vulkan 合成逐像素一致。

在終端機分頁或輸出區按右鍵，可選「開啟工作資料夾」或「在此資料夾新增分頁」。兩項操作也可用上方工具列的圖示或 Ctrl+Shift+O、Ctrl+Shift+D。新增分頁會啟動獨立的 Shell，位置取自原分頁的本機 Shell。即使在該 Shell 中連線到 SSH，工作資料夾仍以本機為準。一般加號與 Ctrl+Shift+T 從個人資料夾開始。若工作資料夾已移除，終端機會顯示原因。[Windows Terminal 的同目錄分頁](https://learn.microsoft.com/windows/terminal/tutorials/new-tab-same-directory)

在 Shell 內可用標準的 `pwd` 查本身路徑，或用 `xdg-open .` 在檔案管理器開啟它。從桌面帳號執行 `agenticos --terminal-directory --json`，可讀取目前選取的終端機分頁位置。Agent 使用 `cli.terminal_directory` 取得相同資料。工作資料夾以核心回報的本機目錄為準，檔名不是 UTF-8 時，JSON 額外提供原始路徑的十六進位編碼。工作階段需要已解鎖且有執行中的本機 Shell。

拖曳選取終端機輸出後，按 Ctrl+C 或右鍵選「複製」可送到系統剪貼簿。沒有選取文字時，Ctrl+C 會中斷前景程序。按 Ctrl+V 或右鍵選「貼上」時，已啟用括號貼上模式的程式會收到保留換行與 Tab 的內容，並可將它當成同一次貼上處理。一般 Shell 會依其行編輯設定，讓使用者按 Enter 後送出命令。未啟用括號貼上的程式只會收到首行。Ctrl+Shift+C、Ctrl+Shift+V、Shift+Insert 與 Command 剪貼簿捷徑也可使用。用滾輪或 Shift+PageUp、Shift+PageDown 可翻看先前輸出。Shell 結束後仍可複製輸出，點視窗底部的提示可重開工作階段。[XTerm 括號貼上規格](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html#h4-Bracketed-Paste-Mode)

內容超過一個畫面時，可在終端機右側點按捲軸軌道或拖曳滑塊，跳到該分頁保留的較早輸出。捲動或將游標移到右側時會顯示滑塊，停止操作後會自動隱藏。查看較早輸出時，背景新增內容仍會保留目前閱讀位置，直到該段輸出被歷程循環覆蓋。

終端機可用右鍵選單的「輸出標記」，或按 Ctrl+Shift+M／Command+Shift+M，切換選取文字首行的手動標記。未選取時，回看歷程會標記可視區的第一行，正在看即時輸出則標記游標所在行。點捲軸旁的短線可直接跳到標記，按 Ctrl／Command+Shift+↑ 或 ↓ 可前往上一個或下一個標記。每個窗格各自保留標記，可從同一選單清除。內容被清除或被歷程覆蓋時，相應標記也會移除。重開 Shell 會清除該窗格的輸出歷程與標記。

內建 BusyBox Shell 會自動標記每次 `$` 提示符號出現的位置。用 Ctrl／Command+Shift+↑ 可從正在輸入的提示符號跳到上一個，或點捲軸旁的標記定位。其他 Shell 或程式也可送出 `OSC 133;A`，例如執行 `printf '\033]133;A\007'`。全螢幕程式切換至獨立畫面時，原有標記會隨主畫面保留。[Windows Terminal 的標記與 Shell 整合](https://learn.microsoft.com/en-us/windows/terminal/tutorials/shell-integration)

點終端機上方工具列的放大鏡，或按 Ctrl+Shift+F、Command+F，可依目前欄寬搜尋該分頁保留的輸出。開啟搜尋列時會自動填入已選取的單行文字，不改變剪貼簿。跨自動折行的文字仍算單行，若選取多行或超過 2048 位元組，則保留原查詢。搜尋會標示命中，並在欄位旁顯示目前位置和總數。Enter 或 F3 跳到較早的命中，Shift+Enter 或 Shift+F3 跳到較新的命中，也可點上下箭頭。點 Aa 可切換是否區分大小寫。點 `|ab|` 或按 Ctrl+B、Command+B 可切換全字比對。字母、數字和底線視為字的一部分，例如搜尋 `warn` 時會找到 `[WARN]`，但略過 `warning`、`warn2` 和 `pre_warn`。連續漢字視為同一段文字。按 Esc 可關閉搜尋列。搜尋欄可用系統輸入法及剪貼簿輸入單行文字。全螢幕程式使用獨立畫面時，搜尋範圍為該畫面。[Windows 終端機搜尋](https://learn.microsoft.com/windows/terminal/search)

在終端機上方工具列點匯出圖示、按 Ctrl+Shift+S 或 Command+S，可將目前分頁保留的文字匯出為 UTF-8 檔案。右鍵選「匯出選取文字」或按 Shift+Command+S 可只儲存選取範圍。開啟儲存對話框時會擷取當下文字，接合自動折行並省略顏色及不可見控制字元。全螢幕程式開啟時匯出該畫面。完成的檔案屬於桌面帳號，同名檔案會保留。Shell 已結束時仍可匯出。只需紀錄某個指令時，可在 Shell 使用 `指令 2>&1 | tee 輸出.txt`。[macOS 終端機快速鍵](https://support.apple.com/guide/terminal/trmlshtcts/mac) · [Windows 終端機匯出](https://learn.microsoft.com/windows/terminal/customize-settings/actions#buffer-exporting)

在終端機輸出區按右鍵，「清除輸出」可清除畫面、清除捲動歷程，或兩者一起清除。Ctrl+Shift+K 清除捲動歷程並保留目前畫面。操作作用於選取的窗格，Shell 與前景程式繼續執行。全螢幕程式使用獨立畫面時，清除畫面只作用於該畫面。Shell 內可用 `printf '\033[3J'` 清除捲動歷程，或用 `printf '\033[2J\033[H'` 清除畫面並將游標移回左上角。[Windows Terminal 清除緩衝區](https://learn.microsoft.com/en-us/windows/terminal/customize-settings/actions#clear-buffer) · [XTerm 控制序列](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html)

### 活動監視器

「活動監視器 → 開機診斷」顯示系統運作時間、核心清醒與休眠時間，並比較本次 Linux 開機中最早量測和目前的桌面啟動。圖表從各自的桌面程序啟動起算，使用同一時間尺度。藍色表示到桌面首幀的時間，紫色表示首幀之後等待 Vulkan 的時間。詳細讀值包含核心啟動至桌面首幀、開機動畫及首幀合成器。重啟桌面程序時，系統以硬連結保留先前的快照，新的 Linux 開機會重新開始量測。

頁面開啟時每五秒更新。終端機可執行 `agenticos-monitor boot-status --json`，Agent 可查詢 `cli.boot_status`。現有的 `desktop` 是最近的桌面量測，`initial_desktop` 提供本次核心開機最早可用的量測。時間欄位以毫秒計算。尚未量測到的里程碑會以 `null` 表示，首次桌面畫格就使用 Vulkan 時，首幀至 Vulkan 的間隔為零。[Linux clock_gettime 手冊](https://www.man7.org/linux/man-pages/man2/clock_gettime.2.html)

點「這台裝置」CPU 卡片右上角的圖示，或選左欄「邏輯 CPU」，可在標題下查看同一取樣區間的整機忙碌率，並比較各核心的使用率條。點卡片或用方向鍵選取後按 Enter，可查看上線狀態、忙碌、閒置、I/O 等待和宿主占用比例。CPUFreq 有讀值時，詳情會分開顯示共用政策、調頻策略、驅動回報時脈、實測時脈及上下限。使用率約每秒更新，調頻政策約每五秒重讀，核心上線或離線時也會重查。視窗縮小、完全遮蔽、鎖定或熄屏時暫停。GUI 與 `agenticos-monitor cpu-activity --sample --json`、Agent 的 `cli.cpu_activity` 共用計數和換算方式。桌面可顯示最多 2,048 個邏輯 CPU，CLI 可依 `next_cursor` 續讀。[Linux CPU 核心計數](https://docs.kernel.org/filesystems/proc.html#miscellaneous-kernel-statistics-in-proc-stat) · [Linux CPUFreq 政策](https://docs.kernel.org/admin-guide/pm/cpufreq.html#policy-interface-in-sysfs)

左欄「記憶體」每秒取樣，顯示已用與可用 RAM、檔案快取、共享記憶體、核心快取及交換空間。壓力圖使用 Linux PSI 的 10 秒平均值。「部分停等」是至少一項工作因記憶體停等的時間占比，「全體停等」是所有活躍工作同時停等的時間占比。兩張壓力圖共用縱軸。核心缺少 PSI 時顯示「—」。缺少 `MemAvailable` 的舊核心會將可用容量標為估計，沿用系統總覽的算法。縮小或關閉視窗時會暫停取樣。[macOS 活動監視器](https://support.apple.com/guide/activity-monitor/view-memory-usage-actmntr1004/mac) · [Linux /proc](https://docs.kernel.org/filesystems/proc.html) · [Linux PSI](https://docs.kernel.org/accounting/psi.html)

活動監視器並列活動頁面（`active_bytes`）與非活動頁面（`inactive_bytes`）。Linux 另列匿名頁（`active_anonymous_bytes`、`inactive_anonymous_bytes`）及檔案頁（`active_file_bytes`、`inactive_file_bytes`）。Apple App 使用主機的 Mach 頁面統計，未提供的細分欄位為 `null`。頁面活動狀態與快取等分類有重疊，不能累加估算總用量。要判斷還有多少記憶體可用，請看 `available_bytes`。

Linux 記憶體明細可向下捲動查看核心堆疊、頁表、鎖定記憶體、待寫回、寫回中及交換快取。對應 JSON 欄位依序為 `kernel_stack_bytes`、`page_tables_bytes`、`locked_bytes`、`dirty_bytes`、`writeback_bytes`、`swap_cached_bytes`。這些數值直接取自 `/proc/meminfo`，不另計入已用總量。核心未提供的數值在桌面顯示「—」，JSON 回傳 `null`，實際為零時保留 0。

在「記憶體」明細底部可查看 Linux 的大頁面用量。匿名、檔案快取、共享大頁面和 HugeTLB 集區分別讀取 [Linux 核心記憶體統計](https://docs.kernel.org/filesystems/proc.html) 的 `AnonHugePages`、`FileHugePages`、`ShmemHugePages` 和 `Hugetlb`。這些分類與其他記憶體統計有重疊，請勿再加到已用總量。若末列兩側都缺少讀數，桌面會省略該列。Apple 主機沿用原有明細。

CLI 與 MCP 的 `memory_status` 回傳 `anon_huge_bytes`、`file_huge_bytes`、`shared_huge_bytes`、`hugetlb_bytes`。核心沒有回報時為 `null`。背景計畫可用 `/hugetlb_bytes` 核對集區容量，這個值包含集區內尚未使用的空間。

終端機可用 `agenticos-monitor memory-status [--json]` 查詢。JSON 容量以位元組表示，並列出可取得的 10／60／300 秒壓力平均與累計停等微秒。Agent 和背景計畫可用 `cli.memory_status` 取得相同欄位，例如用 `/available_bytes` 驗收可用容量。通用 Linux 終端機也可使用 `free -h` 查容量，或使用既有的 `agenticos-monitor swap-status --json` 逐一查看交換裝置。

活動監視器的「記憶體」頁可點右上角交換空間圖示，或按 F6，查看已用與總交換空間、每秒換入和換出量及開機後的累計頁數。開啟任一裝置的詳情可查看該次快照的優先序和容量。zram 裝置另顯示演算法、原始資料量、壓縮資料量與實際配置的 RAM，並用原始資料量除以配置的 RAM 計算比率。即時速率在第二次取樣後可用，取樣使用系統分頁計數。頁面隱藏或離開時會停止取樣。

標準安裝精靈在未指定 PSI 參數時會加入 `psi=1`。Linux 6.18.66 在 x64 與 ARM64 的 QEMU 開機驗證皆回報兩類 PSI；Local_NVidia 目前的開機參數未啟用 PSI，實機仍能讀取記憶體與交換容量，壓力欄位為空值。[Linux PSI](https://docs.kernel.org/accounting/psi.html)

左欄「這台裝置」下方依序提供「程序列表」、「磁碟狀態」與「網路狀態」。這三頁平時每兩秒更新一次，縮小視窗會暫停取樣。速率依連續兩筆讀值的實際間隔計算，首筆以破折號表示。

資料來源與資料清單各自捲動。右側可用滑鼠滾輪、捲軸、Page Up／Page Down 或 Home／End 瀏覽，詳細頁可按 Esc 返回原清單。

- 程序列表顯示目前可見的 PID，可點 PID、名稱、CPU、記憶體或狀態欄名排序。記憶體欄顯示該程序的常駐記憶體。點選一列可查看父程序、執行狀態、執行緒數、虛擬記憶體、累計 CPU 時間和 nice 值。 在約 360 個可讀程序的 P10 上，每次刷新耗用的 CPU 時間中位數由 13.90 降到 12.66 毫秒。
- 首次讀取會隨資料抵達顯示程序，後續取樣則在整批收齊後更新清單。排序、搜尋結果和程序階層仍有效時，只更新各列數值。程序數從大量尖峰回落時，桌面會縮減存放前後兩份快照的緩衝區。
  以 360 筆合成程序、MEM 排序與篩選中的程序樹測試，P10 ARM64 的快照更新 CPU 時間中位數由 1.121 降至 0.048 毫秒，Local_NVidia x64 由 77.6 降至 2.6 微秒。4,096 筆反覆換排名時，兩台的耗時差在 2% 以內。測量從快照提交到列表索引就緒，`/proc` 資料讀取與畫面繪製另計。程序從 4,096 筆降至 64 筆後，兩份快照的配置容量由 1,152 降至 27 KiB。
- 磁碟狀態按掛載位置列出檔案系統。卡片顯示已使用容量與總容量，詳細內容包含裝置、存取模式、可用空間，以及核心提供的區塊裝置讀寫速率。掛載點為目錄時，可點「開啟掛載位置」在檔案管理員新增分頁，或點「用量排行」在新分頁開始掃描。也可用 Tab、← 或 → 選擇動作，再按 Enter。終端機可用 `agenticos-monitor mount-path MOUNT_ID` 查詢目前的掛載路徑，輸出會跳脫控制字元。開啟時會比對掛載表與目錄描述元的掛載 ID，找不到原項目時會提示使用者。[Linux procfs 掛載資訊](https://docs.kernel.org/filesystems/proc.html)
- 網路狀態包含實體、虛擬與回送介面。卡片顯示接收及傳送速率，詳細內容可查看鏈路狀態、IPv4、IPv6、MAC、累計流量及錯誤數。Linux 通知介面或位址變更後，監視器可提前取樣。兩次取樣至少間隔 200 毫秒，連續通知可併入同一份快照。桌面在監視器送達資料後喚醒。系統無法訂閱通知時，每兩秒重讀網路資料。[Linux 介面通知](https://docs.kernel.org/netlink/specs/rt-link.html) · [Linux 位址通知](https://docs.kernel.org/netlink/specs/rt-addr.html)

在「網路狀態」點「網路連線」圖示或按 F6，可查詢目前網路命名空間的 TCP／UDP 端點。可依 TCP、UDP、監聽或綁定篩選，並以方向鍵和 Enter 開啟端點詳情。按 F5 更新快照。詳情列出接收和傳送佇列、通訊端 UID 和 inode，可用複製圖示或 Ctrl+C 複製兩端位址。程序欄顯示一筆目前帳號可辨識的持有者。可點「查看程序通訊端」圖示或按 Enter，開啟該程序的通訊端清單。系統以 PID 和啟動時間核對程序，若程序已結束或 PID 已被重用，會提示重新選取。監聽或綁定篩選包含 TCP LISTEN 和未設定對端的 UDP 端點。資料只讀取 Linux 本機核心。[Windows TCPView](https://learn.microsoft.com/sysinternals/downloads/tcpview) · [Linux 通訊端資料](https://man7.org/linux/man-pages/man5/proc_pid_net.5.html)

終端機可執行 `agenticos-monitor connections all --json`，Agent 可用 `cli.network_connections` 並傳入 `filter` 和 `cursor=0`。同一篩選可依 `next_cursor` 續讀，每頁重新取樣。JSON 會指出無法讀取或讀取受限的核心資料，並回報每個端點能辨識的程序數和最多四筆程序。桌面快照每次最多顯示 512 筆。標準 Linux 終端機也可使用 `ss -atunp`。[Linux ss 手冊](https://man7.org/linux/man-pages/man8/ss.8.html)

在「網路狀態」點「鄰居快取」圖示或按 F7，可查看 Linux 已記錄的 IPv4 ARP 與 IPv6 鄰居。可依位址版本篩選。列表逐筆顯示 IP、介面、鏈路層位址和可達狀態。選一筆後可用複製圖示或 Ctrl+C 複製四個欄位，按 F5 重讀。桌面每頁顯示最多 256 筆，頁尾列出檔案範圍與總數。使用左右方向鍵或右下角箭頭翻頁，按 Enter 查看選取檔案的差異，按 Esc 回到原頁與選取位置。終端機可用 `agenticos-monitor neighbors [all|ipv4|ipv6] --json` 讀取結構化資料，或使用標準 `ip neigh show`。Agent 沿用 `cli.ip_neigh`。查詢讀取本機既有的快取，適合核對閘道或介面上的鄰居紀錄。[Windows Get-NetNeighbor](https://learn.microsoft.com/en-us/powershell/module/nettcpip/get-netneighbor) · [Linux RTM_GETNEIGH](https://kernel.org/doc/html/latest/netlink/specs/rt-neigh.html)

掛載點詳情也會列出全部剩餘空間、一般帳號不可用的空間，以及 inode 的總數、已用和可用數量。一般帳號不可用的空間是全部剩餘量與一般帳號可用量的差額。清單的容量條與詳情圓環以藍色表示已用量，橘色表示一般帳號不可用的剩餘量。詳情雙欄捲動時，較短的一欄會停在末列。可用容量或可用 inode 為零時以警示色顯示，核心未提供計量時顯示「—」。讀值沿用磁碟頁的同一次取樣，終端機的 `agenticos-monitor filesystem-capacity 路徑 --json` 與 Agent 的 `cli.filesystem_capacity_for_path` 共用計算。[Linux statvfs 欄位](https://man7.org/linux/man-pages/man3/statvfs.3.html)

掛載點詳情分開顯示生效的存取模式、掛載點模式與底層檔案系統模式。任一層為唯讀時，生效模式就是唯讀。掛載傳播狀態會顯示是否與其他掛載共享變更、接收上游變更或禁止繫結掛載。桌面與 `agenticos-monitor mount-policy 絕對路徑 --json`、Agent 的 `cli.mount_policy` 共用掛載資訊解析。資料沿用磁碟頁的同一份快照。[Linux 掛載資訊](https://man7.org/linux/man-pages/man5/proc_pid_mountinfo.5.html)

區塊裝置的掛載點詳情可查看磁碟忙碌時間比例、平均讀取與寫入延遲、平均佇列深度、處理中的請求數、讀寫合計 IOPS 和平均每次讀寫量。每個方向分別以區間內的傳輸位元組除以已完成的請求數，桌面顯示 KiB，CLI 與 Agent 的 `avg_read_bytes`、`avg_write_bytes` 以位元組表示。該方向無完成請求時桌面顯示破折號，JSON 回傳 `null`。資料沿用磁碟頁的取樣，並與 `agenticos-monitor disk-latency 裝置 --json` 和 Agent 的 `cli.disk_latency` 共用計算。區間內沒有完成某一類讀寫、計數重設或核心缺少計時欄位時，受影響的區間欄位會顯示破折號。只提供四欄統計的舊分割區仍可顯示讀寫合計 IOPS。[Linux 磁碟 I/O 統計](https://docs.kernel.org/admin-guide/iostats.html)

在「磁碟狀態」點「程序磁碟讀寫排行」圖示，或按 F7，可在背景取樣一秒。依已核對身分的程序顯示最多十筆讀取、寫入和合計速率，以及可比較、未獲權限和無法讀取的程序數。預設按合計速率排名。點「讀取」、「寫入」、「合計」欄頭或按左右方向鍵，會重新取樣並從全部可比較的程序選出該指標前十名。此時「有讀寫」只計入該指標非零的程序。按 F5 可重新取樣。點一列或用上下方向鍵選取後按 Enter，會在核對 PID 和啟動時間後開啟該程序的「I/O 與缺頁」。桌面與 `agenticos-monitor top-io --json`、Agent 的 `cli.top_io_processes` 共用取樣及排序。[Linux 程序 I/O 欄位](https://docs.kernel.org/filesystems/proc.html#proc-pid-io-display-the-io-accounting-fields)

在「磁碟狀態」點「磁碟健康」或按 F6，可查看 NVMe 控制器和 eMMC 裝置。結果在背景逐台讀取，送達後顯示於清單。點卡片或按 ↑／↓ 選取裝置，再按 Enter 查看詳情。NVMe 詳情包含 SMART 溫度、預估耗用壽命、可用備援區、警告位元、媒體錯誤及通電統計。eMMC 詳情包含兩組磨耗區間及備援區狀態。核心缺少讀值時會顯示未知。按 F5 或點重新整理圖示可重取資料，按 Esc 可返回上一層。桌面呼叫與 `agenticos-monitor storage-health`、Agent 的 `cli.storage_health` 共用唯讀查詢。NVMe SMART 在標準桌面由系統服務執行，Linux 需要相應的管理命令權限。[Linux NVMe ioctl](https://github.com/torvalds/linux/blob/v6.18/drivers/nvme/host/ioctl.c) · [eMMC 磨耗欄位](https://kernel.googlesource.com/pub/scm/utils/mmc/mmc-utils/+/c6692d5f9bf1ab6fbf5694a0b61477621cc4d016/mmc_cmds.c)

在「磁碟狀態」點「磁碟裝置」圖示或按 F8，可查看核心辨識的磁碟、分割區和對映裝置，包括未直接掛載的分割區。清單將分割區排在所屬磁碟後方，背景查詢會逐筆顯示。詳情列出容量、主次編號、上層磁碟或底層裝置、磁區大小與直接掛載。直接掛載以目前掛載命名空間中相同的主次編號計數。使用多顆磁碟的檔案系統可能以另一個裝置編號呈現。終端機可執行 `agenticos-monitor block-devices all 0 --json`，Agent 可用 `cli.block_device_topology`。可用核心名稱或主次編號篩選，再依 `next_cursor` 續讀。[Linux 區塊裝置屬性](https://www.kernel.org/doc/Documentation/ABI/stable/sysfs-block) · [Linux lsblk 手冊](https://man7.org/linux/man-pages/man8/lsblk.8.html)

在磁碟或分割區詳情點「分割區配置」或按 F6，可以按實際位元組位置查看整顆磁碟。點圖上的區段或使用方向鍵可選取分割區，按 Ctrl+C 可複製精確起點和長度。按 F5 重新查詢，按 Esc 回到原本的詳情。終端機可執行 `agenticos-monitor block-layout nvme0n1 --json`，也可傳入分割區名稱或主次編號。`outside_partition_ranges` 為核心所列分割區以外的範圍，可能包含分割表、對齊與其他保留磁區。此工具以一般帳號讀取核心資訊，並於回傳前重讀以核對配置與裝置識別。[Windows 磁碟管理](https://support.microsoft.com/en-us/windows/experience/storage-filemanagement/disk-management-in-windows) · [Linux 區塊裝置屬性](https://www.kernel.org/doc/Documentation/ABI/stable/sysfs-block)

從狀態列電量圖示點「電池健康」，或在活動監視器左側選擇「電池健康」，可查看各個系統電池來源。點卡片或用方向鍵及 Enter 開啟詳情，按 F5 重新整理。剩餘電量與相對於設計值的最大容量分列，並顯示循環次數、溫度及驅動程式回報的狀態。最大容量優先以同組能量讀值計算，其次採用同組電荷讀值。核心缺少完整資料時顯示未知。[Linux 供電裝置屬性](https://docs.kernel.org/power/power_supply_class.html)

在活動監視器左側選「溫度與散熱」。熱區、風扇、冷卻裝置和硬體溫度感測器會逐筆顯示。點卡片可看熱區門檻、風扇實測與目標轉速、冷卻級數及驅動程式回報的警報。按 F5 或點重新整理可重新取樣。風扇轉速以 RPM 顯示，冷卻級數依裝置定義。刻度未確認的溫度感測器保留 `raw`，缺少的讀值顯示未知。終端機可用 `agenticos-monitor thermal-status fans --json` 查風扇，Agent 可在 `cli.thermal_status` 將 `section` 設為 `fans`、`cursor` 設為 `0`。[Linux 熱管理 sysfs](https://docs.kernel.org/driver-api/thermal/sysfs-api.html) · [Linux hwmon 介面](https://docs.kernel.org/hwmon/sysfs-interface.html)

在活動監視器左側選「中斷活動」，可在硬體及軟體中斷之間切換，按累計次數或每秒事件數查看最忙的十個來源。點卡片可查最忙的四個 CPU、已知的驅動說明，以及核心提供的 IRQ 親和性。每秒事件數依實際取樣間隔計算，計數重置或無法比較時會顯示未知。每秒模式約每兩秒更新，縮小視窗、遮蔽、鎖定或熄屏時停止取樣。F6 切換中斷類型，F7 切換累計或每秒次數，F5 重新整理。終端機的 `agenticos-monitor irq-load` 與 Agent 的 `cli.interrupt_load` 使用相同的中斷統計。[Linux 中斷統計](https://docs.kernel.org/filesystems/proc.html) · [Linux IRQ 親和性](https://docs.kernel.org/core-api/irq/irq-affinity.html)

「GPU 裝置」合併同一張顯示卡的 DRM 顯示節點與渲染節點，也辨識尚未掛載 DRM 的 PCI 顯示控制器及 P10 的 KGSL 裝置。點卡片可查看驅動、裝置節點、電源狀態，以及驅動提供的使用率、VRAM、GTT、溫度與時脈。KGSL 的時脈是驅動要求的時脈。裝有 NVIDIA 專用驅動與 `nvidia-smi` 時，依 PCI 位址查詢對應的裝置。睡眠中的 GPU 會顯示電源狀態，略過感測器取樣。視窗可見時約每三秒更新，縮小、遮蔽、鎖定或熄屏時暫停。[AMDGPU 記憶體統計](https://docs.kernel.org/6.18/gpu/amdgpu/driver-misc.html) · [AMDGPU 使用率](https://docs.kernel.org/gpu/amdgpu/thermal.html) · [Qualcomm KGSL 時脈欄位](https://android.googlesource.com/kernel/msm/+/android-msm-flo-3.4-kitkat-mr1/Documentation/arm/msm/kgsl-sysfs.txt) · [NVIDIA 查詢欄位](https://docs.nvidia.com/deploy/nvidia-smi/)

終端機可用 `agenticos-monitor gpu-status` 查看讀值，或以 `agenticos-monitor gpu-status 0 --json` 取得結構化資料。Agent 使用 `cli.gpu_status`，從 `cursor=0` 起依 `next_cursor` 續讀。記憶體以位元組、時脈以 Hz、溫度以千分之一攝氏度表示。未提供的欄位為 `null`，零使用率回報 `0`。

「GPU 裝置」明細的「剩餘顯存」對應每張卡的 `vram_free_bytes`。若 `vram_free_source` 為 `nvidia-smi`，採用驅動提供的 `memory.free`。若為 `estimated`，畫面以「≈」標示從 sysfs 總量扣除已用量的估值。裝置休眠、資料不足或計數矛盾時，兩欄都會回傳 `null`。請勿把 GTT 或其他顯示卡的容量當作單卡可用顯存。

```sh
agenticos --local-tool gpu_status '{"cursor":"0"}'
agenticos --local-ai-status --json
```

### 指定顯卡與任務驗收

從「活動監視器 → GPU 裝置」或 `gpu_status` 取得目標卡的 `id`。有 PCI 位址時請使用完整位址，其他裝置使用清單回報的 ID。以下以 `0000:02:00.0` 為例。

```sh
agenticos-monitor gpu-status --adapter 0000:02:00.0 --json
agenticos --local-tool gpu_adapter_status '{"adapter":"0000:02:00.0"}'
```

CLI 直接輸出一張卡的 JSON。本機工具與 MCP 的 `gpu_adapter_status` 將這份 JSON 放在 `stdout`。計畫步驟的 `checks` 可使用以下條件，確認指定卡由 NVIDIA 驅動直接回報至少 4 GiB 剩餘顯存。接受估值時可省略第二個條件。

```json
[
  {"tool":{"name":"gpu_adapter_status","arguments":{"adapter":"0000:02:00.0"}},"pointer":"/vram_free_bytes","operator":"gte","value":4294967296},
  {"tool":{"name":"gpu_adapter_status","arguments":{"adapter":"0000:02:00.0"}},"pointer":"/vram_free_source","operator":"eq","value":"nvidia-smi"}
]
```

同一組參數共用一次取樣。休眠造成讀值缺漏或指定裝置消失時，其他卡的讀值無法代替。驗收只反映取樣當下，並不預留顯存。

本站 Agent 可分別取得 GPU 讀值和本地推論服務實際使用的後端。同時詢問 RAM 和 VRAM 時，會一併查詢主記憶體。生圖設定使用 CUDA0 時，排程依 [CUDA_VISIBLE_DEVICES](https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/environment-variables.html) 第一項的編號或唯一 GPU UUID 前綴查詢剩餘顯存。未指定裝置且有多張卡、UUID 不唯一或指定 MIG 時，保留引擎配置。此查詢不會改變可見裝置的順序。

在程序列表點搜尋欄，或按 Ctrl+F、Command+F、Alt+F，可依程序名稱或完整 PID 即時篩選。名稱可輸入部分文字，支援系統輸入法和貼上，英文字母不區分大小寫。按 Enter 結束輸入，若只剩一筆結果，再按 Enter 可開啟詳情。排序、取樣更新和從詳情返回都保留篩選條件。按 Esc 或點搜尋欄的清除圖示可恢復完整列表。[macOS 活動監視器](https://support.apple.com/en-lamr/guide/activity-monitor/-actmntr1001/mac) · [Windows 工作管理員](https://blogs.windows.com/windows-insider/2023/01/05/announcing-windows-11-insider-preview-build-25272/)

在程序列表或程序樹使用 ↑／↓ 移動反白列，Page Up／Page Down 翻頁，Home／End 跳到第一筆或最後一筆，Enter 開啟詳情。當搜尋欄未在編輯時，按 Tab 可開啟篩選選單。勾號表示已套用的條件，藍框表示鍵盤焦點。以 ↑／↓、Tab 或 Shift+Tab 移動，Enter 或空白鍵套用，Esc 取消。選單開啟時，滾輪與程序操作鍵不會作用於下方的程序。若更新後選取的程序已離開、被篩掉或 PID 已由其他程序重用，原選取項目不能用來結束該程序。

「篩選」選單列出執行中、已停止、不可中斷等待、殭屍程序、睡眠中、閒置和未知七種狀態。各列數字依目前搜尋條件計算。選取狀態後，頁尾顯示符合的程序數，程序樹為保留階層而額外顯示的上層程序不計入。程序狀態改變時，清單和程序樹會隨取樣更新。窄視窗以名稱前的色點提示狀態，滑鼠移到色點上可查看狀態名稱。

程序搜尋支援部分名稱、精確 PID、`pid:123` 和直接子程序 `ppid:123`。搜尋數字名稱時可寫 `name:123`。在前面加上 `uid:1000 ` 即可限定有效使用者，例如 `uid:1000 worker`。在終端機執行 `agenticos-monitor processes --state all --search 'uid:1000 worker' --json`，或呼叫 `cli.process_search` 並傳入 `query`、`filter` 及 `cursor`，都能取得相符的程序與狀態統計。續頁時請保留原搜尋文字。

活動監視器、終端機與本機 Agent 的程序搜尋可組合七種資源門檻。先寫選用的 `uid:1000`，再以空格分隔各條件，最後可接名稱、PID 或 `ppid:123`。每項資源可各填一次下限 `>=` 和上限 `<=`，兩端都包含在內。除 Nice 外，數值為非負整數。下限不能大於上限。符合全部條件才列出。程序樹會保留符合項目的上層程序，方便追溯來源。

| 條件 | 意義 |
| --- | --- |
| `cpu>=20` | 取樣期間平均使用至少 20% 的單一邏輯 CPU，多執行緒可超過 100% |
| `time>=60` | 程序累計消耗至少 60 秒 CPU 時間 |
| `rss>=512` | 常駐記憶體至少 512 MiB |
| `virt>=1024` | 虛擬記憶體至少 1024 MiB |
| `threads>=8` | 至少有 8 個執行緒 |
| `minflt>=1000` | 程序啟動後累計至少 1,000 次次要缺頁 |
| `majflt>=1` | 程序啟動後累計至少 1 次主要缺頁 |
| `nice>=5` | Nice 值至少為 5，找出一般排程下相對低優先權的程序 |
| `age<=300` | 自程序啟動以來經過的完整秒數不超過 300，包含等待和系統休眠時間 |

門檻可在整數後直接加單位，英文不分大小寫。記憶體支援 `KiB`、`MiB`、`GiB`、`TiB`，省略時使用 MiB。時間支援秒 `s`、分鐘 `m`、小時 `h`、天 `d`，省略時使用秒。CPU 使用率可加 `%`，執行緒數只接受整數。除缺頁次數外，每個數字最大為 4294967295，每個門檻只使用一種單位。例如一個半小時可填 `90m`。上下限可以用不同單位，系統會先換算再檢查範圍。

活動監視器、`agenticos-monitor processes --state all --search 'majflt>=1 rss>=128MiB'` 與 MCP 的 `process_search` 均可組合缺頁和記憶體條件。缺頁取自程序自身的累計值，排除子程序，不代表當下的缺頁速率。次數使用無號 64 位元整數，不加單位。指定條件後會增加 `MINFLT` 或 `MAJFLT` 欄，JSON 和 MCP 則在 `entries[].resources` 下回傳同名小寫欄位。不提供計數的環境會略過該程序，零次則可用 `majflt<=0` 篩選。

Nice 可填 −20 至 19 的整數，不加單位。搜尋 `nice>=-20 nice<=-1` 可找出 Nice 為負的程序。搜尋 `nice>=5 cpu>=20%` 可找出 Nice 較高且 CPU 用量達門檻的程序。指定 Nice 條件時，終端機增加 `NICE` 欄，JSON 與 MCP 在 `entries[].resources.nice` 回傳原始數值。搜尋不會改變排程。

搜尋 `age>=1h time<=10s` 可找出已啟動至少一小時、累計 CPU 時間不超過十秒的程序。使用 `age` 時，終端機會增加 `AGE_S` 欄，JSON 與 MCP 則在 `entries[].resources.age_seconds` 回傳秒數。

搜尋 `rss>=128MiB rss<=1GiB cpu<=5%` 可找出常駐記憶體介於 128 MiB 和 1 GiB、CPU 使用率不超過 5% 的程序。比較時使用 KiB 和十分之一百分點，1 GiB 多 1 KiB 或 5.1% 都超過上限。搜尋 `threads>=4 threads<=4` 可限定為剛好 4 個執行緒。

例如執行 `agenticos-monitor processes --state all --search 'rss>=512 threads>=8' --json`，或向 `process_search` 傳入 `{"filter":"all","cursor":"0","query":"rss>=512 threads>=8"}`。有使用資源門檻時，結果的 `resources` 提供 `rss_kib`、`virtual_kib`、`cpu_seconds` 和 `threads`。指定 `cpu>=` 或 `cpu<=` 時才額外取樣一秒並附上 `cpu_percent`。兩次取樣之間新增、啟動時間改變或沒有完整讀值的程序不會符合該 CPU 條件。若名稱剛好以門檻文字開頭，請用 `name:` 指定名稱。

在搜尋欄輸入 `uid:1000` 可依有效使用者 ID 篩選，再搭配狀態或程序樹。寬視窗可點選藍色使用者名稱套用篩選，點欄名則依 UID 數值排序。未知身分排在最後，不會被當成 UID 0。

執行 `agenticos-monitor processes --state sleeping 0 --uid 1000 --json` 或呼叫 `cli.process_by_uid`（`uid=1000`、`filter=sleeping`、`cursor=0`）可列出該使用者的睡眠程序。續頁時保持相同 UID 和狀態。`total`、`counts` 和 `unreadable` 限於該 UID，`unknown_uid` 與 `vanished` 則涵蓋整輪取樣。

終端機執行 `agenticos-monitor processes --state all --json` 可查看各狀態總數和第一頁程序。以 `--state zombie` 查殭屍程序，以 `--state waiting` 查不可中斷等待。Agent 可呼叫 `cli.process_states`，將 `filter` 設為 `all`、`running`、`stopped`、`waiting`、`zombie`、`sleeping`、`idle` 或 `unknown`，首次使用 `cursor=0`。

每頁依 PID 遞增列出最多 32 筆。若有 `next_cursor`，把該數字接在同一狀態名稱後，例如 `agenticos-monitor processes --state zombie 123 --json`。續頁會重新取樣，`counts` 是當次符合搜尋條件的所有可見程序統計，請勿跨頁相加。無法讀取或解析的程序計入 `unknown` 與 `unreadable`，已離開的程序另列於 `vanished`。比較兩次取樣時，請同時核對 PID 和 `start_ticks`，避免混淆重複使用的 PID。

點「程序樹」或按 F6 可在一般清單與階層檢視之間切換。點程序前的箭頭可展開或收合子程序，同層程序沿用目前的欄位排序。也可用 ↑／↓ 選取程序、←／→ 收合、展開或移到相鄰層級，按 Enter 開啟詳情。搜尋時會顯示命中項目及其上層程序。收合狀態依 PID 與啟動時間更新，PID 被重用時會重新展開。終端機可用 `agenticos-monitor process-tree PID ancestors` 或 `descendants` 查詢對應的程序關係。[macOS 階層式程序列表](https://support.apple.com/guide/activity-monitor/view-information-about-processes-actmntr1001/mac)

程序詳情可點「開啟的檔案」或「通訊端」。清單會逐批顯示描述元與路徑，通訊端也會列出可辨識的協定、狀態及端點。可用滑鼠、Tab 切換清單，按 F5 重新查詢，按 Esc 返回程序詳情。每批讀取前會核對 PID 與啟動時間，並依執行帳號的 procfs 權限讀取。桌面最多顯示 256 筆，遇到清單上限可用終端機的 `open-files` 或 `process-sockets` 繼續分頁查詢。[Linux procfs](https://docs.kernel.org/filesystems/proc.html)

在「通訊端」點選一列，或用方向鍵選取後按 Enter，可查看 FD、inode、程序的網路命名空間、端點及接收與傳送佇列。佇列顯示核心回報的原始值，意義依協定與狀態而異。Unix 通訊端可查看類型與路徑，未解析的項目仍可查看識別資料。按複製圖示或 Ctrl+C 可複製詳細資料，Esc 返回原清單。按 F5 會重新查詢，以相同 FD 和 inode 核對原選取項目。終端機與 Agent 可用 `agenticos-monitor process-sockets PID --json` 或 `cli.process_sockets` 查看同一來源的欄位。[Linux 網路命名空間與通訊端表格](https://man7.org/linux/man-pages/man5/proc_pid_net.5.html)

在「開啟的檔案」點選一列，或用方向鍵選取後按 Enter，可查看檔案描述元的目標、存取模式、位移、八進位旗標、掛載 ID 和 inode。詳情在背景查詢，核心未提供的欄位顯示「—」。可用複製圖示或 Ctrl+C 複製，按 Esc 返回清單，或按 F5 更新。更新時會核對程序啟動時間、描述元目標及核心提供的掛載 ID 和 inode。終端機用 `agenticos-monitor file-descriptor PID FD --json`，Agent 可搜尋 `cli.process_file_descriptor`。兩者沿用執行帳號的 procfs 權限，JSON 也會保留無法以 UTF-8 表示的目標位元組。[Linux fdinfo 手冊](https://man7.org/linux/man-pages/man5/proc_pid_fdinfo.5.html) · [Windows Process Explorer](https://learn.microsoft.com/en-us/sysinternals/downloads/process-explorer)

程序詳情的「已刪除檔案」逐批顯示連結數為零、仍由該程序持有的普通檔案，包含 FD、裝置主次編號、inode、邏輯大小與配置空間。摘要依裝置和 inode 去重，配置量也可能包含記憶體檔案系統或由其他程序持有的檔案。選取一列後可按 Ctrl+C 複製資料與精確位元組數，按 F5 可重新查詢。部分描述元無法讀取或達到清單上限時，視窗會顯示原因。[Linux unlink 文件](https://man7.org/linux/man-pages/man2/unlink.2.html)

同一頁的「執行緒」逐批列出 TID、名稱、狀態、累計 CPU 秒數、最近執行的邏輯核心及核心允許讀取的等待位置。用 F5 或重新整理圖示可重取快照，清單依目前可讀的執行緒更新。終端機可執行 `agenticos-monitor threads PID --json`，分別取得使用者與核心 CPU 秒數及續讀游標。Agent 可透過 `cli.process_threads` 取得同一來源的資料。[Windows Process Explorer 的執行緒頁](https://learn.microsoft.com/en-us/troubleshoot/windows-server/support-tools/troubleshoot-issues-process-explorer) · [Linux procfs](https://docs.kernel.org/filesystems/proc.html)

程序詳情的「排程與限制」顯示主執行緒的排程策略、Nice、即時優先序、允許使用的邏輯核心及 I/O 優先序，並逐列顯示整個程序的軟上限和硬上限，例如開啟檔案數、堆疊大小和位址空間。在「執行緒」點一列，或用方向鍵選取後按 Enter，可以查看該 TID 的排程，按 Esc 返回原執行緒。查詢在背景進行，會核對 PID 和 TID 的啟動時間。F5 可重新讀取。[Linux CPU 親和性](https://docs.kernel.org/admin-guide/cgroup-v1/cpusets.html) · [Linux 排程欄位](https://man7.org/linux/man-pages/man5/proc_pid_stat.5.html)

程序詳情的「身分與隔離」顯示 UID／GID、補充群組、NoNewPrivs、Seccomp 模式和過濾器數、Linux 能力遮罩及命名空間編號。空間較窄時，分頁顯示為「身分」。進入分頁或按 F5 時會在背景查詢，可用 Ctrl+C 或工具列圖示複製資料。查詢核對程序啟動時間，並從同一程序目錄讀取資料。命名空間權限不足時會標示原因。大量補充群組可用 `agenticos-monitor process-identity PID --json` 查閱完整清單，命名空間可用 `agenticos-monitor namespaces PID --json` 查詢。[Linux 程序狀態](https://man7.org/linux/man-pages/man5/proc_pid_status.5.html) · [Linux 命名空間](https://man7.org/linux/man-pages/man5/proc_pid_ns.5.html)

程序概覽的 CPU 與常駐記憶體曲線共用最近 42 筆有效的程序快照，切換程序即清空。兩張圖各自從零起算，常駐記憶體圖以這段期間的最高值為上緣。視窗過窄時優先顯示數值。

程序詳情的「記憶體」可比較私有與共享常駐量（`private_rss`、`shared_rss`），各自合計同類的乾淨頁與髒頁，缺少任一項時省略合計。`pinned` 取自 VmPin，與 VmLck 的鎖定量分列。私有資料、堆疊、程式碼和共享函式庫程式碼的虛擬區段大小依序對應 `virtual_data`、`virtual_stack`、`virtual_code`、`virtual_library`。這些數字都以 KiB 計，不能與常駐量相加。

程序詳情的「記憶體」上方並列 MEM 與 PSS，下方列出常駐及虛擬記憶體峰值、私有及共享頁、匿名記憶體、PSS 分類、交換空間和 HugeTLB。MEM 是程序的常駐記憶體，PSS 將共享頁按比例分攤。進入分頁或按 F5 時才在背景讀取，並在查詢前後核對 PID 的啟動時間。核心有 `smaps_rollup` 時直接使用彙總，否則加總 `smaps` 的逐映射計數。終端機執行 `agenticos-monitor process-memory PID --json` 或由 Agent 呼叫 `cli.process_memory`，可讀取 `kib.peak_rss` 與 `kib.peak_virtual`。兩者取自同一程序的 `status` 中的 `VmHWM` 與 `VmPeak`，與概覽取樣期間無關。缺少時 JSON 省略對應欄位。核心未提供的細項顯示「—」，數值為零時顯示「0 KiB」。[Linux procfs 記憶體欄位](https://docs.kernel.org/filesystems/proc.html#process-specific-subdirectories)

要比較當下用量和峰值，可對照虛擬記憶體 `kib.virtual_size`（VmSize）和 `kib.peak_virtual`。鎖定記憶體 `kib.locked`（VmLck）與頁表用量 `kib.page_tables`（VmPTE）也取自同一次讀取的 `status`。私有常駐記憶體 `kib.private_rss` 是私有乾淨頁與私有髒頁之和，任一項缺少時不提供此值。這些欄位可能彼此重疊，請勿加總為程序用量。

在已安裝 `agenticos-monitor` 的 Linux 測試環境執行 `python3 tests/process_memory_smoke.py /opt/agenticos/agenticos`，可用同一個配置 8 MiB 的程序比對核心計數、CLI 和 MCP 直接與按需調用結果。

程序詳情的「映射」顯示虛擬位址範圍、映射大小、讀寫執行權限、共享或私有模式，以及來源路徑、裝置與 inode。選取一列可用 Ctrl+C 或工具列圖示複製，按 F5 重新讀取。桌面查詢最多顯示 256 筆，背景讀取期間有等待動畫。終端機可用 `agenticos-monitor process-maps PID 0 --json`，Agent 可呼叫 `cli.process_memory_maps`。以回傳的 `next_cursor` 續讀時會核對程序啟動時間，每頁仍取自當下的映射。容量描述虛擬位址空間，實際常駐量可在「記憶體」查看。三個入口都沿用 Linux 的程序存取權限。[Linux 程序映射](https://man7.org/linux/man-pages/man5/proc_pid_maps.5.html) · [Windows VMMap](https://learn.microsoft.com/en-us/sysinternals/downloads/vmmap)

程序詳情的「GPU」依裝置與 DRM 客戶端列出驅動、描述元及各記憶體區域。常駐、配置要求、共享、使用中與可清除容量各自顯示，使用率按引擎取樣。共享容量可能出現在多個客戶端，介面按客戶端顯示。進入分頁或按 F5 時在背景取樣，兩次讀值約間隔一秒。缺少可比較的引擎計數時顯示「—」，僅回報裝置資訊的驅動會標示該狀態。可用方向鍵選取並按 Ctrl+C 複製，或執行 `agenticos-monitor process-gpu PID --sample --json` 查閱原始讀值與分頁游標。[Linux DRM 客戶端統計](https://docs.kernel.org/gpu/drm-usage-stats.html) · [Windows 工作管理員的 GPU 統計](https://devblogs.microsoft.com/directx/gpus-in-the-task-manager/)

在程序詳情點「I/O 與缺頁」，可分組查看累計儲存讀寫量與取消寫回量、系統呼叫的讀寫位元組及次數，以及程序本身與已回收子程序的缺頁次數。進入分頁或按 F5 時在背景查詢，可用工具列圖示或 Ctrl+C 複製完整讀值。核心未提供的計數顯示「—」，有權限讀取的缺頁資料仍會呈現。終端機的 `agenticos-monitor process PID --json` 和 Agent 的 `cli.process_status` 沿用同一套計數定義。[Linux 程序 I/O 欄位](https://docs.kernel.org/filesystems/proc.html#proc-pid-io-display-the-io-accounting-fields)

終端機可用 `taskset -pc TID` 查 CPU 親和性，或用 `cat /proc/PID/limits` 查原始限制。需要結構化讀值時，可執行 `agenticos-monitor scheduling PID或TID [START_TICKS] --json` 或 `agenticos-monitor process-limits PID [START_TICKS] --json`。Agent 的 `cli.task_scheduling` 和 `cli.process_limits` 讀取同一資料來源。[util-linux taskset](https://github.com/util-linux/util-linux/blob/master/schedutils/taskset.1.adoc) · [Linux procfs](https://docs.kernel.org/filesystems/proc.html)

「執行位置」會顯示執行檔與工作目錄。可複製路徑，或直接在檔案管理器開啟工作目錄或執行檔所在的資料夾。用方向鍵選取操作後，可按 Enter 或 Ctrl+C。系統從同一個 procfs 程序目錄核對 PID 與啟動時間，並比對本機可見路徑的裝置與 inode。終端機可用 `agenticos-monitor process-locations PID [START_TICKS] [--json]`，Agent 可查找 `cli.process_locations`。JSON 會對無法表示成 UTF-8 的路徑提供原始位元組的十六進位值。[Linux procfs](https://docs.kernel.org/filesystems/proc.html)

在程序詳情點「程序操作」或按 F7，可暫停、繼續或結束程序。執行中的程序顯示「暫停程序」，收到停止訊號而停止的程序顯示「繼續程序」。按 Delete 會直接開啟結束確認，可選「要求結束」或「強制結束」。對話框預設選取「取消」，可用方向鍵或 Tab 切換。畫面會回報訊號是否已送出，程序狀態由後續取樣更新。[macOS 活動監視器](https://support.apple.com/guide/activity-monitor/quit-a-process-actmntr1002/mac) · [Linux 程序狀態](https://man7.org/linux/man-pages/man5/proc_pid_stat.5.html)

終端機可用 `agenticos-monitor process-signal PID START_TICKS term|kill|stop|cont`，其中 `START_TICKS` 來自 `agenticos-monitor process PID --json`。`stop` 及 `cont` 分別使用 Linux 的 `SIGSTOP` 及 `SIGCONT`。桌面以一般帳號執行，在送訊前核對目標 UID 與啟動時間，並以同一個程序描述元送出訊號。程序描述元送訊需要 Linux 5.1 或有對應功能的核心，P10 現有的 3.18.120 板級核心提供程序檢視。[Linux pidfd_send_signal 手冊](https://man7.org/linux/man-pages/man2/pidfd_send_signal.2.html) · [POSIX 訊號定義](https://man7.org/linux/man-pages/man0/signal.h.0p.html)

以 Linux `6.18.66-0-lts` 回送介面交錯測量七輪，每次在前一份快照送達 350 毫秒後開始新增或移除 IPv4 位址。ARM64 使用 QEMU HVF，從執行變更命令到監視器送完快照的中位數，新增由 1648.1 降至 1.5 毫秒，移除由 1650.9 降至 3.3 毫秒。x64 使用 QEMU TCG，新增由 1656.8 降至 7.0 毫秒，移除由 1650.1 降至 14.7 毫秒。兩個客體也核對了 IPv6、介面啟停、短時間內的多筆通知及無變更時的取樣間隔。計時止於監視器輸出，桌面繪製另計。

點狀態列心電圖圖示可查看 CPU、GPU 與記憶體用量趨勢。裝置每秒取樣，CPU 使用率來自兩次核心累計值的差，記憶體依 Linux 可用容量計算。GPU 資料由 KGSL 或 DRM 驅動提供。缺少使用率時顯示破折號，仍可列出可讀取的時脈。舊版驅動的溫度刻度無法判定時，介面以 `raw` 標示原始讀值。

「加入控制器」可登錄 Redfish 的 HTTPS 來源，或 IPMI 的主機名稱及選用連接埠。選取來源後，上方圖示可切換感測器、設備資訊、電源狀態、開機設定、事件日誌、硬體、韌體與網路。感測器及設備資訊在視窗可見時，每次讀取完成後間隔 15 秒再取樣。其餘頁面在切換或按 F5 時讀取並逐筆顯示。可用左右方向鍵切換頁面，點一列或以方向鍵選取並按 Enter 查看細節。感測器詳情提供健康狀態與上下限，零值門檻會保留。其他詳情可按 Ctrl+C 複製目前資料列的文字。

連線失敗時，頁面保留上次成功的資料。若較大的查詢在傳輸途中中斷，已收到的資料會附上部分結果提示。每個新頁面會顯示最多 512 列，包含長文字的續列，達上限時會顯示通知。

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

「系統設定 → 連線」有獨立的 IPMI 與 Redfish 開關。兩者預設開啟，調整後隨系統保存。關閉會阻止 AgenticOS 透過該協定發起新的查詢與電源指令，已登錄的控制器資料仍可在重新開啟後使用。系統的二態控制共用膠囊式開關，包含藍牙、靜音、自然捲動、減少動態效果、自動熄屏時鎖定與螢幕共享。使用 Tab 選取，再按空白鍵或 Enter 操作。[Apple 開關設計指南](https://developer.apple.com/design/human-interface-guidelines/toggles)

管理指令從已登錄的控制器選用對應協定。查詢包含電源狀態、開機設定、事件日誌、硬體、韌體及網路介面。IPMI 透過 SEL、FRU、SDR 與 RMCP+ 查詢，電源動作請求 OPERATOR 權限。Redfish 結果提供資源 URI，讀取資源時需在同一個 HTTPS 管理來源內。電源操作須指定單一系統的 URI，並依控制器公布的 ResetType 送出。若操作回傳工作 URI，可用 `resource` 查詢進度。[IPMItool 指令手冊](https://github.com/ipmitool/ipmitool/blob/master/doc/ipmitool.1.in) · [DMTF ComputerSystem 定義](https://redfish.dmtf.org/schemas/v1/ComputerSystem.v1_29_0.json)

```sh
agenticos-monitor bmc --help
agenticos-monitor bmc protocols --json
agenticos-monitor bmc chassis events --json
agenticos-monitor bmc chassis firmware
agenticos-monitor bmc rack hardware --json-lines
agenticos-monitor bmc rack power --json
agenticos-monitor bmc rack resource /redfish/v1/Systems/1 --json
```

### 對外管理 AgenticOS 主機

外部工具可以透過 IPMI 或 Redfish 查詢這台正在執行的 AgenticOS。IPMI 使用 UDP，預設連接埠為 623。Redfish 使用 HTTPS，預設 TCP 連接埠為 443。兩種服務各自設定，沿用「系統設定 → 連線」的開關。停用協定會關閉對外監聽。完成管理端設定後才會開始監聽。

IPMI 提供 RMCP+ 加密連線、管理控制器識別、主機電源狀態及 Linux 溫度讀值。啟用前需在 AgenticOS 安裝 `openipmi-lanserv`，例如 `apk add openipmi-lanserv`。外部 IPMItool 使用 `-I lanplus -C 3 -L USER`。Redfish 提供主機、機箱、記憶體、可取得的硬體識別、感測器與管理工作階段。登入支援 HTTPS Basic 和 `X-Auth-Token`。HTTPS 憑證的主機名稱或 IP 須和外部管理端使用的位址相符。這些服務由 AgenticOS 執行，主機運作期間可連線。[DMTF Redfish 驗證](https://www.dmtf.org/sites/default/files/standards/documents/DSP0266_1.21.1.pdf#page=173) · [OpenIPMI 溫度感測器設定](https://manpages.debian.org/unstable/openipmi/ipmi_sim_cmd.5.en.html)

IPMI 後端以獨立的非管理員帳號執行。若 Linux 核心啟用了 `CONFIG_ANDROID_PARANOID_NETWORK`，後端另取得建立 IP socket 所需的 `AID_INET` 補充群組。服務檔案仍由獨立群組保護。P10 實機已由允許的來源透過 RMCP+ 查詢 IPMI 版本與主機電源狀態。[Android Linux 核心的 IP socket 權限](https://android.googlesource.com/kernel/common/%2B/4b96f2c640f2533a6b1d4080a959d33617844ae6)

管理員透過 `listener configure` 選擇本機監聽 IP、獨立管理帳號與可連入的管理端 IP。Redfish 同時需要 HTTPS 憑證和私鑰的 PEM 檔案。命令會產生管理密碼並顯示一次。兩種協定的密碼各自管理，可重新執行設定來更換。若需在 AgenticOS 執行期間遠端正常重啟或關機，可為 Redfish 加入 `--allow-power`，開啟 `GracefulRestart` 與 `GracefulShutdown`。

可在「系統設定 → 連線」點選協定旁的設定圖示修改監聽連接埠。鍵盤可在選取協定後按右方向鍵開啟同一頁。儲存新連接埠後，先前的連線會中斷，外部工具請使用新連接埠重新連線。

```sh
agenticos-monitor listener port ipmi 9623
agenticos-monitor listener configure ipmi 192.0.2.10 monitor 192.0.2.30
agenticos-monitor listener port redfish 9443
agenticos-monitor listener configure redfish 192.0.2.10 operator server.crt server.key 192.0.2.30
agenticos-monitor listener status redfish
agenticos-monitor listener disable redfish
```

OpenRC 與 BusyBox init 平台完成設定後會登錄並啟動 `agenticos-bmc`，重新開機後會載入已儲存的設定。既有設定可由管理員執行 `agenticos-monitor listener start` 交給系統管理。連接埠設定頁和 `agenticos-monitor listener status [ipmi|redfish]` 可查看監聽位址與即時狀態。IPMI 缺少執行套件時，設定頁會顯示套件名稱，查詢結果可從 `missing_package` 讀取。Agent 可用 `cli.bmc_listener_status` 查詢。OpenRC 的監聽錯誤記錄在 `/var/log/agenticos-bmc.log`。

管理服務的設定頁顯示設定的監聽 IP 與允許的來源清單。尚未設定時會列出偵測到的本機位址，供管理員設定用途。CLI 與 Agent 在 `scope` 提供相同的位址資料，監聽是否成功另見 `listening_at` 和 `state`。範圍資料由執行中的監聽服務提供，內容僅有網路位址，停用或移除設定後即隱藏。

ARM64 與 x64 的隔離 Linux 測試各用 IPMItool 和 Redfish 讀回相同的 42 °C 測試感測值，並驗證連接埠變更、停用後復原、登入失敗及來源限制。Redfish 的電源測試使用替身命令驗證授權、HTTP 202 回執及命令呼叫。可在乾淨的 Linux 測試容器執行 `sh tests/bmc_listener_smoke.sh /完整路徑/agenticos-monitor`。

Rust API 可使用 `Target::bmc_query`，回呼會逐筆傳入資料，完成後回傳可讀取的項目與部分失敗通知。`Target::redfish_resource` 讀取 Redfish JSON，`Target::bmc_power` 提交指定的電源動作並回傳接收狀態及可能的工作 URI。CLI 可用 `--json` 取得整份結果，或用 `--json-lines` 逐筆接收查詢結果。

### 入站防火牆

在「系統設定 → 網路」開啟防火牆圖示，可切換入站防護並查看服務連動與手動放行的連接埠及位址。預設為關閉。啟用後會封鎖未放行的入站流量，保留已建立的連線、回送、ICMP 與 DHCP，並繼續讓主機對外連線。系統優先使用 nftables，以一筆原子交易更新 `inet agenticos_firewall`。舊核心使用 `iptables-legacy` 與 `ip6tables-legacy`，預先檢查兩組規則後分別提交。第二組提交失敗時會還原第一組。既有的其他防火牆規則照常生效。[nftables 指令手冊](https://netfilter.org/projects/nftables/manpage.html) · [iptables-restore 指令手冊](https://man7.org/linux/man-pages/man8/ip6tables-restore.8.html)

防火牆工具列的設定圖示可調整 SSH、YourDesk 主機、IPMI 和 Redfish 的自動放行，各服務預設開啟。停用某項服務的自動放行後，仍可使用手動規則限縮允許的來源 IP 或 CIDR。防火牆保留已建立的連線，變更套用至後續入站連線。系統會在重新開機後還原個別設定。`status` 的 `paused_services` 會列出停用自動放行的服務。

```sh
agenticos --firewall pause-service redfish
agenticos --firewall resume-service redfish
```

SSH 與 YourDesk 主機的規則依程序實際監聽的 TCP 或 UDP 通訊端更新。YourDesk 會辨識直連與裝置 ID 兩種主機模式，包含使用已儲存密碼啟動的桌面服務。檢視端及設定程序不會新增主機規則。WebRTC 共用的 UDP 5353 沿用區網探索設定。IPMI 與 Redfish 的放行範圍沿用服務本身的監聽位址、連接埠及來源 IP。停用服務或換埠後，同步服務會撤銷舊放行。VNC 共享的遠端通道使用 SSH 規則。轉移連接埠時，讓同步服務更新後即可用新埠建立連線。

防護啟用期間，同步服務每 10 秒核對 AgenticOS 規則的內容與順序。核心內的規則遭清空或修改時，依現有設定重新套用 IPv4 與 IPv6 防護。封包計數的變動不會觸發重新套用。ARM64 原生與 x64 轉譯的隔離 Linux 環境均以 nftables 和 iptables-legacy 驗證自動還原、雙堆疊封包過濾，以及第三方規則的保留。

停用防護後若偵測到舊版 nftables 入站鏈仍保有預設拒絕政策，或核心還保留新版帶有 AgenticOS 註記的表格，系統會清除這些殘留規則。開機還原與背景同步使用同一套判斷。

在防火牆頁點選「新增入站規則」，可選擇 TCP 或 UDP、輸入連接埠，以及指定 IPv4、IPv6 或 CIDR 和入站網路介面。介面名稱可在網路視窗的連線詳細資訊查到。來源與介面欄位各自可以留空，填寫時封包須同時符合兩項條件。介面依名稱精確比對，支援預先儲存尚未連線的介面。手動規則旁的移除按鈕會先顯示待移除的項目。防火牆關閉時也可先儲存規則，啟用後才開始套用。系統服務的放行項目會隨服務狀態更新。[nftables 介面比對](https://wiki.nftables.org/wiki-nftables/index.php/Matching_packet_metainformation) · [iptables 介面參數](https://man7.org/linux/man-pages/man8/iptables.8.html)

點選手動規則旁的編輯圖示，或用鍵盤選取規則後按 Enter，即可修改協定、連接埠、來源或介面。儲存時會在同一次設定交易中替換規則。若原規則期間遭移除，或新規則已有相同項目，畫面會提示原因。以下命令將 TCP 8443 改為 TCP 9443，只放行從 `eth0` 進入且來自指定網段的連線。編輯已指定介面的規則時，加上 `--from-interface` 與原介面名稱。

```sh
agenticos --firewall replace tcp 8443 - tcp 9443 192.0.2.0/24 --interface eth0
```

連接埠欄位也接受 `5000-5010` 或 `5000:5010`。TCP 與 UDP 範圍都包含起始和結束的連接埠，可同時限制來源及入站介面。範圍本身是一條規則，可整條編輯、暫停、恢復或移除。`status` 以 `port` 顯示起始埠，以 `port_end` 顯示範圍的結束埠。

```sh
agenticos --firewall allow udp 5000-5010 192.0.2.0/24 --interface eth0
```

手動規則旁的開關可暫停或恢復該條規則。用鍵盤選取規則後也可按空白鍵切換。暫停會保留通訊協定、連接埠和來源設定，重開機後仍維持暫停。防火牆啟用時，暫停會停止用這條規則放行新連線。其他放行規則、服務連動規則和已建立的連線仍適用。

管理員也可在系統終端機用 `agenticos --firewall status` 檢視，使用 `allow`、`remove`、`pause` 和 `resume` 管理同一份規則。`status` 會把暫停的條目列在 `paused_rules`。

```sh
agenticos --firewall pause tcp 9443 192.0.2.0/24 --interface eth0
agenticos --firewall resume tcp 9443 192.0.2.0/24 --interface eth0
```

一般帳號可執行 `agenticos --firewall summary`。也可直接問 Agent「本機防火牆有開嗎？」或「目前哪些服務有放行規則？」。`cli.firewall_status` 會分別回報設定開關、核心防護的取樣狀態、後端以及最近套用的各服務放行項數。規則以服務為單位彙總。當取樣過期或無法讀取時，`active` 為 `null` 表示目前無法確認核心防護狀態。

```sh
agenticos --firewall allow tcp 8443 192.0.2.0/24
agenticos --firewall enable
agenticos --firewall status
agenticos --firewall remove tcp 8443 192.0.2.0/24
```

OpenRC 在第一次啟用時登錄同步服務。重開機時，同步服務會先執行 `agenticos --firewall restore`，套用已啟用的規則，再啟動背景同步並交由 SSH、IPMI、Redfish 與桌面服務接續啟動。使用 AgenticOS BusyBox init 的安裝會在 `sysinit` 階段先套用規則，再啟動使用者工作階段與網路服務。服務實際開始監聽後，背景程序會補上連動規則。`agenticos --firewall status` 的 `engine` 欄位顯示後端，`/etc/agenticos/firewall.json` 保存啟用狀態與後端。停用防火牆後再啟用，系統會重新檢查核心能力。

P10 的兩套 3.18 板級核心設定都停用 `CONFIG_NF_TABLES`，但有 IPv4、IPv6 過濾及連線追蹤。套件安裝會取得舊式後端所需的執行工具。從舊版手動封裝升級時，可由 Alpine 套件庫安裝 `iptables` 與 `iptables-legacy`，再重新開機。P10 裝置上的套用仍待實測。[Alpine iptables-legacy 套件](https://pkgs.alpinelinux.org/package/v3.24/main/aarch64/iptables-legacy)

Agent 可先用 `cli.list_bmc_controllers` 找到已登錄的控制器別名及協定狀態，再用 `cli.bmc_query` 查詢。兩項工具皆可透過 `find_tools` 搜尋。查詢由活動監視器使用的桌面帳號執行，沿用 IPMI、Redfish 系統開關。已儲存的控制器帳號、密碼、來源網址與認證標頭留在本機。工具回傳感測器、設備資訊、事件、電源狀態、開機設定、韌體、硬體與網路的選定欄位。每頁最多 24 筆，使用 `next_offset` 可接著讀取新一輪取樣。當控制器資料在兩次取樣間有變動時，後續頁面可能位移。

可用 `node tests/redfish_smoke.cjs /完整路徑/agenticos-monitor` 驗證私有 CA、新舊感測器、事件分頁、部分失敗與電源回執。Linux 安裝 OpenIPMI 和 IPMItool 後，執行 `sh tests/ipmi_smoke.sh /完整路徑/agenticos-monitor` 可在回送介面檢查 30 °C、告警門檻、韌體版本與電源狀態。

### 搜尋對話

在助理模式的對話紀錄旁點「⋯」，或對該列按滑鼠右鍵，可重新命名、釘選、取消釘選、封存或刪除。更名可輸入最多 128 個 UTF-8 位元組。釘選的對話排在側欄最前面，釘選和未釘選的對話各依建立時間由新到舊排列。兩項設定會隨對話保存，重開後仍可使用。從側欄管理其他對話時，目前開啟的對話及草稿會保留。選「刪除」後仍需確認。[macOS 對話釘選](https://support.apple.com/en-lamr/guide/messages/ichtd3bb127f/mac) · [Codex 對話管理](https://developers.openai.com/blog/mastering-codex-remote-for-engineering)

完成回覆時，Harness 會一起保存最早未讀的位置。助理畫面在前景顯示該則新回覆時，桌面會回報已讀。側欄以藍點標示未讀對話，點選可跳到第一則未讀。從對話的「⋯」可手動標為已讀或未讀，手動標為未讀會從對話開頭閱讀。重新開機和封存會保留狀態，分支從新的已讀狀態開始。[Codex App Server 對話已讀狀態](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#thread-read-state-experimental)

`agenticos --conversation-read-state --unread --json` 可列出未讀對話。指定識別碼可查某一對話，省略識別碼會查目前對話。`first_unread` 為 `null` 時表示已讀，`0` 表示從開頭未讀，正整數為第一則未讀訊息的索引，從 1 起算。可用 `agenticos --conversation-read-state read 對話識別碼 版本 --json` 標為已讀，或將 `read` 換成 `unread`。參數中的版本取自查詢回執。有新回覆或其他使用者操作先更新版本時，系統會回報衝突和當前狀態。

點助理模式左欄的搜尋按鈕，或在對話畫面按 Ctrl+K／Command+K，可以搜尋一般對話的標題與原文。搜尋採不分大小寫的完整字串比對，空白查詢會列出最近對話。結果顯示標題與命中片段。在一般對話搜尋相符訊息時，可點該列的「引用到目前草稿」圖示，或選取後按 Shift+Enter，將顯示的摘要、來源標題與訊息序號附加到草稿。可再編輯並自行送出。僅符合標題的項目會開啟原對話。點結果或按 Enter 會開啟對話。命中較早的訊息時，會開啟以該訊息結尾的歷史頁，可點「回到最新訊息」繼續對話。[ChatGPT 對話搜尋](https://help.openai.com/en/articles/10056348-finding-your-chats-projects-and-files-in-chatgpt) · [macOS 訊息搜尋](https://support.apple.com/en-mide/guide/messages/icht6d66aae3/mac)

搜尋使用本機的已儲存對話，每批最多列出 24 筆。可點「載入更多」或在選取最後一筆時按 Page Down，累計最多顯示 240 筆。CLI 可用 `agenticos --conversation-search '驗收報告' --json --data-dir 目錄`，再以 `--cursor` 傳入 JSON 的 `next_cursor` 查下一批。JSON 的 `pinned` 欄位表示命中的對話是否釘選。查詢涵蓋一般對話中的使用者及助理訊息，臨時語音對話仍留在各自的 30 分鐘工作階段。

封存後，對話會從側欄、一般搜尋和待接續回覆清單移出，原文、草稿、釘選與工具紀錄會隨原識別碼保留。在對話搜尋按 F6 或點封存圖示，可依標題與原文搜尋封存項目。選取結果按 Enter 或點「還原對話」，即可讓它回到一般清單。封存目前對話時會切到最近建立的一般對話。若一般清單為空，會建立一則新對話。已封存的來源可在還原後從對話分支開啟。

終端機可用 `agenticos --conversation-search --archived --json` 列出封存項目，或用 `agenticos --conversation-search 關鍵字 --archived --json` 篩選。從解鎖的桌面帳號執行 `agenticos --conversation-archive archive 對話識別碼` 或 `agenticos --conversation-archive restore 對話識別碼` 可變更狀態。封存後仍可指定識別碼匯出原文。JSON 匯出的 `archived: true` 表示已封存。[Codex App Server 封存與還原](https://learn.chatgpt.com/docs/app-server#archive-a-thread)

切換目前對話、主畫面、語言、語速或對話外觀時，設定沿用既有 JSON 存檔與原子更名。主畫面模式與相容欄位一併保存。送出相同值時會直接沿用現有存檔。

以 3.12 MiB 的合成對話資料在兩台實機的 tmpfs 測試，交替切換對話 25 次的耗時中位數，P10 ARM64 由 885 降至 627 毫秒，Local_NVidia x64 由 50.9 降至 31.2 毫秒。測試程序的峰值常駐記憶體分別下降 55% 與 53%。重選同一對話 25 次時，兩台的程序寫入量都由 78.0 MiB 降至 0。這組數字涵蓋存檔操作，畫面繪製和實體磁碟延遲未計入。

助理對話每頁顯示最多 24 則已儲存的使用者與助理訊息。點訊息區下方的左右箭頭，或按 Alt+Shift+Page Up／Page Down，可從目前位置查看較早或較新的訊息。按「回到最新訊息」或 Alt+Shift+End 可回到目前對話末尾。從搜尋結果或分支來源進入的頁面也能接著翻閱。翻頁會保留草稿及原訊息索引，待接續的回覆可在回到最新訊息後繼續。

`agenticos --conversation-history --json` 會列出目前對話最後一頁。可指定對話識別碼查閱其他對話，包括已封存的對話。使用輸出的 `next_before` 或 `next_after` 作為 `--before` 或 `--after` 的參數，即可繼續取得下一頁。每頁仍按訊息原順序排列，`--limit` 可設為 1 至 24。這項查閱沿用原存檔，翻頁本身不會啟動 Agent 推論。 [Codex App Server 歷史分頁](https://learn.chatgpt.com/docs/app-server#list-thread-items)

在已保存的訊息上按右鍵，選「複製訊息參照」。參照包含對話識別碼和訊息序號。貼到對話搜尋會顯示原訊息的摘要，選取即可跳回原位置。終端機可用 `agenticos --conversation-open --reference 'agenticos:conversation/對話識別碼#7' --json`，也可用 `agenticos --conversation-open 對話識別碼 --at 7`。省略 `--at` 會顯示最新一頁。開啟對話會保留未送出的草稿，無須啟動模型。已封存的對話可在封存搜尋查到，還原後即可開啟。[Codex App Server 訊息位置與歷史分頁](https://learn.chatgpt.com/docs/app-server#list-thread-items)

左上方可新增或搜尋對話，右上方可建立分支或匯出 Markdown。點「建立分支」或按 Alt+Shift+B，可將目前對話截至最新一則已儲存訊息的內容帶入新對話。從搜尋結果回看舊訊息時，同一按鈕也以目前對話的最新訊息為準。點分支底部的「來源訊息」或按 Alt+Shift+O 可回到分出的位置。尚未送出的草稿會留在輸入欄。來源對話的工具執行紀錄、執行中計畫與待續回覆仍歸屬原對話。即使刪除來源，分支仍可開啟。

在已保存的訊息上按右鍵，再選「從這則訊息建立分支」，即可把截至該則訊息的內容帶到新的對話。在歷史頁按 Alt+Shift+Enter 可從該頁最後一則訊息分出。選單會核對當時的對話及頁面版本，翻到其他頁後舊選單便失效。[Codex App Server 分支介面](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md)

在自己的歷史提問上按右鍵，選「在新分支編輯提問」，分支會帶入該則提問之前的歷史，並把原文字填入新分支的草稿。確認修改後可從輸入欄送出。返回來源對話時仍可接著編輯原本的草稿。服務會保留初始文字，直到桌面確認分支草稿已寫入儲存空間。

終端機可用 `agenticos --conversation-fork 對話識別碼 --at 7 --title '另一種做法' --json` 建立分支。省略 `--at` 時使用來源的最後一則已保存訊息。預設在背景保存分支，加上 `--open` 才在桌面切換。JSON 回執包含新對話識別碼、來源位置和是否已開啟。索引從 1 起算，與對話搜尋及 `--conversation-history` 的位置相同。重新啟動後也可以用 `--conversation-export --json 分支識別碼` 回查來源。

### 計畫與長任務

計畫清單依建立時間由新到舊排列。可用滾輪、捲軸或 Page Up／Page Down 瀏覽，用方向鍵選取，再按 Enter 查看詳情。Home 和 End 可移到清單首尾，返回清單時會保留捲動位置。可見區域超出已載入的範圍時，桌面會在背景取得其餘列。計畫狀態更新時會重新取得目前的清單範圍。清單與單份計畫詳情沿用 NR-Intern 計畫介面的設計。

在計畫清單點放大鏡或按 Ctrl+F／Command+F，可依目標、步驟標題或部分計畫識別碼搜尋。點選搜尋欄旁的狀態選單，使用方向鍵移動、Enter 確認或 Esc 取消。也可以按 F6 依序切換。「可接續」只列出能立刻繼續的暫停計畫。「等待回覆」優先列出要先回答問題的計畫。「已達上限」會開啟詳情供檢視回合用量。「需要處理」包含待執行、已暫停及等待回覆的計畫。開啟詳情再返回時會保留篩選，點清除圖示可恢復完整清單。服務先比對再分頁，沿用原清單的順序。[Codex App Server 的分頁篩選](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#thread-list-id-filters)

終端機可執行 `agenticos --plan-status --query '磁碟' --state attention --json`，加上 `--watch` 可持續追蹤符合篩選的計畫。要只看等待回答的計畫，可用 `--state question`。Agent 可用 `desktop.search_plans` 從目前對話查詢，每頁最多 12 筆。以空的 `after` 開始，續頁沿用同一組篩選並傳入 `next_after`，再用 `desktop.plan_status` 取得指定計畫的詳情。

在計畫清單輸入 `tool:system_load` 或 `tool:cli.system_load`，可以找出已有該工具回覆的計畫。工具名稱須完整，忽略英文大小寫。批次中已回覆的項目也會列入。執行 `agenticos --plan-status --query tool:system_load --state failures --json` 只列出該工具本身曾失敗的計畫。`desktop.search_plans` 支援相同的查詢，將首筆符合的 `matched_step.reading_reference` 交給 `desktop.plan_evidence` 即可查閱該筆回覆。

在計畫清單選「曾有工具失敗」，或執行 `agenticos --plan-status --state failures --json`，可找出保留失敗證據的計畫。已完成的計畫也會列出。關鍵字比對計畫識別碼、目標和有失敗紀錄的步驟標題。用 `matched_step.failure_reference` 搭配 `agenticos --plan-evidence` 可讀取首筆失敗。對話內的 `desktop.search_plans` 使用相同篩選，僅列出該對話的計畫。個別計畫的 JSON 步驟可透過 `failures.count`、`failures.reference` 查詢失敗筆數和首筆證據。只計入已回傳且明確失敗的工具讀值，含尚未合併的批次資料。要找模型服務仍在等待重試的計畫，請另選「等待重試」或使用 `--state retrying`。

查詢能直接繼續的任務可用 `agenticos --plan-status --state resumable --json`，檢查額度則用 `--state limited`。這兩個篩選也適用於 `desktop.search_plans`。已計入額度但尚未完成的模型回合或工具批次仍可接續。篩選及查詢都不會啟動計畫。

計畫狀態的 JSON 和 Agent 工具會回傳 `next_action`。其中 `start` 代表待開始，`resume` 代表可接續，`answer` 代表先回答問題，`wait` 代表仍在執行或等候重試，`finished` 代表已完成或取消。若為 `raise_limit`，可在計畫詳情調高回合上限，`minimum_round_limit` 是允許的新上限最小值。若為 `review_limit`，表示已達系統允許的最高回合數，應檢視現有成果再決定後續工作。

若只記得步驟名稱，可執行 `agenticos --plan-status --query 'GPU 負載' --state attention`。搜尋會合併連續空白，忽略英文大小寫，不比對工具輸出、成果或檢查點內文。當目標與識別碼都未命中，桌面和終端機會顯示首個符合的步驟，例如「#2 · 測量 GPU 負載 — 桌面效能檢查」。同一份計畫只列一次。

這類結果在 CLI 的 JSON 和 `desktop.search_plans` 中另含 `matched_step`，其中 `step` 從 1 起算，`title` 是完整步驟標題，`reference` 可交給 `desktop.plan_evidence` 查閱該步驟。命中的步驟可能已完成或尚未開始，請以 `desktop.plan_status` 核對實際進度。

計畫步驟及長篇結果使用共用捲軸，支援滾輪、拖曳、方向鍵、Page Up／Page Down 及 Home／End。捲軸閒置後會自動隱藏。從結果返回可回到原先的步驟位置，上方工具列的回饋按鈕在最小視窗中也可操作。

在狀態列點鈴鐺，或按 Super／Command+Shift+N，可開啟「通知中心」。清單會顯示背景計畫的待審閱、需要處理與完成狀態，以及一般對話的回覆完成、失敗與中斷復原。點通知或用方向鍵選取後按 Enter，可開啟對應的計畫或回覆並標為已讀。點右側關閉圖示或按 Delete 可移除單筆通知。按「全部標為已讀」或 Ctrl／Command+Shift+A 會標記當時清單內的項目，稍後抵達的通知仍維持未讀。鎖定螢幕時會隱藏通知入口。[macOS 通知中心](https://support.apple.com/guide/mac-help/get-notifications-mchl2fb1258f/mac) · [Windows 通知中心](https://support.microsoft.com/en-us/windows/experience/notifications-and-do-not-disturb-in-windows) · [Codex 的完成通知](https://developers.openai.com/blog/mastering-codex-remote-for-engineering)

計畫狀態與回覆結果各自和通知在同一次存檔提交，重新啟動後可繼續查閱最近 64 筆。手動暫停或取消計畫由計畫視窗直接回報。通知清單顯示計畫或對話標題及狀態，完整內容可在對應的頁面查閱。可用 `agenticos --notifications --unread --json` 列出未讀通知，也可省略 `--unread` 讀取完整紀錄。回覆通知包含 `thread_id` 與 `run_id`，可用該執行識別碼查詢 `--reply-history`。CLI 從原子提交的桌面快照讀取，桌面服務執行期間也可查詢。

新通知會在右上角顯示六秒。點橫幅可開啟相應的計畫或回覆，點右上關閉圖示可收起橫幅並保留紀錄。鎖定螢幕、關閉螢幕、使用全螢幕視窗、查看通知中心或開啟勿擾時，通知會留在清單供稍後閱讀。當回覆對話已在前景顯示，系統也會省略該則橫幅。

通知中心可選「正常」、「勿擾」與「勿擾 1 小時」。手動模式優先，限時模式到期後恢復依排程運作。勿擾期間鈴鐺圖示會加上斜線，通知仍保留在清單。開啟通知中心後，可用 F6 切換正常與勿擾、F7 開啟一小時勿擾，或 F8 開啟排程編輯。

在通知中心點設定齒輪，再點「勿擾排程」，即可設定開始時間、結束時間及每週重複的星期。排程使用桌面時區，跨午夜時沿用開始那天的星期。排程執行中選擇「正常」會跳過本次，後續仍按排程啟動。[macOS 專注模式](https://support.apple.com/en-ie/guide/mac-help/mchl613dc43f/mac) · [Windows 勿擾設定](https://support.microsoft.com/en-us/windows/experience/notifications-and-do-not-disturb-in-windows)

桌面使用者可執行 `agenticos --notification-schedule set 22:00 07:00 weekdays` 設定排程、`agenticos --notification-schedule --json` 查詢排程及啟用狀態，或 `agenticos --notification-schedule clear` 移除排程。`agenticos --notification-mode --json` 回報目前有效的勿擾模式與限時模式的到期時間。Agent 可透過 `cli.notification_schedule` 與 `cli.notification_mode` 查詢。

在 Agent 對話輸入 `/plan 盤點本機硬體並整理報告` 可以先審閱步驟，再從「計畫」按執行。輸入 `/task` 加上目標即可直接在背景執行。計畫、步驟成果及實際工具讀值會逐回合寫入同一工作區。可從視窗查閱成果、暫停、補充要求、繼續或取消，前景仍可繼續對話。

服務恢復後從尚未完成的步驟接續。背景計畫可保存文字成果、使用唯讀核心工具，以及依要求建立與安裝宣告式 App。輸入 `/task 比對主機的記憶體、磁碟延遲和資源壓力`，模型每回合最多可提出四項彼此獨立的唯讀主機診斷。系統先核對整批參數，再依可用 CPU、全機及群組停等與記憶體餘額調整並行數。詳見[資源調度](docs/agent-resource-dispatch.md)。相同工具和參數在同一批只取樣一次，實際讀值依原請求順序交給下一個模型回合。主機診斷與前景對話共用參數規格和執行器，診斷期間仍可操作桌面和計畫。

在 ARM64 與 x64 Linux 以同一組四項主機診斷搭配模擬模型驗證，模型回合由六次降為三次。唯讀工具分組與結果保序參考 NR-Intern 的 Harness。

主機診斷在派送整批查詢之前，會核對工具是否可用、呼叫識別碼是否重複、以及必填欄位和允許的值。若有錯誤，計畫顯示「主機查詢的參數需要修正」，下一輪會收到出錯呼叫的位置、可修正的欄位和允許的選項。原先取得的證據會保存，出錯的批次不會派送。修正資訊可跨重啟保存，並可從 `agenticos --plan-status --json` 的 `host_diagnostic_issue` 查看。這類修正沿用既有的回合上限和暫停規則。

派送唯讀查詢前，先把已驗證的工具名稱與參數寫入檢查點。並行的主機診斷每回傳一項就保存，計畫詳細頁會更新已收到的筆數及進度條。手動暫停會停止仍在執行的查詢，整批進度會保留，已取得的結果可從「工具證據」查看。按「開始／繼續」後，即使曾重開服務，也只執行尚未保存的項目。最後一項回傳時，整批讀值依原請求順序寫入步驟證據，並在同一次更新中清除檢查點。

取消計畫或更新補充指示時，系統會把已取得的讀值留在步驟證據，讓未完成的查詢離開佇列。補充指示會交給模型，結構化驗收仍依已保存的條件取樣。遲到的結果會依計畫版本捨棄。客體讀取使用非同步回覆，並依請求編號區分前景及背景讀值。逐筆回報與事件順序參考 NR-Intern Harness。

暫停或取消已派送的背景回合時，服務會中止正在等待的模型 HTTP 請求，主機 CLI 則會終止並回收該次查詢的程序群組。背景工作收尾後會讓出工作槽。模型回合派送前會記下該回合正在執行，並在保存成果時一併清除紀錄。服務中斷或使用者暫停後，若回合尚無已保存的結果，接續時會從既有檢查點與工具讀值重跑同一回合，即使已到第 20 回合也可恢復。每次派送會更新計畫版本，防止遲到的回覆寫入。

背景模型或主機診斷完成時，會送出內部事件喚醒桌面服務。服務依照接收順序處理桌面操作與完成通知，暫停或取消後抵達的結果仍依計畫版本驗證。已就緒的計畫輪流使用同一個工作槽，每次執行一個模型回合、一批主機診斷或一項客體查詢。正在等候客體公告工具清單的計畫可在清單抵達後接續。

背景模型遇到連線中斷、供應商暫時無法服務，或回傳帶有效 `Retry-After` 的暫時限流時，會把下一次重試時間寫入計畫，並讓其他已就緒的計畫先使用工作槽。背景排程最多重新派送三次，間隔至少 5、15、45 秒。供應商要求更久時會等到指定時間，超過 10 分鐘則暫停，配額耗盡也會暫停。重啟後會在原回合接續步驟和工具讀值。計畫清單顯示「等待重試」，詳細頁顯示下次重試的本機時間。處理方式參考 NR-Intern Harness 對供應商錯誤及可重試執行的分類。

在 ARM64 Linux 交錯測試七輪，每輪讓模擬工作等待 385 毫秒再完成。等待期間的桌面定期檢查由三次降至零，從釋放模擬工作到桌面收到完成狀態的中位數由 109.39 降至 0.20 毫秒。語音播放檢查和客體查詢逾時各採用自己的計時。

一個步驟可跨多個模型回合。Agent 可以用 `checkpoint` 保存目前的部分成果與下一步，步驟繼續保持執行中。若同時回傳 `wait`，背景計畫會保存這份檢查點與等待原因，等使用者補充後接續。每個步驟只保存最新檢查點。服務重啟後，下一輪會讀回檢查點與已記錄的工具證據。在「計畫」視窗點選未完成的步驟即可查看中間成果，步驟完成後同一位置會顯示最終成果。連續兩次交回相同進度會暫停，即使文字排版或下一步說法不同。

背景模型需要使用者選擇時，可回傳 `question`，提供簡短問題、最多四個選項，以及可選的 `checkpoint`。計畫顯示「等待回覆」並讓出背景工作槽。從計畫詳細頁按「回覆問題」，選取項目或輸入自訂回答，再按「送出回答」。問題與進度會在背景服務重啟後保留。系統核對問題識別碼，儲存回答後自動接續同一步驟。若已達回合上限，回答會先保存，調整上限後即可繼續。計畫報告保留每個步驟的問題和回答，複製計畫會建立新的工作。這項操作參考 NR-Intern 的 `ask_user` 選擇與自訂回答流程。

背景計畫送出模型請求前，會以 JSON 跳脫後的大小分配工具證據預覽。通用模型使用 64 KiB 的計畫訊息預算，內建 llama.cpp 使用 12 KiB。預覽優先保留目前步驟的讀值、已完成成果及先前讀值。目前步驟每筆最多 8 KiB，已完成成果與先前讀值每筆最多 2 KiB。目標、使用者補充、檢查點、驗收判定和已指定續讀的原文頁優先保留。這些必要欄位本身超過預算時，會省略附帶的預覽。原始輸出與證據編號可照常查閱與續讀。

模型若回報上下文超限，計畫會在仍可縮減證據且有剩餘回合時，用更短的預覽接續。縮減後仍超限，或請求已無可縮減的證據時，計畫會暫停並顯示原因。這套流程參考 NR-Intern 在派送前核對上下文預算、優先保留任務約束及近期工作狀態的做法。在包含 44 筆讀值的模擬計畫中，通用模型與本地模型的 JSON 訊息分別為 65,535 和 12,288 位元組，最新驗收讀值及證據編號皆保留。

在「計畫」點選步驟，再按「工具證據」可查閱該步驟的工具讀值。已歸檔的讀值依證據編號顯示工具名稱與回傳狀態。點開讀值可查看路徑或參數及完整輸出，長輸出以每頁約 4 KiB 續讀，可複製目前頁面的輸出。模型每輪同時收到目前回合、回合上限和剩餘步驟數。這些數字由計畫狀態提供。

背景計畫仍在取樣時，「工具證據」會按派送順序顯示待回傳項目。每筆讀值存檔後，清單隨通知更新，先收到的讀值可立即開啟。切到讀值詳細頁後，即使整批結果已歸檔並去除重複項目，分頁仍指向原本那一筆。已暫停的計畫也可查看已取得的讀值與尚未完成的項目。開始與完成事件的呈現參考 NR-Intern Harness。

在讀值詳細頁點「複製證據參照」，可將 `計畫識別碼:步驟:證據` 貼回原對話，讓 Agent 用 `desktop.plan_evidence` 查閱已保存的讀值、步驟成果或中間檢查點。桌面複製的參照在整批取樣歸檔及服務重啟後仍可使用。查閱沿用目前對話的存取範圍，分頁原文只保留在這次回覆的上下文。引用時應依保存的讀值說明當時狀態。[Codex App Server 的歷史資料按需查閱](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md)

要從長輸出找出特定資料，可用 `desktop.transform_plan_evidence` 傳入完整的 `reference`、JSON 陣列字串 `steps` 與起始位置 `offset`（字串 `0`）。以下 CLI 範例會先取出已存的標準輸出，再找出含「完成」的行。

```sh
agenticos --plan-evidence "$reference" --steps '[{"op":"select","pointer":"/stdout"},{"op":"lines","contains":"完成"}]'
```

系統在本機轉換整份證據後才分頁，保留原始狀態與來源參照。可指定 1 到 8 個步驟，步驟說明上限為 4096 位元組，原文與每步輸出上限各為 256 KiB。檢查 `state` 判斷原始讀值是否成功。`source_bytes` 是原文長度，`total_bytes` 是轉換後長度。續讀請沿用回傳的 `reference` 和相同的 `steps`，將 `next_offset` 傳入 `offset`。轉換不會重新取樣或修改計畫。

終端機可執行 `agenticos --plan-evidence 計畫識別碼` 列出步驟，加上 `:步驟` 可列出該步的證據。貼上完整參照會輸出 JSON 原文片段，每頁最多 4 KiB，可依回傳的 `reference` 與 `next_offset` 執行 `--offset` 續讀。檢查點更新後，舊參照會回報已失效，請重新列出該步。必要時以 `--data-dir` 指定持有讀取權限的桌面資料目錄。

計畫產生步驟後，可在詳細頁按「複製計畫」建立待執行的副本。副本沿用目標、使用者補充指示、步驟與驗收條件，回合數及讀值從零開始。按「開始／繼續」後才執行，驗收需引用這次取得的證據。在副本可按「來源計畫」回看原成果。計畫清單顯示副本的建立時間，Markdown 報告也會列出來源計畫識別碼和時間，方便對照兩次驗收。執行邊界參考 NR-Intern 的多輪計畫設計，每次執行各自保存進度和證據。

在副本的「比較驗收」，可並排查看來源與本次計畫的步驟結果、各項條件的最新讀值、證據編號與判定。每側各自採用進入驗收後取得的讀值，尚未取得新資料時會顯示「尚待取樣」。步驟定義有差異時會列出兩份定義。執行期間可按「重新整理」取得最新保存的結果。終端機可用 `/opt/agenticos/agenticos --plan-report --compare 副本識別碼 [資料目錄]` 輸出 Markdown 比較表，查看完整的條件、讀值及步驟文字。

在計畫詳細頁按「匯出交接摘要」，可將目前狀態、回合用量、步驟清單、待回答問題與目前步驟的檢查點存成 Markdown。摘要的「下一步」沿用計畫狀態判斷，會區分可接續、等待執行結果、需要回答、需要調整回合上限及已結束。已取消的計畫不會把舊檢查點列為下一步。匯出不會執行計畫或重送工具。

終端機可執行 `agenticos --plan-report --handoff 計畫識別碼 [資料目錄]`。本機 Agent 使用 `desktop.plan_handoff`，`plan_id` 留空時讀取目前對話最新的計畫，無法跨對話查詢。每步列出可交給 `plan_evidence` 的參照。若曾有工具失敗，另列失敗筆數和首筆失敗參照。摘要省略完整成果及工具原文，但仍可能含有使用者寫入的目標、問題及檢查點，分享前請確認內容。

在 Linux 桌面的計畫詳細頁點「匯出報告」，即可把當時已保存的步驟成果、檢查點、驗收條件、證據編號與工具原文儲存成 Markdown。仍有查詢等候時，報告會依派送順序顯示已保存的讀值和未完成的項目，暫停中的計畫也可匯出。報告由桌面檔案帳號儲存在個人資料夾內的 `Documents/AgenticOS Reports`，檔案權限為 `0600`。儲存完成後可按「開啟資料夾」。

在終端機執行 `/opt/agenticos/agenticos --plan-report --list [資料目錄]` 可列出計畫識別碼。執行 `/opt/agenticos/agenticos --plan-report 計畫識別碼 [資料目錄]` 會將 Markdown 輸出至標準輸出，支援以 `>` 儲存到自行指定的位置。預設資料目錄為目前帳號的 `~/.local/share/agenticos`。Linux 系統服務的資料目錄為 `/var/lib/agenticos-dev/home/.local/share/agenticos`，讀取需符合該目錄的 Linux 權限。

執行 `agenticos --plan-status --json` 可列出最新計畫、目前步驟、回合用量、取樣進度及待回答問題。指定識別碼可查詢單一計畫。加上 `--watch --json` 可在終端機或腳本接收逐行 JSON 快照。指令先輸出目前已保存的狀態，之後在狀態變更時輸出。指定單一計畫時會在完成或取消後自動結束。若要查看系統服務的計畫，可用 `--data-dir` 指定上述資料目錄。Linux 使用 inotify，macOS 使用 kqueue，桌面服務重啟後仍可持續等候同一資料目錄的新快照。通知可能合併，輸出反映讀取時最新的已提交狀態。一般對話的 Agent 可用 `desktop.plan_status` 讀取同一份欄位，範圍限於該對話的計畫。完整步驟成果與證據可從計畫報告查閱。[Linux inotify](https://man7.org/linux/man-pages/man7/inotify.7.html) · [Apple kqueue](https://developer.apple.com/library/archive/documentation/Darwin/Conceptual/FSEvents_ProgGuide/KernelQueues/KernelQueues.html)

用 `agenticos --plan-status 計畫識別碼 --steps` 查看每一步。摘要下方依序列出步驟編號、狀態、讀值數、標題、證據參照和檢查點參照，以定位字元分隔。省略 `--steps` 時保留原本的文字摘要。單一計畫的 JSON 和目前對話的 `desktop.plan_status` 都包含 `steps`，多筆列表維持精簡格式。

每一步會標示待執行（`pending`）、執行中（`in_progress`）、等待重試（`retrying`）、待回答（`question`）、暫停（`paused`）、完成（`completed`）或取消（`cancelled`）。取消後已完成的步驟仍保留完成狀態。清單不附成果和檢查點全文。使用 `agenticos --plan-evidence 參照值` 讀取 `reference` 對應的步驟，或以 `checkpoint_reference` 讀取特定版本的檢查點。追蹤單一計畫時，即使步驟編號未變，檢查點內容更新也會觸發新的 JSON 快照。

在有 Python 3 的隔離 Linux 容器內執行 `sh tests/agent_regression.sh /agenticos`，將最後一個參數換成待測執行檔路徑。這會依序測試計畫快照、資源調度、應用程式工具探索、UUID 時間與版本轉換、按需調用、進度回報、並行和取消。取消測試會建立模擬桌面的本機通訊端，請使用獨立的網路命名空間。

Linux 原生桌面的使用者帳號可執行 `agenticos --plan-control create '檢查開機後的網路服務' --json`。計畫會接到目前對話，沿用桌面語言。服務先儲存目標並回傳識別碼，再草擬步驟，供使用者核對後開始執行。可從標準輸入提供多行目標，例如 `agenticos --plan-control create --stdin --json < 目標.txt`。若建立結果尚未確認，用回報的識別碼執行 `create --id 計畫識別碼` 並提供相同目標，可取得既有計畫狀態。相同識別碼已用於不同目標時會拒絕建立。建立與執行分開的流程參考 NR-Intern 的計畫管理。

用 `agenticos --plan-control show 計畫識別碼` 可在桌面打開指定計畫的詳細頁。在計畫等待執行或已暫停時，可執行 `agenticos --plan-control feedback 計畫識別碼 '先核對資料來源'` 更新補充指示，或用 `--stdin` 讀入多行文字。目標與補充指示最多 4,096 個 UTF-8 位元組。同一計畫可接著用 `agenticos --plan-control pause|run|cancel 計畫識別碼 [--json]` 控制。`run` 可開始或接續執行，`resume` 也可用來接續。命令透過已解鎖的桌面送到共用計畫服務。暫停會保留已保存的檢查點與工具讀值。到期後才送達的要求會失效。用 `--plan-status` 可核對保存結果。

等待回覆時，`agenticos --plan-status 計畫識別碼 --json` 顯示 `question.id` 和 `question.options`。用 `agenticos --plan-control answer 計畫識別碼 問題識別碼 --choice 2 --json` 選第二個選項，或改用 `--stdin` 從標準輸入提供一行自訂回答，最多 2,048 個 UTF-8 位元組。服務核對計畫與當前問題，保存後會接續同一步驟。已回答的問題再次送出時會回報失效。若回合已用完，回答會先保存，計畫會維持暫停。

用 `agenticos --plan-control budget 計畫識別碼 40 --json` 調整待執行或已暫停計畫的回合上限。新上限介於 2 至 100 且須大於已使用回合數。回覆會包含已保存的 `round_limit`，可再用 `run` 接續。終端機和桌面共用同一份問題、答案和回合上限。

具備可量測驗收條件的步驟可先進入「驗證中」。模型需引用同一步驟在進入驗證後取得的成功讀值，才能將步驟標為完成。服務核對讀值編號、取得階段及執行結果，並拒絕引用驗證前、失敗、重複或不存在的讀值。驗收條件和驗證起點隨計畫存檔，重啟後可繼續查詢。完成的步驟會在工具證據頁標記使用過的讀值。這套流程參考 NR-Intern 的計畫驗證階段。

有明確數值或狀態的步驟可保存最多四項結構化驗收。每項指定唯讀主機工具、完整參數、工具輸出內的 JSON Pointer，以及比較條件。數值、布林值和字串可以用 `eq`（等於）或 `ne`（不等於）比對同型別的值。數值另支援 `gt`（大於）、`lt`（小於）、`gte`（大於等於）與 `lte`（小於等於）。例如要求根檔案系統至少有 1 GiB 可用，可核對 `filesystem_capacity_for_path` 的 `/bytes/available ≥ 1073741824`。計畫畫面可查看實際保存的條件。服務會核對相同工具與參數在本次驗證的最新讀值，全部條件達標且引用正確後才能完成。較早的成功值、缺欄位、未知值、型別不符與讀取失敗均無法通過。純文字條件仍由模型依引用的證據判讀。

例如要求「可用記憶體超過 2 GiB，且系統有直接回報可用容量」，可讓計畫以同一份 `memory_status` 報告核對兩項條件。剛好 2 GiB 不會通過 `gt`，若需求是「至少 2 GiB」則改用 `gte`。缺少估算標記時，`ne` 也不能當成符合條件。

```json
{
  "title": "核對可用記憶體",
  "verification": "可用容量超過 2 GiB 且不是估算值",
  "checks": [
    {"tool":{"name":"memory_status","arguments":{}},"pointer":"/available_bytes","operator":"gt","value":2147483648},
    {"tool":{"name":"memory_status","arguments":{}},"pointer":"/available_estimated","operator":"ne","value":true}
  ]
}
```

進入結構化驗證時，服務會立即排入已保存的唯讀查詢。多條條件使用相同工具與參數時會共用一筆讀值，不同查詢則沿用背景並行執行。驗證起點與待查詢清單會一起存檔，重啟可直接接續。手動暫停後繼續時，服務會補做本次驗證尚無讀值的查詢。步驟詳細頁顯示實測值、符合狀態與證據編號，模型取得同一份判定。首次取樣由服務派送，可省去一次模型回合。

背景平行查詢逐筆提交讀值。每次只複製目前計畫作為存檔候選，對話與工具紀錄沿用記憶體中的資料。服務以同一次原子存檔提交最後一筆讀值、整批結果及因此新增的通知。重傳相同讀值或逾期的舊執行結果不會再次寫入桌面快照。測試以 2 MiB 的對話確認查詢完成時沒有重新配置訊息內容，並驗證重啟接續與存檔失敗回復。此流程參考 NR-Intern 將工具結果寫入目前步驟的檢查點。

背景工作可用步驟編號、讀值編號與 UTF-8 位元組位置續讀原始資料。讀值編號 `0` 代表已完成的步驟成果，每頁最多 4 KiB。計畫會保存續讀位置，服務重啟後可從同一頁接續。此流程參考 NR-Intern 依模型回報縮減上下文並保留原始證據的做法。模擬模型拒絕原請求後，計畫上下文 JSON 由約 4.7 KB 降至 0.9 KB。重啟後逐位元組比對續讀內容，與原始資料相符。單一計畫最多 12 個步驟，預設可用 20 個模型回合。一般回合連續兩次失敗，或連續兩次取回相同證據時會暫停。

計畫詳細頁及匯出報告顯示已用回合與上限。使用者可在待執行或已暫停的計畫調整上限，最多 100 回合，且新上限須高於已用回合。達到上限時，先儲存新上限，再按「開始／繼續」。系統會保留原計畫的步驟、工具讀值與檢查點。計畫副本沿用設定的上限，從零開始計數。回合上限由使用者調整，模型收到同一份用量和上限。

## 建置與安裝

獨立 UEFI 核心使用 `rustup target add x86_64-unknown-uefi aarch64-unknown-uefi` 提供的目標。Linux 桌面的建置主機需要 Rust 1.97 以上、Cargo、cargo-zigbuild、X64 與 ARM64 的 Rust musl target、Zig、FFmpeg、HarfBuzz 的 `hb-subset`、Vulkan 標頭與 `glslangValidator`。建置 ARM64 桌面的 Android 原生助手還需要 `rustup target add armv7-unknown-linux-musleabi`。建置 P10 的驅動轉接程式時，請將 `ANDROID_NDK_HOME` 指向已安裝的 Android NDK。工具鏈與 WebKit 套件使用 Docker 或 OrbStack 建置。

```sh
./build.sh --linux ARM64
./scripts/package-linux-toolchain.sh ARM64
./scripts/package-linux-webview.sh ARM64 native
./scripts/package-linux-webview.sh ARM64 vm
./scripts/package-linux-network.sh ARM64
./scripts/package-linux-browser.sh ARM64
./scripts/package-linux-desktop.sh ARM64
```

重建 WebView 相容客體時，可將 `AGENTICOS_WEBVIEW_BOOT_ARCHIVE` 指向已驗章的同架構 `AgenticOS-WebView-VM-*.tar.gz`，沿用其中的核心與 initramfs。封裝器驗證架構與兩個開機檔案的 SHA-256，再以新版 WebKit 重做客體測試。ARM64 的 P10 相容路徑會繼續核對固定的基礎核心雜湊。

將參數換成 `X64` 即可建置相同功能的 X64 版本。標準桌面封裝於 `dist/AgenticOS-Linux-<架構>.tar.gz`，開發工具獨立封裝。解壓縮後，以系統權限執行 `./install-desktop`，在已安裝本專案 Linux 的 P10 則執行 `./install-desktop TB-X705F`。具備 WPE WebKit 2.54、EGL、GLES、libepoxy 和使用者命名空間的系統優先使用原生引擎。相容客體隨完整套件提供，可離線啟動。程式、字型與 SDK 安裝於系統目錄，大型工具鏈及虛擬客體放在 `/var/lib/agenticos-dev`。啟動入口為 `/opt/agenticos/agenticos --linux-desktop`，工作目錄為 `/opt/agenticos`。

Chrome 與 WebView 的唯讀系統映像以稀疏檔案保存。新版 APK 完成安裝或更新後，由桌面套件的觸發器核對映像的 SHA-256。整理程式回收全零區塊，核對副本後以原子更名提交。整理需要暫存副本的空間。空間不足時會保留原檔，可用系統權限執行 `/opt/agenticos/compact-system-images --installed` 重試。已稀疏化的 APK 映像會直接沿用。[APK 套件觸發器](https://manpages.opensuse.org/Tumbleweed/apk-tools/apk-package.5.en.html)

在兩種架構的隔離 Alpine 環境比較原 APK 解包和啟用觸發器的實際安裝，兩份映像合計占用在 ARM64 由 2,150.0 降至 1,588.3 MiB，在 x64 由 2,120.0 降至 1,637.8 MiB。四份安裝後的映像均通過套件校驗和唯讀 `e2fsck` 檢查。另已核對桌面 APK 安裝後整理既有映像、後續瀏覽器套件觸發及校驗失敗時保留原檔的行為。

手動安裝的各版本可共用內容與屬性相同的系統映像、客體核心、initramfs 與語音模型。要整理先前手動安裝的正式版本，可以系統權限執行以下指令。映像整理會核對原始套件的 SHA-256，保留每一版的回復路徑。若映像已稀疏化，可在第一個指令加上 `--share-only`，只檢查可共用的檔案。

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

## Agent 工作範本

[Agent 工作範本](apps/agent-workflows/README.md) 的套件 ID 為 `development.agent-workflows`。桌面比對完整內建套件後，才會把工作範本的 WebView 連到本機介面。只有已解鎖、可見且取得焦點的視窗能送出要求。切換到背景、鎖定或超過 45 秒會停止進行中的查詢。

介面以固定參數 `agenticos --local-tool --prompt-request` 啟動背景程序，標準輸入只收一筆帶 ID 的 JSON-RPC 請求。可用方法為 `prompts/list`、`prompts/get`、`agenticos/findPrompts`、`agenticos/checkPrompt` 與 `agenticos/runPrompt`。各字串欄位最多 32 KiB，整筆請求與回應分別以 256 KiB 為限。所有步驟先經本機目錄、權限與唯讀規則檢查。一般工具派送、任意命令與批次請求不在這個介面的範圍內。

檢查背景畫布回收情形時，先執行 `agenticos --local-tool --check-prompt render-memory`，再執行 `agenticos --local-tool --run-prompt render-memory`。結果保留 `desktop_render_performance` 和 `desktop_frame_report` 各自的取樣資料，避免把不同時間範圍的計數相加。

## Apple 桌面的 Agent 工具

原生 Responses 對話以 `0x8a` 訊框向 ARM64 客體的 `--apple-app-library` 查詢工具。每個桌面各自快取成功取得的清單。查詢失敗後等 60 秒再試，期間仍提供 `linux_uname`。每筆請求和回覆都以 UUID 配對，包含識別碼的文字各限 16 KiB，等候上限為 8 秒。關閉桌面時取消等待。

目前開放 `system_pressure`、`memory_status`、`calculate`、`calculate_integer`、`text_stats`、`text_diff`、`data_codec`、`data_checksums`、`timestamp_convert`、`convert_world_time`、`json_pointer`、`json_tools`、`table_query`、`uuid_inspect`、`regex_test`。這些工具共用本機 MCP 的參數規格與執行邏輯。此通道沒有檔案寫入、啟動應用程式或執行任意命令的權限。

在安裝 Zig 與 Apple 執行層 Python 相依套件的 Mac 上，執行 `python3 apple-app/Scripts/agent-tools-smoke.py <ARM64-Linux-agenticos>` 驗證工具通道。另以 `sh apple-app/Scripts/inference-budget-smoke.sh <llama.xcframework-絕對路徑>` 離線驗證 Swift 對話往返與推論資源調度。

## 讓 Agent 設計 App

Agent 可用 `design_app` 建立宣告式 App 或以 `build_native_app` 在本機使用 GCC、G++ 或 rustc 編譯 C17、C++20 和 Rust。安裝後在 Apps 頁開啟，原生 App 的「執行」動作讀取一行輸入並交回結果。建置及執行都使用唯讀工具鏈、私有掛載與網路命名空間，以及非特權 App 身分。系統 shell 可用 `agenticos-dev g++ --version` 和 `agenticos-dev cargo --version` 檢查開發環境。

在 Agent 編譯 App 期間按「停止」，或臨時對話到期時，服務會通知隔離啟動器回收編譯器及其子程序。取消時尚未發布的暫存工作目錄會清理，已註冊的套件與其資料會保留。桌面服務意外退出時，Linux 的父程序退出通知也會啟動同一個回收流程。

ARM64 原生 Linux 與 x64 QEMU 以測試編譯器驗證了正常建置與執行、取消建置、繼續執行原有版本，以及服務意外退出時回收編譯程序。

實機驗收涵蓋 C、C++ 與 Rust App 的編譯和執行。另一次從對話要求 Agent 建立平方計算 App，平板完成 C++ 設計、編譯和安裝，輸入 `13` 得到 `169`。

套件的選用 `view` 欄位可以是 `web` 或 `vulkan`。WebView 的 `html` 與 `script` 各有 12,000 位元組上限，文件以 `<script src="/app.js"></script>` 載入自己的程式。Vulkan 的 `vertices` 接受一至 128 個三角形，每個頂點依序提供 x、y、深度、紅、綠、藍。x、y 的範圍為 −1 至 1，其他分量為 0 至 1。[計算機套件](apps/calculator.aosapp) · [3D 檢視器套件](apps/solid.aosapp)

原生 App 可透過 C/C++ 的 `<agenticos.h>` 呼叫 `agenticos_present(view_json)`，Rust 可引入 `/usr/share/agenticos/agenticos.rs` 並呼叫 `present`。系統會驗證回傳內容，再交給目前 App 的視窗。

WebView 的端對端測試會送入 HTML、CSS 和 JavaScript，讀取中心像素，再送出點擊。通過時按鈕從綠色 `#339966` 變成藍色 `#174ca2`。安裝後可用一般使用者執行下列命令。

```sh
cc -std=c11 -O2 tests/webview_smoke.c -o /tmp/agenticos-webview-smoke
/tmp/agenticos-webview-smoke /usr/local/libexec/agenticos-webview-launch
```

若要逐像素檢查 WebKit 畫面傳輸，執行下列命令。測試透過 Canvas 產生六張 800 × 480 畫格，依序核對兩張完整畫格、單像素差分、恰好減半的色段、再次全幅更新及純色畫面。每次點擊後都會核對 RGB 值與封包長度。

```sh
/tmp/agenticos-webview-smoke --frame-cycle /usr/local/libexec/agenticos-webview-launch
```

若傳送完整原始畫格時通道寫不完，且剩餘內容至少為半張畫格，輸出會借用原始差分基底。傳輸中若遇上換頁、重新協商或閒置回收，輸出端接手這塊記憶體，直到寫完或關閉才釋放。剩餘內容不到一半時，只複製未送出的部分。可用 `tests/webview_egl_smoke.c` 的限流測試核對兩種基底回收時機。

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

1. **選擇主畫面。** 未設定外觀時，對話模式預設使用「流光字幕」。彩色光帶隨收音強度起伏，深色字幕卡顯示提問和答覆，麥克風與設定位於右下角。答覆支援 Markdown 和數學公式。用齒輪或左上系統選單可切換對話、Agent 與桌面模式，也可選「大字對話」或「經典光球」。系統會記住手動選擇的外觀。三種外觀共用當前的臨時對話。流光字幕與經典光球使用兩至三個色調，動畫目標為每秒 30 幀。繪圖服務支援時以 Vulkan 算光帶或光球，其他環境使用軟體取樣。Linux 桌面的左上系統選單可以開啟 Apps。
2. **設定 AI 供應商。** Linux 安裝精靈先建立本機管理員帳號，供 SSH 與桌面解鎖使用。要啟用 Agent，請至「系統設定 → 連線 → AI 供應商」。在 UEFI 桌面按 F4，或切到助理模式後選擇登入。已設定裝置 API 的安裝版本會沿用現有的模型。使用 ChatGPT 登入時，依照主機瀏覽器指示授權。 [官方登入與適用範圍](https://developers.openai.com/siwc/quickstart) · [官方 Responses 合約](https://developers.openai.com/siwc/token-sharing-open-source/models-and-inference)
3. **使用語音。** 開機時麥克風關閉。點麥克風或按 F3 才開始收音，結束時即關閉收音路由。收音強度會影響流光字幕的光帶、大字對話的聲波與經典光球的彩霧。說完停頓約 1.3 秒，或再點一次麥克風，即會結束收音。每次最多 60 秒。Vosk 在裝置端辨識，OpenCC 將中文轉成繁體，文字會直接交給 Agent。完整答覆會顯示在畫面上，可用觸控、滾輪或方向鍵捲動。平板依系統語言在本機合成並播放。流光字幕的字幕卡和大字對話底部的喇叭可停止朗讀或重播目前答覆。開始下一次收音或切換桌面模式會停止朗讀。Linux 左上角系統選單依序列出「傳統桌面」、「對話模式」、「助理模式」，目前模式旁會顯示勾號。對話模式也可用底部的設定按鈕切換，桌面保留該區給訊息輸入與送出。可在同一段臨時對話繼續追問。點對話框內的垃圾桶會停止朗讀、清除這段對話，下一次提問從空白上下文開始。臨時對話只存在記憶體，助理模式的對話紀錄不會列出。從建立起滿 30 分鐘便清除，重新啟動服務也會清除。助理模式保有原有紀錄、鍵盤輸入，以及先確認語音草稿再送出的操作。
4. **管理 App。** 「應用程式」頁可安裝、開啟和卸載套件，也可匯入 `.aosapp`。內建程式庫提供計數器與記事本。卸載會移除執行資格，重新安裝後可沿用原有資料。
5. **請 Agent 設計 App。** 例如「幫我設計並安裝喝水計數器，每次加 250 毫升，也要能歸零」。Agent 透過 `design_app` 產生套件、驗證結構並保存，再依要求呼叫 `install_app`。App 會出現在同一個應用程式庫中。

### 從文字主控台啟用 SSH

若 x64 主機重開後直接回到 BIOS，可使用含救援選單的 FAT32 安裝 USB。使用專案建置的標準 ISO 和含 Alpine 套件庫的完整離線來源 ISO，執行 `scripts/prepare-linux-usb.sh 標準.iso 離線來源.iso 輸出目錄`，將整個目錄的內容複製到 FAT32 分割區根目錄（含隱藏檔）。韌體從 USB 的 `EFI/BOOT/BOOTX64.EFI` 開機。

- **修復現有安裝**。選第一項 **Repair AgenticOS boot and SSH**，在 `localhost login:` 輸入 `root`。救援程式會依安裝系統的 `fstab` 找到同一顆磁碟的 EFI 分割區，顯示型號、序號及系統版本。確認後會在 EFI 分割區安裝廠商開機檔並將其加入持久開機順位。選擇啟用 SSH 時，請在主機設定 `mars` 密碼，記下最後顯示的 ED25519 主機指紋。輸入 `poweroff`，待關機後拔除 USB，再開機。
- **從 USB 安裝**。空白磁碟選 **Install AgenticOS**。已經裝有 AgenticOS 的系統碟可選 **Reinstall existing AgenticOS**，核對磁碟後，須輸入畫面指定的完整序號確認清除，才會進入圖形精靈。重新安裝後可由第一項為新系統設定 SSH。

使用 GRUB 的已安裝 Linux 桌面若無法透過快捷鍵切到文字主控台，可在開機選單選取 Linux 項目，按 `e`，在以 `linux` 開頭的那一行末尾加上空格及 `noinit=agenticos`，再按 `Ctrl+X`。OpenRC 會略過這一次的桌面啟動，螢幕會顯示文字登入提示。下次照常開機即可回到桌面。

在實體主控台登入 `root`。初次設定時，用 `passwd` 設定本機管理密碼，並用 `adduser 帳號名稱` 建立遠端登入用的一般帳號。已安裝 OpenSSH 伺服器的系統可執行以下指令啟用服務、設定開機自動啟動，並顯示供用戶端比對的主機指紋。

```sh
rc-service sshd start && rc-update add sshd default
ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub
```

### 列印中心

可從左上系統選單、快速啟動或「系統設定 → 裝置」開啟「列印中心」。在「印表機」查看預設印表機與狀態，選取佇列後用資料夾圖示挑選 PDF、文字、PNG、JPEG 或 PostScript，再確認送印。「列印工作」顯示目前桌面帳號的待處理工作，可選取並確認取消。送印、查詢與取消在背景執行。F5 重新整理，F6 切換分頁。若無法確認送印結果，可先重新整理佇列核對。實際可列印的格式取決於伺服器與印表機驅動。[macOS 列印中心](https://support.apple.com/en-ie/guide/mac-help/mchl33bd189d/27/mac/27) · [CUPS 文件格式及命令](https://www.cups.org/doc/options.html)

在 Alpine 安裝 `cups-client` 後可使用已設定的 CUPS 伺服器。若由本機提供服務，另外安裝 `cups`，並由系統管理員在 CUPS 設定印表機。終端機可用標準的 `lpstat`、`lp` 和 `cancel`，或用 `agenticos --print list --json`、`agenticos --print submit 印表機 絕對路徑`、`agenticos --print cancel 工作編號`。Agent 工具 `cli.print_queue` 可讀取桌面帳號的佇列快照，回傳印表機名稱、狀態、工作編號和大小。[Alpine CUPS 套件](https://pkgs.alpinelinux.org/package/v3.24/main/aarch64/cups-libs) · [CUPS lpstat](https://openprinting.github.io/cups/doc/man-lpstat.html) · [CUPS cancel](https://openprinting.github.io/cups/doc/man-cancel.html)

「列印紀錄」可點選結果分類，或按 Tab 移到分類列後用左右鍵切換。右側數字顯示符合筆數與取樣筆數，重新整理會保留分類和仍在清單內的工作。「需處理」包含警告、錯誤與中止。「其他」包含結果未知和已交付裝置，這兩種情況都尚未確認印出。

終端機執行 `agenticos --print history --filter attention --json`，或呼叫唯讀的 `cli.print_history_filter` 並指定 `filter`。可用值為 `all`、`completed`、`attention`、`cancelled`、`other`。`counts` 統計篩選前的各組筆數，`jobs` 只列符合的工作。`more_jobs` 表示還有更早的工作未納入這次取樣。

「列印紀錄」在開啟分頁時查詢 CUPS 為目前帳號保留的最近 96 筆工作，顯示工作編號、大小、列印服務回報的完成時間及結果。結果包含完成、警告、錯誤、取消、中止及已交付裝置。詳細結果缺漏時，會透過本機 CUPS socket 補查工作狀態。服務仍無法提供結果時會顯示未知。終端機可用 `agenticos --print history --json`，Agent 可用唯讀的 `cli.print_history`。紀錄的保存期限由 CUPS 伺服器管理。[CUPS 查詢實作](https://raw.githubusercontent.com/OpenPrinting/cups/v2.4.16/systemv/lpstat.c) · [IPP 工作狀態](https://www.rfc-editor.org/rfc/rfc8011.html#section-5.3.8)

在檔案管理員選取支援的檔案，可按 Ctrl+P、Command+P 或在右鍵選單按「列印」。在快速預覽時也可用快捷鍵列印該檔案。原生文字編輯器可按同一快捷鍵或點工具列的印表機圖示，開啟列印中心並擷取當下文字，包括未儲存的修改。回到編輯器修改時，可重新按快捷鍵更新待列印的內容。終端機可用 `agenticos --print open 路徑` 預選文件，或省略路徑只開啟列印中心。列印中心會顯示所選文件與印表機，使用者確認後才派送工作。鎖定畫面會清除待確認的文件。 [Windows 鍵盤操作](https://learn.microsoft.com/en-us/windows/apps/design/input/keyboard-interactions) · [macOS 列印快捷鍵](https://support.apple.com/en-ie/102650)

### YourDesk 遠端桌面

「應用程式 → 工具程式」提供三個獨立入口。YourDesk 以原生配對和 WebRTC 連線及分享桌面。VNC Viewer 以標準 RFB 連接 VNC 伺服器。VNC 螢幕共享保留原有的畫面分享和鍵鼠控制，接受標準 VNC Viewer 連入。各入口使用自己的連線程序，共用桌面端的繪圖與輸入元件。

在「應用程式 → 工具程式」開啟 YourDesk，使用裝置 ID 或 IP 連線。直連預設使用 TCP `47823`，可指定 `IP:連接埠` 或 `[IPv6]:連接埠`。Windows 和 macOS 可從 [YourDesk 開源專案](https://github.com/VaderChen/YourDesk) 安裝原生程式，與 AgenticOS 互連。

被控端須先設定預設密碼，再開啟常駐共享。共享設定會記住 ID 配對或 IP 直連模式。斷線時會釋放按住的鍵和滑鼠按鈕。畫面依雙方能力選用 HEVC、H.264 或 JPEG。

鍵盤沿用原生 YourDesk 的 `keyboard-capabilities` 和 `raw-key`。AgenticOS 將 Linux 實體鍵轉為上游支援的 PC 掃描碼，由上游處理跨平台修飾鍵。未宣告實體鍵支援的對端沿用一般按鍵事件。桌面鎖定時停止同步剪貼簿，控制端僅觀看時也不讀寫本機剪貼簿。

雙向文字同步沿用原生 `clipboard-capabilities` 和 `clipboard-text`，每筆最多 16 KiB UTF-8。連線時記錄剪貼簿版本，之後傳送新複製的文字。控制端按 Ctrl+V 或 Shift+Insert 時先送文字再送按鍵。這條通道不含圖檔和目錄。桌面和連線引擎會先確認彼此支援文字傳輸，升級時請一併更新兩者。

YourDesk 連線引擎可依目標架構建置。將產出的目錄移至 AgenticOS，再由管理員執行其中的 `install`。建置目錄包含對應的 YourDesk 原始提交和授權。

系統缺少機器識別碼時，YourDesk 安裝程式會沿用既有的 D-Bus 識別碼，或建立這台裝置專用的 `/etc/machine-id`，供直連主機首次建立 TLS 憑證使用。[Linux machine-id 格式](https://www.freedesktop.org/software/systemd/man/latest/machine-id.html)

```sh
scripts/build-yourdesk-peer.sh ARM64 /path/to/YourDesk
# 在 AgenticOS 上以管理員執行建置產物的安裝程式
sudo sh dist/yourdesk-ARM64/install
```

### VNC 螢幕共享

在 AgenticOS 開啟「應用程式 → 工具程式 → VNC 螢幕共享」，按「開始共享」並複製 Socket 路徑。從另一台裝置以本機管理員帳號登入 SSH，把本機連接埠轉送到指定的 Socket。將範例中的路徑、帳號與位址換成實際值，再用標準 VNC Viewer 連線。

```sh
ssh -o ExitOnForwardFailure=yes -N -L 127.0.0.1:5901:/run/agenticos-vnc-share/session.XXXXXX/console.sock user@agenticos-host
vncviewer 127.0.0.1::5901
```

標準 VNC Viewer 連到客戶端的 `127.0.0.1:5901` 後，可查看目前桌面並操作鍵盤、滑鼠及滾輪。主機端由 SSH 驗證身分與加密傳輸。共享服務每次接受一個 Viewer，狀態列圖示可回到共享視窗。關閉視窗、鎖定或關閉螢幕時會中斷共享。VNC 使用 RFB 3.3／3.7／3.8 的真彩色 Raw 畫面與增量更新。[RFB 規格](https://datatracker.ietf.org/doc/html/rfc6143) · [TigerVNC 連線方式](https://tigervnc.org/doc/vncviewer.html)

桌面把合成後的面板更新交給 VNC 共享程序，涵蓋 Vulkan 與軟體輸出的局部畫面、螢幕旋轉和放大鏡。程序合併更新區塊後依 Viewer 要求的範圍輸出。首次擷取及更新範圍超過半屏時擷取整張畫面。

### VNC Viewer

從「應用程式 → 工具程式」開啟 VNC Viewer，輸入主機名稱或 IP。省略連接埠時使用 `5900`，也可輸入 `主機:連接埠` 或 `[IPv6]:連接埠`。按下連線圖示後可在視窗內操作遠端鍵盤、滑鼠、觸控和滾輪。中斷圖示及關閉視窗會結束連線。

支援 RFB 3.3／3.7／3.8、Raw、CopyRect 與遠端解析度切換，最高 4096 × 2160。標準 VNC 密碼只使用前 8 個位元組，畫面與輸入可經 SSH 通道加密。透過通道連到 `127.0.0.1:5901` 等回送位址時，支援伺服器的 `None` 驗證。密碼僅經本機桌面通道傳給一般帳號的工作程序。工作程序負責網路收發，原生桌面使用既有圖層呈現畫面。[RFB 規格](https://datatracker.ietf.org/doc/html/rfc6143)

### 觸控板

Linux 原生桌面依 evdev 裝置屬性辨識觸控板。觸控板會以相對位移移動可見指標，觸控螢幕仍以絕對位置操作。支援單指輕點、實體按鍵與拖曳、兩指上下捲動和兩指輕點叫出右鍵選單。Clickpad 也可放著兩指按下右鍵。滑動速度和捲動方向沿用「系統設定」的滑鼠選項。核心有標記掌觸時，桌面會排除該接觸點。

在「系統設定 → 語言與輸入 → 觸控板」可分別關閉單指輕點與兩指右鍵，打字防誤觸預設關閉。開啟後，在實體鍵盤文字輸入的 350 毫秒內碰到觸控板，該次接觸會暫停移動、輕點、捲動及桌面手勢，直到手指離開。實體按鍵和按住拖曳仍可操作。設定會在重新啟動後保留，也可在觸控板拔除時修改。[macOS 觸控式軌跡板設定](https://support.apple.com/guide/mac-help/change-trackpad-settings-mchlp1226/mac) · [libinput 打字防誤觸](https://wayland.freedesktop.org/libinput/doc/latest/palm-detection.html#disable-while-typing)

以三指或四指同向滑動可管理桌面。向左切到下一個虛擬桌面，向右回到上一個，向上開啟虛擬桌面選單，向下切換顯示桌面。每次接觸只觸發一次。接觸中偵測到掌觸、按下觸控板或換指時，會取消尚未觸發的手勢。此功能預設開啟，適用於能逐指回報三點以上座標的觸控板。[Apple 多點觸控手勢](https://support.apple.com/en-la/102482) · [Windows 觸控板手勢](https://support.microsoft.com/en-us/windows/hardware/input-devices/touch-gestures-for-windows)

終端機可執行 `agenticos --settings touchpad` 開啟設定頁，或用 `agenticos --touchpad --json` 查詢手勢開關、偵測到的觸控板數量及其中支援桌面手勢的數量。用 `agenticos --touchpad workspace-swipe off` 可關閉桌面手勢。其他選項包括 `tap off`、`secondary off` 和 `typing-guard on`，`reset` 可恢復預設值。Agent 可透過唯讀工具 `cli.desktop_touchpad_settings` 取得同樣的資訊。

x64 與 ARM64 安裝版在裝置初始化後啟用 evdev。Linux LTS 核心依硬體載入對應的 HID、I²C 或 PS/2 驅動。支援多點槽的裝置可回報每個手指的位置與掌觸。能回報手指數的單點相容裝置也可使用兩指捲動。事件遺失時，桌面會重新讀取手指及按鍵狀態，並忽略該次手勢直到手指和按鍵放開。[Linux evdev 裝置屬性](https://docs.kernel.org/input/event-codes.html) · [Linux 多點觸控通訊協定](https://docs.kernel.org/input/multi-touch-protocol.html)

### 鍵盤與語言

Linux 桌面會按對話保存輸入框中尚未送出的文字，切換對話或重新啟動後可接著編輯。每份草稿最多 2 KiB。編輯時約每 750 毫秒檢查一次，有變更才儲存，切換對話時會先儲存目前內容。服務確認送出或刪除對話時會清除對應草稿。草稿只保存在本機桌面服務的私人資料目錄，送出前不會進入模型請求、對話搜尋或匯出。

助理模式中，你送出的訊息靠右，Agent 回覆靠左。桌面對話與簡易模式的臨時對話都預設使用目前的系統語言回覆。若系統設為繁體中文，輸入「hello」也會收到繁體中文回答。要讓某一則回覆使用其他語言，可以在該次訊息中明確指定，例如「請用英文回答」。語音辨識預設跟隨系統語言。在狀態列點選聲波圖示，可以固定使用另一種辨識語言，也可以切回「跟隨系統語言」。

在助理模式選取已保存的對話，按右上方的「匯出對話」，可將完整訊息存成 Markdown。完成後點資料夾圖示，檔案管理員會開啟桌面帳號的 `Documents/AgenticOS Reports`。每次匯出會建立一份新檔案。檔案包含對話標題、使用者訊息與助理回覆，範圍限於所選對話的可見訊息。

本地對話視窗標題會顯示「本地對話 · 標準模式」或「本地對話 · 自由發揮」。在「AI 供應商」切換成功後，桌面會向工作階段讀回設定，更新標題並保留目前對話與草稿。模型選單沿用原來的名稱。

在助理模式，點每則訊息下方的複製按鈕可保留草稿並複製該則原文。在輸入框送出 `/copy` 會在本機複製目前頁面最近一則已完成的助理回覆，保留原始 Markdown。回覆超過 16 KiB 的剪貼簿容量時會保留原剪貼簿內容，可用「匯出對話」取得全文。[Codex 原始碼](https://github.com/openai/codex/blob/main/codex-rs/tui/src/slash_command.rs)

命令列可執行 `agenticos --conversation-export --list` 列出對話識別碼、訊息數與標題。用 `--current` 或對話識別碼匯出一段對話。加上 `--json` 會輸出結構化資料。命令列讀取已提交的存檔，可在桌面運作時執行。標準安裝的存檔由系統服務持有，管理者可用下列指令匯出目前對話。

```sh
sudo /opt/agenticos/agenticos --conversation-export --current /var/lib/agenticos-dev/home/.local/share/agenticos > conversation.md
```

等待回覆時，助理模式的送出鈕會切換成「停止回覆」，也可按 Esc。桌面收到主機的回覆確認後會將原提問納入對話，停止後可繼續回覆。簡易模式把麥克風圖示切換為方形停止鈕，會中止當前回覆。點對話區的清除圖示會一併清除臨時對話。

一般桌面回覆進行中，可在輸入框填寫文字，按「補充指示」或 Enter 送出。主機會核對目前回覆的識別碼，停止舊的嘗試，將補充指示與已取得的工具結果保存後接續同一則請求。回覆結束時尚未確認的補充文字會留在輸入框。接續時會重新發出模型請求，原提問與新增的指示皆可在對話中查閱。回合核對參考 Codex App Server 的 `turn/steer`。[Codex App Server](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md)

一般桌面對話中，Agent 遇到需要使用者決定的事項，可用 `desktop.ask_user` 開啟「Agent 詢問」。可選擇最多四個項目之一，也可輸入自訂回答。方向鍵選取項目，Enter 送出，「略過」讓同一輪繼續。等待上限為兩分鐘，逾時會回傳尚未回答。送出的資料只適用於當下的問題，已過期的識別碼或重複送出會忽略。回答會記在該輪工具紀錄，原本的聊天草稿會保留。此流程參考 NR-Intern 的 `ask_user`。

桌面對話最後一則是因停止或中斷而保存的提問時，可在輸入框上方按「繼續回覆」。Agent 會沿用原問題，先取得同一提問最多八筆工具紀錄的狀態與參照。結果未知、失敗和未派送的操作優先，其餘位置顯示最近的完成結果。較早的失敗若已由後續相同操作解決，仍可在歷史查閱。摘要只帶入執行狀態及參照，Agent 可依序查閱其他紀錄或各自的原始結果。若中斷時「Agent 詢問」仍在等待，繼續回覆會以相同題目與選項重新開啟視窗，使用新識別碼，並重新計算兩分鐘的等待時間。最近一次已保存的決定會直接交給模型。每次嘗試有各自的工具紀錄，對話只顯示一次原提問，輸入框內的新草稿也會保留。

中斷後直接送出新訊息時，Harness 會標記先前未完成的提問，讓 Agent 依最新訊息決定是否延續。即使先前還沒執行工具，也會標記中斷。若有可查閱的結果，會附上最多八筆狀態及參照，優先列出結果未知與尚待處理的操作。需要查證時，可用 `interrupted:0` 查連續中斷的提問及其各次嘗試，或加上 `outcome_unknown:` 等狀態篩選。新提問的 `turn:0` 仍指向本次回答。自動摘要省略憑證金庫紀錄，模型上下文超限時會移除摘要，保留區分新提問與先前中斷的提示。[Codex 中斷事件](https://github.com/openai/codex/blob/main/codex-rs/core/src/context/turn_aborted.rs)

一般及臨時對話中，若模型正常結束但只產生思考內容或空白，且該回合沒有工具呼叫，畫面會顯示正在重試。Agent 依照 NR-Intern 的做法，在同一次回答內最多補問模型一次，沿用原提問及已取得的工具證據。前次空白草稿會清除。模型再次交回空白時，畫面顯示「模型未產生回答」。停止對話或臨時對話到期時會結束這次嘗試。

一般桌面對話中斷後，最後一則待接續的提問下方可顯示「未完成的回覆」。服務會保存第一段可見文字，收到新文字時約每秒更新一份最多 12 KiB 的片段，並在正常停止時保存最後的進度。透過桌面或 `agenticos --reply-resume` 接續同一提問時，模型會收到原提問、正式對話與工具紀錄，以及最多 2 KiB 的未驗證草稿引文。草稿上限依模型的對話容量縮減，並計入 JSON 跳脫開銷。模型根據工具紀錄核對進度，再提供完整回覆。上下文超限重試時會捨棄引文。回覆完成、保存另一則提問或保存補充指示後會清除舊片段。臨時對話維持記憶體保存。要在終端一併匯出片段，使用 `agenticos --conversation-export --include-incomplete --current`，加上 `--json` 時會放在獨立的 `incomplete_reply` 欄位。

在已解鎖的 Linux 桌面，執行 `agenticos --reply-resume` 就能接續目前選取的對話。腳本可明確提供 `agenticos --reply-resume 對話識別碼 上次執行識別碼 --json`，讓服務核對原提問和嘗試是否仍相符。服務保存新嘗試後回傳新的執行識別碼，回覆仍顯示在桌面，先前的工具結果可從原提問的工具紀錄查閱。有先前結果時，Agent 可用 `turn:0` 在原提問及其各次嘗試中搜尋文字或 JSON 欄位，再依結果參照讀取原始輸出。若原回覆已完成、已另有新嘗試或目前對話已切換，明確指定的要求會失效。

`agenticos --reply-status --json` 可查閱已保存的待接續回覆與目前的對話識別碼。`resumable` 表示可以接續。`journalled` 表示已有一次嘗試記錄在存檔中，可能仍在運作，也可能正在等候服務復原。臨時對話維持記憶體保存。

`agenticos --reply-history --json` 顯示目前對話最近 12 次回覆嘗試，可用 `--thread` 改查其他對話。用 `agenticos --reply-history --run 執行識別碼 --wait 30 --json` 等待已保存的嘗試到達完成、停止、失敗、保存補充指示或復原。逾時會輸出最後可查的紀錄並回傳非零結束碼。每筆紀錄包含 `run_id`、上次嘗試的 `previous_run_id`、原提問索引、狀態，以及可取得的時間資料。每個對話保留最近 96 次已結束的嘗試。待接續回覆會在桌面顯示上次的結果。 [Codex App Server](https://developers.openai.com/codex/app-server)

助理模式中，待接續回覆的「查看此提問的工具紀錄」圖示會開啟該則提問的歷次執行紀錄，包含成功、失敗、未派送和結果未知的工具。可先核對證據再繼續回覆，已移出待接續清單的提問也可查看。終端機從 `--reply-status --json` 取得 `thread_id` 與 `question_index` 後，可用 `agenticos --tool-log --thread 對話識別碼 --question 訊息索引 --json` 查同一則提問。提問尚未提交到對話或舊存檔缺少關聯時，`question_index` 會是 `null`。查詢正在執行的新提問可用 `--latest-question`。

在「搜尋對話」按 Shift+F3 或點暫停圖示，能依標題與最後一則提問搜尋已移出待接續清單的回覆。選取後只開啟原對話，按「加回待接續清單」才恢復待接續狀態。執行 `agenticos --conversation-search --parked --json` 列出結果，或執行 `agenticos --conversation-search 磁碟 --parked --json` 限定關鍵字。用結果的 `id` 和 `parked_run_id` 呼叫 `agenticos --reply-queue restore 對話識別碼 執行識別碼 --json`。已封存對話不列入。

在「搜尋對話」按 F3 或點篩選圖示，即可搜尋待接續的提問或對話標題。選取結果會回到該對話的最新訊息，再由使用者按「繼續回覆」。終端機可執行 `agenticos --conversation-search --resumable --json` 列出結果，或用 `agenticos --conversation-search '關鍵字' --resumable --json` 縮小範圍。輸出附上 `resume_run_id` 與原提問的查閱位置，續頁沿用 `--cursor`。篩選在服務端執行，參考 NR-Intern 依工作狀態查詢紀錄的做法。

在已解鎖的桌面，將搜尋結果的 `id` 與 `resume_run_id` 傳給 `agenticos --reply-resume --open 對話識別碼 上次執行識別碼 --json`，可開啟該對話並接續回覆。服務會核對兩個識別碼和目前的待接續狀態。過期要求會保留當前畫面和草稿。接續成功後，回應中的 `run_id` 可供 `--reply-live` 查核或搭配 `--reply-stop` 使用。新的嘗試保留原提問與歷次工具紀錄，參考 NR-Intern 以原執行識別碼建立重試的做法。

若想暫時移出待接續清單，可在「繼續回覆」左側點封存圖示。提問、未完成回覆片段及工具紀錄仍可在原對話查閱，Agent 也會停止在後續提問自動附帶這次中斷的工具摘要。回到原對話，點「加回待接續清單」即可再次接續。終端機可用 `agenticos --reply-queue park 對話識別碼 執行識別碼 --json`，或用 `restore` 加回。用 `agenticos --reply-status --parked --json` 查閱已移出的回覆。若該對話已有新的提問或嘗試，舊識別碼會失效。這個流程沿用 NR-Intern 依執行識別碼區分終止狀態與後續重試的方式。

在已解鎖的 Linux 桌面，`agenticos --reply-live --json` 可查目前實際進行的前景回覆、已經過的毫秒數及仍在執行的工具。臨時對話的 `thread_id` 為 `null`。用 `agenticos --reply-stop 執行識別碼 --json` 可停止這次嘗試。回傳 `stop_requested` 表示桌面已送出要求，可再次查詢確認狀態。前景回覆結束後，已儲存的提問可用 `--reply-status` 查看是否能接續。回覆已切換時，舊識別碼無法停止新的嘗試。

前景回覆期間，可點助理輸入欄的時鐘圖示或按 `Ctrl+Shift+Enter`，將草稿排為下一則獨立提問。桌面確認寫入磁碟後才清除相符的草稿，並顯示下一則預覽與待送數量。點數量可查看目前對話的佇列，選取提問後可編輯、往前或往後移動，以及移除。編輯支援多行文字，按 `Ctrl+S` 儲存。管理視窗開啟時暫緩自動送出。關閉後，已解鎖且開啟原對話的桌面會依照佇列順序接續。中斷的回覆可先接續，待送提問會保留。此操作參考 Codex 的後續提問預覽與編輯入口。[Codex 開源介面](https://github.com/openai/codex/blob/main/codex-rs/tui/src/bottom_pane/pending_input_preview.rs)

CLI 可用 `agenticos --reply-followup enqueue 對話識別碼 目前執行識別碼 --stdin --json < 提問.txt` 排入提問。用 `--reply-followup list --json` 查詢已儲存項目的 `run_id` 與 `revision`。把兩個值傳給 `--reply-followup edit 執行識別碼 版本碼 --stdin < 修訂.txt` 可更新內容。若另一個操作已修改該提問，儲存會回報衝突並保留先前已存的版本。用 `--reply-followup move 執行識別碼 before|after 參照識別碼` 可調整同一對話的順序，用 `--reply-followup cancel 執行識別碼` 可移除。開始回覆時會沿用排入時回傳的 `run_id`，可用 `--reply-history --run` 查詢結果。每個帳號可排入八則，每則最多 2,048 個 UTF-8 位元組。

桌面 Agent 左側每筆對話的「⋯」可重新命名或刪除該筆對話。刪除前會顯示確認畫面。右鍵點選對話列可開啟完整選單，依站台能力提供釘選、已讀狀態、封存與上下文管理。

桌面模型清單更新時保留仍可用的手選對談模型及支援的思維強度。連續生圖沿用尺寸與可用的生成模型，不沿用上一張的原圖、種子或人臉範圍。對話氣泡只顯示圖片描述，逐則複製也使用顯示文字。桌面 Agent 收齊縮圖後，以當前語言顯示生成或修改完成的提示。點選縮圖可開啟原圖。桌面將既有 160 × 160 的 RGB 預覽分段縮至 128 × 128，保留原始對話記錄、MCP 和磁碟快取格式。

桌面 Agent 與 Web 共用輸入區配置。對談時，兩行文字框下方左側為模式及「＋」，右側為思維強度及「送出」。圖片生成時，尺寸移到文字框右上方，左側顯示操作說明或原圖檔名。桌面語音輸入位於頁首。螢幕較窄時會縮短標籤。

在「對談」模式，點「＋」或貼上檔案可加入一個非空、可讀取且不超過 8 MiB 的檔案。可按檔名右側的 × 移除。附件隨對話草稿保存，送出前會再次檢查。送給 Agent 的訊息沿用 Web 的 `[附件]` 路徑格式，文字、分隔符和路徑合計上限為 2048 位元組。從「檔案」選取或複製時會引用本機路徑，請讓來源裝置保持連線。能否讀取檔案內容取決於該站台的工具與檔案權限。

在已安裝本機圖像引擎和權重的 Linux 桌面，從助理新對話點「文生圖」即可輸入描述。點「圖生圖」或按 `Alt+Shift+I` 可直接選原圖。在「圖片生成」模式，也可點「＋」或按 `Ctrl+V` 加入 PNG、JPEG 或 WebP。輸入區只顯示描述，按原圖旁的 × 可保留描述、種子及相容的尺寸與模型，移除改圖專用設定。一般附件若為支援的圖片，也能直接切換至圖片生成作為原圖。

截圖、繪圖程式或瀏覽器複製到 AgenticOS 剪貼簿的 PNG，會在 `conversation-drafts` 下依對話分開存放。每次貼上都建立獨立檔案，目錄權限為 0700，檔案為 0600。桌面收到刪除對話通知時會清理該對話的貼圖副本，使用者從「檔案」選取或複製的原檔會保留。

點較早一張縮圖旁的改圖按鈕，就能用那張圖重新創作。點縮圖本身則開啟原檔。選圖後，輸入欄會保留修改描述並填上原圖路徑，確認後再送出。若取消選圖、切換到別的對話或路徑放不進草稿，原有文字不會被替換。

圖生圖草稿會在上方工具列空間足夠時顯示重繪強度。預設為 65%，點按百分比可循環切換 25%、45%、65%、80%、95%。數值愈高，模型通常有愈大的改動空間。想保留原圖細節可先試 25%，想改變整體風格可先試 80%。實際效果依模型而異。

也可在描述前輸入 `--strength 72%`，支援 10% 至 95% 的整數。指定原圖時，強度放在路徑後方。切換原圖會保留強度和描述。省略強度時使用預設值。從 CLI 以 `--reply-send` 送出相同文字，也能使用這個選項。

也可直接輸入下列指令。檔名含有雙引號時，手動輸入兩個連續的雙引號即可表示一個雙引號。

| 操作 | 提問範例 |
| --- | --- |
| 產生新圖 | `文生圖：窗邊白桌上的紅色陶瓷茶壺` |
| 指定種子產生新圖 | `文生圖：--seed 12345 窗邊白桌上的紅色陶瓷茶壺` |
| 修改同一段對話最近產生的圖片 | `圖生圖：保留茶壺構圖，改成藍色` |
| 提高重繪強度 | `圖生圖：--strength 80% 改成水彩風格` |
| 從倒數第二張圖繼續修改 | `圖生圖：@2 --size auto 把天空改成晚霞` |
| 沿用最近一張圖的種子產生新圖 | `/image --seed @1 清晨的山景` |
| 指定原圖並保留較多細節 | `/edit-image "/home/agenticos/Pictures/我的照片.png" --strength 25% 調成暖色` |
| 指定其他原圖 | `/edit-image "/home/agenticos/Pictures/我的照片.png" 改成水彩畫` |

圖片編號依送出時的對話內容倒數，`@1` 是最近一張，`@2` 是倒數第二張。一般文字和失敗的請求不計入。原圖與種子可以分開指定，例如 `/edit-image @2 --seed @1 --strength 45% 畫成水彩`。找不到指定圖片或該回覆未記錄所需種子時，系統會提示原因並停止這次生成。要在多次生成時固定同一張原圖和種子，請使用完整路徑及數字種子。

要比較不同提示或重繪強度，可在描述前加上 `--seed 12345`。種子接受 0 到 2147483647 的整數，省略時每次請求隨機選一次。回覆會顯示實際種子，重試或切換後端時沿用同一數值。若要比較改圖結果，請固定原圖路徑，例如 `圖生圖："/home/agenticos/Pictures/我的照片.png" --seed 12345 --strength 45% 調成暖色`。種子和強度的順序可互換。不同模型、裝置或引擎版本使用同一種子也可能產生不同結果。

`/image` 和 `/edit-image` 也可搭配英文提示。每次生成一張 PNG，預設為 512 × 512，存入桌面帳號的 `~/Pictures/AgenticOS/`，點對話中的縮圖可開啟原檔。原圖支援 32 MiB 以內的 PNG、JPEG 和 WebP，非正方形會等比例縮放並置中裁切。對話保留檔案路徑與縮圖。移動原圖後，請用新的絕對路徑指定來源。

Session 直接使用已選的 Qwen-Image 或 Z-Image 設定啟動 sd-cli，不需登入文字供應商。模型和圖片留在本機。每個桌面帳號一次處理一張，這條路徑不共用 Strata 的常駐權重或推論佇列。若引擎列出 CPU 但看不到指定的 CUDA 或 Vulkan 裝置，會改用 CPU。回覆列出實際選用的後端。執行中的文字引擎不會自動卸載，記憶體不足時應先釋放其他工作。

離線回歸測試可執行 `python3 tests/mcp_image_smoke.py "$AGENTICOS_BIN" linux/arm64 "$SESSION_TEST"`。第一個參數是 Linux 版 agenticos，第三個參數是同架構的 `cargo test --lib --no-run` 測試執行檔。x64 請用 `linux/amd64`。需備妥 Docker 的 `alpine:3.24.4` 映像。省略第三個參數會略過三輪對話，仍測試 CLI、一般和按需 MCP、裝置選擇及記憶體不足時的重試。離線測試以固定像素的圖片驗證傳輸與參數，實機畫質需另行檢查。

2026-12-13 在 Local_AMD2-2 執行 `session::tests::session_image_roundtrip`，使用 Qwen-Image 2.1 Turbo 和 Vulkan，三輪合計 33.66 秒。先產生紅色茶壺，再沿用上一張圖改成藍色。重開同一段對話後，指定第一張圖的副本改成綠色。測試核對六則訊息、縮圖回傳順序與原檔內容。三張 PNG 均為 512 × 512，下載後的 SHA-256 與站台一致。第二張的水彩效果不明顯，這項測試只驗證對話串接與檔案處理。

Session 與 MCP 每次執行前會讀取 CPU 執行緒預算，並以主機及 cgroup 可用記憶體的較小值評估能否承接權重。若擴散模型、VAE、文字模型和選用的視覺編碼器權重合計為 W，需要至少 W 加上 W 與 2 GiB 中較大的值，才能將權重移到主機。這是調度估算，實際峰值取決於引擎。

- 標準 CUDA 設定會用 `nvidia-smi` 查詢可辨識的目標卡。若主機能承接權重，顯存不足 W 加 2 GiB 時以 `--offload-to-cpu` 分批載入，仍由 CUDA 運算。可用顯存低於 2 GiB 且引擎支援 CPU 時，直接使用 CPU。
- 若主機記憶體已確認不足或處於嚴重壓力，且 W 至少為 2 GiB、可用顯存低於 2 GiB，會在啟動推論前回報 `out_of_memory`。自訂引擎參數、無法辨識目標卡或缺少容量資訊時，保留原設定。
- 標準 CUDA 生圖遇到明確的顯存不足錯誤時，先嘗試分批載入。若分批仍失敗且同樣回報顯存不足，可再改用 CPU。重新取樣時若可用顯存已低於 2 GiB 且引擎支援 CPU，直接跳過分批載入。標準 Vulkan 遇到顯存不足時可改用 CPU。每種模式最多執行一次，沿用提示、原圖及重繪強度，各自使用獨立輸出檔。其他錯誤不觸發重試。
- 每次執行前重新取樣執行緒與記憶體預算。主機或 cgroup 記憶體餘額降至 5% 以下（含）、近 10 秒記憶體等待率達 10%，或主機回報嚴重記憶體壓力時，暫不把權重轉到主機。指定 GPU 未出現時也遵守這項限制，且在已知權重與可用記憶體時檢查餘額。若只是 GPU 裝置缺少且沒有完整容量資訊，仍沿用原有 CPU 相容模式。
- `backend` 表示執行運算的裝置。分批載入仍標示 `cuda0`，完全改用 CPU 才標示 `cpu`。

本機 MCP 工具 `local_image_generate` 接受 `request` JSON 字串。必填 `prompt`，圖生圖另指定 `source` 絕對路徑，可加上 `strength` 調整重繪程度，範圍 0.1 至 0.95，預設 0.65。文生圖與圖生圖都可指定整數 `seed`，例如 `{"prompt":"窗邊的茶壺","seed":12345}`。直接呼叫工具會回傳 `path`、`model`、`backend` 和 `seed`。MCP 一般呼叫和按需呼叫成功時，`content[0]` 是相同欄位的 JSON 文字，`content[1]` 是 160 × 160 的 PNG 預覽，`data` 採 Base64 編碼。Agent 可直接顯示預覽，或將 `structuredContent.path` 當作下次改圖的 `source`。CLI 與 `structuredContent` 都只包含上述四個欄位。若要把結果保存在對話中，請用 `--reply-send` 傳入相同的文字指令。

從已解鎖的 Linux 桌面帳號執行 `agenticos --reply-send 對話識別碼 --stdin --json < 提問.txt`，可開啟指定的未封存對話並送出新提問。對話識別碼可由 `--conversation-search --json` 取得。輸入支援多行 UTF-8 文字與縮排，最多 2,048 個位元組。服務保存提問後回傳 `accepted` 和 `run_id`，回覆顯示在桌面，原對話和目標對話的草稿都會保留。可用 `--reply-history --thread 對話識別碼 --run 執行識別碼 --wait 30 --json` 等待執行結果。未收到確認時，可用 `--reply-history --thread 對話識別碼 --json` 查閱最新嘗試。桌面忙碌時，請等目前的回合完成再送出新提問。這項介面參考 Codex App Server 的 `turn/start`。[Codex App Server](https://learn.chatgpt.com/docs/app-server#start-a-turn)

用 `agenticos --reply-send --new --stdin --json < 提問.txt` 可直接建立新對話並送出首則提問。桌面會開啟新對話並保留先前的草稿。服務確認已儲存對話與第一則提問後，才回傳對話及執行識別碼。若尚未取得確認，可用錯誤訊息中的識別碼查詢 `--reply-history --thread`。服務中斷時會在重啟後復原已提交對話中的首則提問。此流程參考 Codex App Server 的 `thread/start` 和 `turn/start`。[Codex App Server](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md)

用 `agenticos --reply-send --fork 來源對話 --at 訊息序號 --stdin --wait 30 --json < 修改後的提問.txt` 可從指定提問之前開出分支並直接送出更新後的提問。序號從 1 開始，使用 `--conversation-search --json` 的 `message_index`，且須指向使用者提問。服務會先保存分支和待回覆提問，再回傳分支與執行識別碼。這項操作採用 Codex App Server 的分支與新回合流程。[Codex App Server](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#review-delivery)

加上 `--wait 90` 可在送出後等待該次回覆。用 `--reply-follow 執行識別碼 --timeout 90` 可重新連線或直接取得已保存的回覆。兩者可等待 1 至 600 秒，`--reply-follow` 預設等待 300 秒。一般模式將進度寫入標準錯誤，將最終文字寫入標準輸出。指定 `--json` 時，每行是一個事件，包含 `run_id` 與 `thread_id`。 `reply.preview` 每次提供目前的預覽全文及 `truncated` 欄位， `reply.finished` 提供結果狀態及核對後的完整回覆。逾時會回傳非零結束碼，桌面回覆可繼續進行。補充指示產生新嘗試時，舊嘗試會以 `steered` 結束，可用 `--reply-live --json` 找到新的執行識別碼。[Codex 非互動輸出模式](https://learn.chatgpt.com/docs/non-interactive-mode#make-output-machine-readable)

Linux 原生桌面使用已解鎖的終端帳號授權追蹤。具有存檔讀取權限時，可加上 `--data-dir 目錄` 直接查閱指定存檔。macOS 預設讀取使用者資料目錄。

一般回覆執行時，可用 `agenticos --reply-steer 執行識別碼 --stdin --json < 補充指示.txt` 補充指示。從 `--reply-live --json` 取得要控制的 `run_id`。指示可含多行，最多 2,048 個 UTF-8 位元組。服務保存內容後才回傳 `saved`。同一提問沿用已取得的工具結果接續，桌面草稿會保留。若未收到確認，可用 `--reply-history --run 執行識別碼 --json` 查閱舊嘗試是否已記為 `steered`，並用 `--reply-live` 取得新嘗試的識別碼。此方式參考 Codex App Server 使用預期執行識別碼對應進行中回合。 [Codex App Server](https://developers.openai.com/codex/app-server#steer-an-active-turn)

在已解鎖的桌面，用 `agenticos --reply-question --json` 查看目前提問、識別碼與選項。用 `agenticos --reply-question 問題識別碼 --choice 1` 選第一項，或搭配 `--stdin` 讀取自訂回答、`--skip` 略過。保存後會顯示確認，Agent 接續同一輪對話。若重啟後已保存的提問尚未重新開啟，先用 `agenticos --reply-resume` 接續，再取得新的問題識別碼。

按 Agent 詢問視窗的關閉鍵或 Esc 會暫時收起視窗，保留已選的選項及回答草稿。等待時間照常計算。可從對話畫面、簡易畫面或「執行中的工具」點 Agent 詢問圖示重新開啟，也可在已解鎖的桌面執行 `agenticos --reply-question --show`。按下「略過」後，視窗會顯示等待狀態，直到服務確認這次提問結束。

Agent 詢問等待回答時，會在對話與「執行中的工具」顯示狀態。在工具頁點 Agent 詢問圖示，或按 Enter，可回到原提問並保留已輸入的內容。`agenticos --reply-live --json` 會在 `waiting_for` 提供 `user_input` 類型、等待或送出中狀態及經過毫秒數。提問和選項沿用 `--reply-question` 查閱。即時狀態的呈現參考 NR-Intern 的人工介入事件。

要從有讀取權限的帳號查詢系統桌面服務，請執行 `/opt/agenticos/agenticos --reply-status --json --data-dir /var/lib/agenticos-dev/home/.local/share/agenticos`。

簡易模式的朗讀一律使用目前的系統語言。切換系統語言會停止正在播放的朗讀，下一則回覆會使用新語言發音。單獨調整麥克風的辨識語言只影響輸入。

點狀態列的語言圖示可直接切換系統語言。選擇下拉選單最下方的「輸入法」即可切換英數、倉頡、注音、智慧注音、日文羅馬字或韓文羅馬字。使用方向鍵及 Enter 操作，按左鍵或 Esc 返回語言清單。再次點語言圖示可收起選單。桌面會分別記住各介面語言最後選取的輸入法，下次啟動時還原。偏好資料只記錄語系及輸入法代碼。

點狀態列的聲波圖示即可開啟「語音設定」。在「朗讀語速」滑桿上拖曳或點選位置，或在滑桿取得焦點時用左右方向鍵逐格調整。範圍是 0.50 至 1.50 倍，每格 0.05 倍，1.00 倍是預設速度。可用 Home／End 設為最低或最高。調整會保存供下一次朗讀使用。

在已解鎖的 Linux 桌面執行 `agenticos --language-settings --json`，可查閱系統語言、目前輸入方式、實際的語音辨識與朗讀語言，以及朗讀語速。辨識語言是否跟隨系統會個別回報。用 `agenticos --language-settings set zh-TW` 可切換桌面語言，支援 `en`、`zh-TW`、`ja` 及 `ko`。使用 `agenticos --language-settings set-input smart-zhuyin` 可切換目前語言的輸入法，與狀態列選單共用偏好設定。可用代碼列於 `--json` 回覆的 `available_input_methods`。Agent 可透過 `cli.desktop_language_settings` 讀取同一份資料。使用 `cli.desktop_set_input_method` 並指定 `method`，或執行 `agenticos --language-settings set-input smart-zhuyin --json`，即可切換並核對實際生效的 `input_method.id`。組字期間只接受目前的輸入法，以保留尚未送出的文字。

Linux 繁體中文朗讀使用離線的 PrimeTTS 台灣華語女聲與小麥注音詞典。等待 Agent 回覆時會先載入語音模型和詞典。第一個語句合成後即送至播放器，後續語句可在前一句播放時合成。中文播報單獨提高音訊增益並保留峰值餘裕，側邊音量鍵仍可調整喇叭。「23°C」會念成「攝氏二十三度」，「0%」會念成「百分之零」。畫面保留原本的數字與單位。使用經典光球外觀時，收到回覆後光球會上移，文字區可上下滑動，也可用方向鍵或翻頁鍵閱讀。按麥克風會聽到短促的上行音，結束收音時則會聽到下行音。

兩種模式的 Agent 回覆都支援 Markdown 標題、粗體、清單、引文、程式碼和表格。公式可用 `$…$` 或 `\(…\)` 放在文字中，也可用 `$$…$$` 或 `\[…\]` 獨立置中。支援根號、分數、求和、上下標等常用 LaTeX 寫法，例如 `$\frac{1}{2}$`。超出支援範圍的公式會顯示原文。

要刪除桌面對話，請在左側紀錄選取對話，點選該列的垃圾桶，核對名稱後按「刪除」。紀錄較多時可使用清單標題旁的箭頭翻頁。刪除最後一筆紀錄後，桌面會開啟一個空白對話。

| 操作 | 功能 |
| --- | --- |
| F1 | 依序切換英文、繁體中文、日文及韓文介面 |
| F2 | 在 Linux 桌面切換英數與目前語系慣用的輸入法。輸入字碼後，空白選第一字，1–5 選字，Tab 翻候選頁 |
| F3 / F6 | 開始或停止錄音／切換辨識語言 |
| F4 / F5 / F7 / F8 | 開啟系統帳號（UEFI 桌面為登入或登出）／新增對話／系統資訊／切換 Apps 頁 |
| F9 | 切換主控台，Enter 執行指令，Page Up、Page Down 捲動輸出 |
| Page Up / Page Down | 捲動對話、App 欄位，或在程式庫中翻頁 |
| 程式庫中的 ↑、↓、Enter、Delete | 選取、安裝或開啟、卸載 |
| App 中的 Esc | 回到程式庫 |

介面字串集中在 `kernel/strings.tsv`。介面語言與辨識語言分開保存。字型包含 Unicode 基本多文種平面，第一版支援英文與繁體中文。

## 主控台與系統工具庫

[批次套版](apps/mail-merge/README.md)以 `office.mail-merge` 提供桌面預覽，CLI 為 `--mail-merge`，本機工具與 MCP 名稱為 `mail_merge`，工作範本為 `mail-merge-preview`。共用表格解析器保留引號內的分隔字元、換行與前導零。先統計欄位使用次數並檢查整表，計算每筆位元組數時不必先展開草稿。CLI 只組合當頁的結果，WebView 只建立當前草稿和最多四筆鄰近清單。整批複製受原生剪貼簿的 16 KiB 上限約束。

可問 Agent「在工作區 `/logs` 的檔案中搜尋 `hello guest`」，或在 AgenticOS 主控台執行 `file_search /logs hello guest`。搜尋會比對指定檔案，或遞迴比對指定目錄內的檔案內容。比對採用區分大小寫的單行字串，結果列出每個命中的路徑、第一個命中的行號與命中行數。用 `cat` 加上回傳路徑可讀取全文。只出現欄名表示沒有命中。這項搜尋讀取 AgenticFS 工作區。

可問 Agent「這個資料夾實際佔了多少磁碟空間」，並提供絕對路徑。終端機的對應指令為 `du -skx /路徑`，會加總同一檔案系統內已配置的區塊並以 KiB 顯示。硬連結只計一次，遇到符號連結時只計入連結本身。

要找出空間由哪些項目占用，可問 Agent「列出 `/var/lib/agenticos-dev` 下的磁碟占用排行」，或執行 `agenticos-monitor disk-usage /var/lib/agenticos-dev 10 --json`。工具依已配置的位元組排序直屬檔案和子目錄，包含隱藏項目，並遞迴加總各子目錄。總量也包含根目錄本身及排行以外的項目。起始路徑須是目錄，走訪中的符號連結只計自身。稀疏檔案依已配置區塊計算，跨子目錄的硬連結歸入先掃到的項目。現代核心依掛載 ID 略過其他掛載點，舊核心使用裝置編號並避開目錄循環。讀取失敗會列入 `read_errors`，此時結果只代表成功讀取的部分。省略 `--json` 可在終端機以可讀單位查看排行。[Linux statx 手冊](https://man7.org/linux/man-pages/man2/statx.2.html)

要查 Linux 程序的開檔或堆疊上限，可問「PID 123 的軟限制和硬限制是多少？」或執行 `cat /proc/123/limits`。結果逐項列出目前的限制、上限，以及核心提供的單位。

要查整台裝置已使用多少檔案控制代碼，可問 Agent「系統檔案表用了多少？」或執行 `agenticos-monitor file-handles --json`。工具讀取 Linux 的 `/proc/sys/fs/file-nr`，顯示核心已配置數量、其中未使用的數量、使用中數量與系統上限。省略 `--json` 即以文字顯示。

要確認目前時間與校時狀態，可問 Agent「系統時間不準，網路校時有生效嗎？」或執行 `agenticos-monitor clock-status --json`。工具用同一個時間點產生 UTC 和本機時間，列出可讀取的 Linux 時鐘來源，以及核心回報的同步狀態、旗標、時間偏移、頻率修正和誤差估計。偏移統一以奈秒顯示，最大與估計誤差維持微秒。核心介面遭限制時仍會顯示時間，`kernel` 為 `null`，原因列於 `kernel_error`。這是本機唯讀查詢。NTP 伺服器的可達性與實際時間誤差需與外部時間來源比對。[Linux adjtimex 手冊](https://www.man7.org/linux/man-pages/man2/adjtimex.2.html)

標準版與 P10 的網路校時服務在背景等候 IPv4 或 IPv6 預設路由。接上有線網路或 Wi-Fi 後，便啟動 BusyBox NTP 用戶端，沿用 `time.cloudflare.com` 與 `pool.ntp.org`。用戶端會重試同儕，若程序退出則由 OpenRC 或 P10 的 BusyBox init 接手重啟。P10 開機時仍可使用內部儲存的時間紀錄作為起點。[BusyBox ntpd 說明](https://busybox.net/BusyBox.html) · [OpenRC 程序監督說明](https://github.com/OpenRC/openrc/blob/master/supervise-daemon-guide.md)

Linux 6.18.66 的 x64 與 ARM64 虛擬機分別以 IPv4 和 IPv6 預設路由啟動校時，使用隔離的本機 NTP 來源。兩個客體都等到路由出現才發出請求，核心隨後回報 `TIME_OK`。暫時切斷再恢復網路後，原來的 NTP 程序繼續查詢同儕。另在 Alpine 驗證了 OpenRC 異常重啟與停止，以及標準版和 P10 的預設開機入口。

可問 Agent「查這個檔案的權限與修改時間」，並提供 Linux 主機上的絕對路徑。Agent 透過 `stat` 讀取檔案類型、位元組大小、權限、UID、GID、inode、硬連結數與修改時間。指定符號連結時，即使目標已刪除，仍可查詢連結本身的屬性。

要查安裝目錄實際使用哪個檔案系統，可以問 Agent「查 `/var/lib/agenticos-dev` 所在掛載點」，或在 Linux 終端機執行 `findmnt --target /var/lib/agenticos-dev`。Agent 會列出掛載點、來源、檔案系統、裝置編號與掛載選項，其中 `ro` 表示唯讀，`rw` 表示可讀寫。[findmnt 使用手冊](https://man7.org/linux/man-pages/man8/findmnt.8.html)

遇到 `EROFS` 時，可問 Agent「為什麼這個路徑是唯讀的？」並提供路徑，或執行 `agenticos-monitor mount-policy /路徑 --json`。結果會分別列出掛載本身與底層檔案系統的唯讀旗標，以及掛載傳播模式。例如，同一個檔案系統可以在原路徑讀寫，又在另一個位置唯讀掛載。若 chroot 環境隱藏了上層掛載點，工具會從已開啟的路徑讀取實際生效的唯讀旗標，並將核心未提供的細項標為未知。

知道程序名稱時，可問 Agent「依程序名稱查找 AgenticOS 的 PID」，或在 Linux 終端機執行 `pgrep -l '^agenticos$'`。比對對象是核心記錄的程序短名稱，結果列出 PID 與名稱。取得 PID 後即可接著查記憶體、CPU 或執行緒。找不到符合的程序時，`pgrep` 回傳空結果與結束碼 1。[pgrep 使用手冊](https://man7.org/linux/man-pages/man1/pgrep.1.html)

要查哪個程序鎖住檔案，可問 Agent「列出檔案鎖持有者」，或在 Linux 終端機執行 `lslocks`。也可問「查 PID 123 的檔案鎖」，對應 `lslocks --pid 123`。結果包含程序、PID、鎖類型、讀寫模式、阻擋者 PID 與可見路徑。模式後的 `*` 代表該程序正在等待鎖。[lslocks 使用手冊](https://man7.org/linux/man-pages/man8/lslocks.8.html)

要查看個別程序的排程行為，可問 Agent「查 PID 123 各執行緒的自願切換率」，或在 Linux 終端機執行 `pidstat -h -t -w -p 123 1 1`。`cswch/s` 與 `nvcswch/s` 分別是每秒自願與非自願切換次數。Agent 的 `pidstat` 工具也能對指定 PID 取樣一秒的 CPU、記憶體或磁碟 I/O。[pidstat 使用手冊](https://man7.org/linux/man-pages/man1/pidstat.1.html)

可問 Agent「主機可用記憶體有多少？」或在 Linux 終端機執行 `free -k`，查看主機的 RAM、快取與交換空間，單位為 KiB。「列出已啟用的交換裝置」對應 `cat /proc/swaps`，可查看每個交換檔或裝置的大小、已用量與優先順序。只有欄名時，表示目前啟用的交換區數量為零。[Linux 核心記憶體欄位](https://docs.kernel.org/filesystems/proc.html) · [Linux 交換區清單](https://www.man7.org/linux/man-pages/man5/proc_swaps.5.html)

可問 Agent「交換讀寫速率有多少，zram 實際占了多少 RAM？」或執行 `agenticos-monitor swap-status --sample --json`。工具同時列出交換總量、已用量、各裝置優先序，以及 Linux 回報的交換讀入與寫出頁數。加上 `--sample` 會取樣約一秒，使用當前核心的分頁大小換算每秒速率。可依裝置編號辨識 zram 時，另列壓縮演算法、原始資料、壓縮資料和實際配置的 RAM。`original_to_allocated_ratio` 以原始資料量除以實際配置的 RAM，零分母或資料缺失時為 `null`。較舊核心讀取個別 sysfs 欄位。核心頁面事件與底層磁碟 I/O 各自計量。若有 `next_cursor`，可用 `agenticos-monitor swap-status CURSOR --json` 繼續列出其餘裝置。[Linux zram 統計](https://docs.kernel.org/admin-guide/blockdev/zram.html#stats) · [Linux 虛擬記憶體計數](https://www.man7.org/linux/man-pages/man5/proc_vmstat.5.html)

在 ARM64 與 x64 QEMU 用 Linux 6.18.66 執行同一個合成記憶體負載。兩種架構的交換用量、頁數及 zram 位元組三組讀值均與核心一致，一般帳號也能讀取。約 40 MiB 原始交換資料實際配置約 5.6 至 5.7 MiB RAM，兩個客體在取樣期間皆偵測到交換活動。舊版 sysfs 欄位與計數回落由單元測試核對。

要追查 Linux 核心的記憶體占用，可以問 Agent「核心快取有多少可回收？」。`cli.kernel_memory` 會讀取當下的 `/proc/meminfo`，保留目前核心提供的欄位和單位。可查看核心物件快取的可回收量（`SReclaimable`）與不可回收量（`SUnreclaim`），也能核對分頁表、核心堆疊，以及等待寫回磁碟的髒頁。

可問 Agent「這個容器的記憶體限額是多少？」或執行 `agenticos-monitor memory-cgroup --json`。要查其他程序，可問「查指定 PID 所在群組的記憶體上限」或執行 `agenticos-monitor memory-cgroup PID --json`。結果列出 PID、程序啟動計數、記憶體用量與峰值、上限，以及核心提供的交換空間及 OOM 事件。用量和事件涵蓋群組，可能包含其他程序。若前後讀到不同的群組，工具會要求重試。[Linux 核心記憶體控制器](https://docs.kernel.org/admin-guide/cgroup-v2.html#memory)

cgroup v2 的可見上限附帶 `source_parent_levels`，0 代表該群組本身，正數代表限制來自第幾層上層。若掛載命名空間內有多個有效掛載，工具會採用能查閱較多上層的掛載。隱藏的上層仍可能有更低的限制。cgroup v1 的 `memory.failcnt` 是碰到限額的次數，`oom_kill` 則是因記憶體不足而終止程序的次數。[Linux 核心 cgroup v1 記憶體控制器](https://docs.kernel.org/admin-guide/cgroup-v1/memory.html#failcnt)

可問 Agent「目前容器的 CPU 額度與節流次數」，或執行 `agenticos-monitor cpu-cgroup --json`。工具讀取執行工具所在群組的 CPU 額度、累計節流計數，以及可見階層中最小的額度與週期比。同一群組的上層也可能限制 CPU 時間。cgroup v1 的節流時間會從奈秒換算成微秒，cgroup v2 有 `cpu.stat.local` 時會另外列出該群組執行佇列實際遭遇的節流時間。隱藏的上層和 CPU 親和性仍可能影響可用運算時間。[Linux cgroup v2 CPU 介面](https://docs.kernel.org/admin-guide/cgroup-v2.html#cpu-interface-files) · [Linux cgroup v1 CPU 頻寬文件](https://docs.kernel.org/scheduler/sched-bwc.html)

要查容器或服務是否受到區塊 I/O 限速，可問 Agent「查這個 PID 的控制群組磁碟限速」，或執行 `agenticos-monitor io-cgroup PID --json`。將 PID 換成 `self` 可查看執行工具所在群組。結果按裝置主次編號列出核心回報的累計讀寫位元組、請求數、每秒位元組及 IOPS 上限。cgroup v2 另列每個限額在可讀階層中的最小值、它的來源層級，以及可用的 I/O 壓力資料。隱藏的上層與同群組的其他工作仍會影響實際吞吐量。cgroup v1 顯示本群組節流規則及計數來源。若有 `next_cursor`，以相同 PID 加上該游標讀取下一頁。[Linux cgroup v2 I/O 介面](https://docs.kernel.org/admin-guide/cgroup-v2.html#io-interface-files) · [Linux cgroup v1 區塊 I/O](https://docs.kernel.org/admin-guide/cgroup-v1/blkio-controller.html) · [Linux PSI](https://docs.kernel.org/accounting/psi.html)

可問 Agent「取樣 PID 123 的程序群組等待壓力」，或執行 `agenticos-monitor cgroup-pressure PID --sample --json`。用 `self` 查執行工具的 cgroup v2。`some` 代表至少一項工作在等待，`full` 代表所有非閒置工作均在等待。結果涵蓋整個群組及其子群組。以實際經過的時間和累計微秒數計算區間百分比。計數回落、超出取樣時間或資料缺失時，對應讀值為 `null` 或省略。省略 `--sample` 可直接讀取核心的 10、60、300 秒平均與累計值。x64 與 ARM64 標準版新安裝預設以 `psi=1` 啟用 PSI，並由 OpenRC 在開機時掛載 cgroup v2。既有安裝沿用原本的開機設定，核心未提供群組 PSI 時，工具會回報可讀狀態。全機壓力可透過 `agenticos-monitor pressure` 查詢。[Linux cgroup v2 PSI](https://docs.kernel.org/accounting/psi.html#cgroup2-interface)

在 ARM64 HVF 與 x64 TCG 的 6.18.66 核心啟用 PSI 與 cgroup v2，以兩項 CPU 工作測試同一個限額為四分之一個 CPU 的群組。各取樣約一秒，CPU `some` 從閒置時的 0.00% 和 0.02%，上升到 87.49% 和 91.04%。兩個環境也核對同一份 I/O PSI 格式。Local_NVidia 則以實機驗證無 cgroup v2 隸屬時的回報。

在 ARM64 QEMU 以 Linux 6.18.66 開機，分別在 cgroup v1 和 v2 對獨立測試磁碟執行 2 MiB 讀取、4 MiB 寫入。兩種模式的位元組增量均與核心計數相符。v2 亦確認可顯示上層 1.5 MiB/s 讀取與 2 MiB/s 寫入上限，以及群組的 I/O 停滯時間。

可問 Agent「檢查裝置溫度與 GPU 時脈」，或執行 `agenticos-monitor sensors --json`，直接讀取活動監視器使用的熱區、CPU 0 時脈與 GPU 資料。P10 等舊核心的溫度刻度不明時會標為 `raw`。主機板或伺服器另可用標準 `sensors` 指令，或問 Agent「檢查風扇轉速」，取得 hwmon 驅動提供的轉速、電壓與溫度。虛擬機能看到的項目取決於宿主提供的裝置。[Linux thermal 介面](https://docs.kernel.org/driver-api/thermal/sysfs-api.html) · [Linux hwmon 介面](https://docs.kernel.org/hwmon/sysfs-interface.html)

需查熱管理時，可問 Agent「查裝置離過熱門檻還有多少度」，或執行 `agenticos-monitor thermal-status trips --json`。`zones` 列出各熱區的溫度、模式與策略，`trips` 列出門檻及目前讀值到門檻的差，`cooling` 列出冷卻裝置的目前狀態、最高狀態及可用的切換計數，`bindings` 對照熱區、冷卻裝置與門檻。`hwmon` 可直接列出各晶片溫度通道的核心原始值、門檻、警報與故障狀態，單位依驅動程式而異。溫度差為負數表示熱區讀值高於門檻。核心未提供的欄位以 `null` 顯示，舊核心的 `raw` 讀值也會保留。冷卻狀態涵蓋風扇、處理器等不同類型，判讀時應一併查看裝置類型。每頁至多 16 筆，將 `next_cursor` 放在同一分類後可讀取下一頁。[Linux 6.18.66 熱管理 sysfs ABI](https://github.com/gregkh/linux/blob/v6.18.66/Documentation/ABI/testing/sysfs-class-thermal) · [Linux hwmon 介面](https://docs.kernel.org/hwmon/sysfs-interface.html)

在 Local_NVidia 的 Linux 6.18.66 實機讀到 16 個冷卻裝置與 10 個有讀值的 hwmon 通道，涵蓋 CPU、GPU 和 NVMe。ARM64 與 x64 的 Smoke 測試均核對了設備缺席、舊核心原始單位、無效門檻、冷卻綁定與感測器故障，並由 Agent 搜尋並執行工具。

要找指定程序用的是哪張 GPU，可問 Agent「查 PID 123 的 GPU 使用率和顯示記憶體」，或執行 `agenticos-monitor process-gpu 123 --sample --json`。工具透過 Linux 的程序描述元辨識 DRM 或 KGSL 裝置。DRM 驅動提供資料時會列出每個客戶端的各記憶體區域與繪圖引擎。同一個 DRM 客戶端的重複描述元只列一次，共享緩衝仍可能出現在不同客戶端。取得可比較的引擎計數時，`--sample` 間隔約一秒取樣，計數回落、超出有效範圍或缺少分母時，使用率顯示 `null`。只開啟裝置的程序可能尚未提交繪圖工作。每頁最多三筆，可將回傳的 `next_cursor` 放在 PID 後續查。[Linux DRM 客戶端統計](https://docs.kernel.org/gpu/drm-usage-stats.html)

同一個程序 GPU 頁籤也支援 NVIDIA 官方驅動。系統會從程序開啟的 NVIDIA 裝置對應到 PCI 位址，再用 `nvidia-smi` 查詢該 PID 的運算記憶體。JSON 欄位為 `nvidia_compute_memory_bytes`。驅動未提供可信讀值或 GPU 處於休眠時，可查看已辨識的裝置。查詢依呼叫帳號原有的程序權限執行，並核對程序啟動計數，避免 PID 重用造成誤報。[NVIDIA 管理工具](https://docs.nvidia.com/deploy/nvidia-smi/)

Local_NVidia 的 Linux 6.18.66 實測同一 AMD 客戶端複製成兩個描述元，結果只列一筆，常駐 VRAM 12 KiB、GTT 2 MiB 與核心原始值相符。另一張 NVIDIA 的 Nouveau 在這次查詢只提供裝置與驅動資訊。將同一 AMD 裝置開啟為五個獨立客戶端後，與 NVIDIA 項目合計六筆，分兩頁讀取。x64 與 ARM64 測試涵蓋記憶體單位、引擎容量、計數回落、Agent 工具查找與舊版 KGSL 的裝置辨識。KGSL 以測試環境核對，平板實機仍待量測。

可問 Agent「目前執行工具的使用者和群組是誰？」。`cli.current_identity` 在 Linux 與 macOS 執行系統的 `id`，顯示該次工具執行的 UID、GID 與附加群組；可用來核對應用程式存取裝置時的權限。

若已知道 PID，可問 Agent「查 PID 123 的父程序與執行緒數」，或在終端機執行 `agenticos-monitor process 123`。加上 `--json` 可取得常駐與虛擬記憶體（KiB）、累計 CPU 秒數、啟動時刻（開機後的時鐘滴答數）和其他程序欄位。每次只讀取指定 PID 的資料，沿用程序列表的欄位與單位。[Linux 核心 procfs 文件](https://docs.kernel.org/filesystems/proc.html)

若要排查應用程式開啟後的缺頁，可問 Agent「查 PID 123 的累積缺頁次數」。同一個詳情指令會列出程序本身的輕微及重大缺頁，以及它已等待回收的子程序的對應計數。重大缺頁需要 I/O 取得頁面內容。使用 `agenticos-monitor process 123 --json` 可讀取 `page_faults`；跨時間比較兩筆資料時也可核對 `start_ticks`，避免誤用已重新分配的 PID。

若要區分瀏覽器呼叫了多少 I/O，以及核心記帳的儲存讀寫量，可問「查 PID 123 的累積讀寫與讀寫呼叫數」，或執行 `agenticos-monitor process 123 --json`。結果的 `io` 物件列出字元 I/O 位元組數（`rchar`、`wchar`）、讀寫呼叫次數（`syscr`、`syscw`）、儲存讀寫位元組（`read_bytes`、`write_bytes`）及取消寫回的位元組（`cancelled_write_bytes`）。數值包含已由該程序等待回收的子程序。核心只提供部分計數器時會列出可讀欄位，權限不足時仍可查看基本程序資料。比較兩次取樣時可用 PID 和 `start_ticks` 核對程序身分。[Linux 程序 I/O 說明](https://man7.org/linux/man-pages/man5/proc_pid_io.5.html)

要查程序開啟的檔案，可問「列出 PID 123 開啟的檔案」，或執行 `agenticos-monitor open-files 123`。結果列出 Linux 檔案描述元編號與目標，可辨識路徑、管線及 socket。每頁最多查詢 32 個描述元，還有資料時會顯示下一頁指令。加上 `--json` 可取得結構化結果，將 `next_cursor` 放在 PID 之後可繼續查詢。工具沿用執行帳號的 procfs 權限，每次翻頁都會核對程序啟動時間。

要查某個程序正在監聽或連線的端點，可問 Agent「列出 PID 123 的 TCP 與 UDP 通訊端」，或執行 `agenticos-monitor process-sockets 123 --json`。工具以 FD 的 inode 比對該程序網路命名空間的唯讀核心表格，列出 IPv4／IPv6 端點、狀態、核心佇列原始值，以及 Unix socket 的類型與路徑（若核心有回報）。佇列值的意義依協定與狀態而異。不同 FD 可能共用同一 inode。核心表格無法讀取、達到掃描上限，或 socket 屬於其他命名空間時，未解析的項目仍保留 FD 與 inode。每頁檢查最多 128 個 FD、列出最多 12 筆。只要有 `next_cursor`，即使當頁沒有項目也能續查。Agent 透過 `find_tools` 取得同一項查詢的參數，沿用 NR-Intern 的按需提供工具定義方式。[Linux procfs 網路命名空間](https://man7.org/linux/man-pages/man5/proc_pid_net.5.html) · [Linux TCP 核心表格](https://docs.kernel.org/networking/proc_net_tcp.html)

可問 Agent「PID 123 還開著哪些已刪除的檔案？」或執行 `agenticos-monitor deleted-files 123 --json`。兩者與活動監視器共用查詢，讀取 FD、裝置、inode、邏輯大小與配置位元組數。若有 `next_cursor`，可加在 PID 後方續查。

要追查哪個程式啟動了某個 PID，可問 Agent「查 PID 123 的父程序」，或執行 `agenticos-monitor process-tree 123 ancestors`。把方向改為 `descendants` 可列出子孫程序。每頁最多 32 筆，顯示 PID、父 PID、名稱與深度。加上 `--json` 可取得下一頁游標。每次翻頁都會重新讀取目前可見的程序。

可問 Agent「分析 PID 123 的記憶體」，或執行 `agenticos-monitor process-memory 123 --json`，取得與活動監視器「記憶體」分頁相同的 Linux 計數。重複查詢特定程序時，可在 PID 後帶入先前回傳的 `start_ticks`，讓命令在 PID 已重新分配時停止。JSON 中的記憶體單位為 KiB。

要查看同一程序裡哪條執行緒在運作，可問「列出 PID 123 的執行緒」，或執行 `agenticos-monitor threads 123`。每頁最多列出 32 條執行緒，包含 TID、名稱、狀態、累計的使用者與核心 CPU 秒數、最近使用的 CPU 核心，以及系統允許讀取的睡眠等待位置。加上 `--json` 可取得結構化資料。比較兩次查詢中同一 TID 與啟動時間的 CPU 秒數，可找出量測期間正在耗用 CPU 的執行緒。

要查執行緒可用的 CPU 與 I/O 優先序，可問 Agent「TID 123 的 CPU 綁定與磁碟優先序是什麼？」或執行 `agenticos-monitor scheduling 123 --json`。傳入 PID 可查看程序的主執行緒。結果包含可用 CPU、最近執行的 CPU、CPU 排程策略、即時優先序、nice 值，以及核心回報的 I/O 類別與級別。`none` 表示未明確設定 I/O 類別，實際效果取決於儲存裝置的排程器。核心拒絕或無法提供 I/O 優先序時，其餘排程資料仍可查閱。[Linux I/O 優先序](https://docs.kernel.org/block/ioprio.html)

系統工具包也提供 util-linux 的 `taskset`、`chrt`、`ionice` 與 `renice`。終端機可用 `taskset -pc 123` 查 CPU 綁定、`chrt -p 123` 查 CPU 排程策略、`ionice -p 123` 查 I/O 優先序，或用 `renice` 調整有權限管理的程序。Agent 可透過 `task_scheduling` 查閱排程資料。[Alpine util-linux-misc 套件](https://pkgs.alpinelinux.org/package/v3.24/main/x86_64/util-linux-misc)

若要判斷兩個程序是否共用網路、掛載點或其他 Linux 命名空間，可問 Agent「查 PID 123 的命名空間編號」，或執行 `agenticos-monitor namespaces 123 --json`。在同一個運作中的 Linux 核心內，比較兩個 PID 的同類命名空間編號即可。查詢保留核心提供的欄位，權限不足的項目會顯示 `null` 及原因。結果附帶 `start_ticks`，可和程序詳情核對 PID 是否已被重新分配。[Linux 命名空間手冊](https://man7.org/linux/man-pages/man7/namespaces.7.html)

可問 Agent「查 PID 123 的有效使用者和 Seccomp 沙箱狀態」，或執行 `agenticos-monitor process-identity 123 --json`。結果包含實際、有效、保存及檔案系統 UID／GID、補充群組、Linux 能力遮罩、NoNewPrivs 和 Seccomp 模式。較新的核心也會回報過濾器數；核心未提供的欄位顯示為 `null`。查詢使用同一個程序目錄讀取身分資料與 `start_ticks`，可配合命名空間工具核對套用沙箱的程序。[Linux 核心 procfs 文件](https://docs.kernel.org/filesystems/proc.html)

Linux 終端機內建 `lsblk`、`findmnt`、`lscpu` 與 `jq`。Agent 可搜尋「區塊裝置」、「掛載點」或「JSON 格式化」呼叫對應工具。`list_block_devices` 查詢 Linux 區塊裝置，系統工具 `lsblk` 顯示 AgenticFS 資料磁碟。

在 Linux 終端機執行 `agenticos-monitor processes`，可列出常駐記憶體（RSS）最高的十個可見程序，包含 PID、名稱及 KiB 數值。加上 `--json` 可供程式取用。也可以問 Agent「哪些程序佔用記憶體最多？」。RSS 包含共用頁面。

查詢「哪個程序占用 CPU」或執行 `agenticos-monitor processes --cpu`，可列出取樣期間耗用 CPU 時間最多的十個程序。工具間隔一秒讀取程序的使用者與核心 CPU 計數，以 PID 和啟動時間比對兩次取樣。百分比以單一邏輯核心為 100%，多執行緒程序可以超過 100%。加上 `--json` 可取得 PID、名稱及百分比。靜置時只列出有使用 CPU 的程序。

可問 Agent「目前整機 CPU 使用率是多少？」或「各核心的即時負載和調頻策略是什麼？」或執行 `agenticos-monitor cpu-activity --sample --json`。取樣結果的 `overall.busy_percent` 來自同一區間的 `/proc/stat` 整機計數，排除閒置、I/O 等待與宿主占用。分頁不會改變統計範圍，每次呼叫會重新取樣。每頁最多 16 個 Linux 核心可見的邏輯 CPU，列出上線狀態、區間忙碌、閒置、I/O 等待與虛擬機被宿主占用的時間比例。省略 `--sample` 可直接查詢上線狀態和時脈。CPUFreq 政策在同頁只讀一次，並區分調頻驅動回報的時脈與可取得的硬體實測，單位為 kHz。時間比例以該核心在同一區間的總計數增量換算，計數回落、離線或資料缺失時顯示 `null`。若有 `next_cursor`，可把數值放在 `cpu-activity` 之後繼續查詢。前景對話可透過 `find_tools` 找到工具，背景計畫也可以呼叫同一個唯讀診斷。虛擬機可能只有 CPU 使用率，容器內可見的核心也可能多於該程序可使用的核心。[Linux CPUFreq 政策](https://docs.kernel.org/admin-guide/pm/cpufreq.html#policy-interface-in-sysfs) · [Linux 核心計數格式](https://docs.kernel.org/filesystems/proc.html#miscellaneous-kernel-statistics-in-proc-stat)

在 Linux 6.18.66 的 x64 與 ARM64 QEMU 各讓 CPU 1 離線，並將測試負載固定在 CPU 2。兩個客體都將 CPU 1 標為離線，CPU 2 報告 100% 忙碌，與 `/proc/stat` 的計數一致。Local_NVidia 的 16 個邏輯 CPU 與 16 條 `amd-pstate-epp` 政策關係，以及政策的調頻策略與設定上下限，均與 sysfs 一致。

`agenticos-monitor power` 列出 Linux 核心偵測到的供電裝置、電量及充電狀態。加上 `--json` 可取得結構化資料，缺少的屬性以 `null` 表示。也可問 Agent「電池電量還有多少？」。

可用 `agenticos-monitor power --health --json` 查詢系統電池健康，或問 Agent「查電池健康、最大容量和循環次數」。工具名稱為 `cli.battery_health`，與桌面共用資料來源。結果會帶上容量讀值的單位，`uWh` 表示微瓦時，`uAh` 表示微安培時。[Linux sysfs 供電介面](https://github.com/torvalds/linux/blob/v6.18/Documentation/ABI/testing/sysfs-class-power)

「電池 → 電池健康」的個別電池詳細資料可顯示預估剩餘續航或充滿時間，格式為時、分、秒。查詢優先使用驅動程式提供的平均時間，其次使用即時時間。若兩者皆缺少，才用同一顆電池的剩餘能量與功率，或剩餘電量與電流估算。估算會隨用電或充電速率變動。`agenticos-monitor power --health --json` 和 `cli.battery_health` 在 `time_to_empty` 或 `time_to_full` 回傳秒數與估算來源。缺少估算條件的欄位為 `null`。[macOS 電池時間顯示](https://support.apple.com/en-euro/guide/activity-monitor/actmntr43697/mac) · [Linux 電池時間與單位](https://www.kernel.org/doc/html/latest/power/power_supply_class.html)

螢幕亮起時，桌面每秒讀取系統電池的容量與充放電狀態。狀態列與鎖定畫面共用電池圖示和百分比。驅動回報充電中或已滿時顯示綠色閃電，回報接電但未充電時顯示插頭。放電時顯示電池格數，低於 16% 時改用警示色。沒有有效讀值時不顯示百分比。插拔電源即使百分比相同也會重畫圖示，百分比與圖示共用點選範圍。鎖定畫面只顯示狀態。

P10 透過 SSH 以一般使用者執行 `tests/status_bar_raster_smoke.c` 的 `--battery` 測試。測試載入裝置字型並從系統電池讀取數值，輸出桌面及鎖定畫面的狀態列像素，不需中斷桌面。一般測試另外涵蓋滿電、充電、暫停充電、放電、低電量與百分比點選範圍。

從狀態列開啟「電池」時，也會顯示目前電量對應的電池續航或充滿時間。首次讀取時顯示等待動畫，資料可用時約每 12 秒更新。充放電方向改變時立即重新查詢。視窗完全被遮住、最小化、關閉、螢幕鎖定或熄屏時停止查詢。

在系統主控台使用 `crc32 /路徑` 可重新讀取 AgenticFS 檔案，比對寫入時保存的校驗值。成功時會傳回八位十六進位 CRC-32。Agent 也可搜尋「檔案完整性」使用同一工具。

也可問 Agent「計算 `/home/agenticos/下載/安裝映像.iso` 的 SHA-256」。提供實際檔案的絕對路徑後，`cli.host_file_sha256` 會以 64 KiB 為單位讀取主機檔案，回傳十六進位摘要。工具支援空檔、二進位檔與指向一般檔案的符號連結。要校驗一段對話文字，可以使用 `cli.sha256sum`。

詢問「剩餘磁碟空間」可列出 Linux 各掛載點的可用容量。詢問「平均負載」可查看主機運作時間及最近 1、5、15 分鐘的平均負載。升級工具包時，安裝程式會在歷史版本之間共用內容、權限及修改時間相同的檔案。維護時也可執行 `/opt/agenticos/share-network-tools`。

在 Agent 詢問「虛擬記憶體」、「磁碟吞吐量」或「每核使用率」，可分別查詢 `vmstat`、`iostat`、`mpstat`。前兩項會列出開機以來的平均值及接下來一秒的取樣，`mpstat` 會逐核列出一秒內的使用率。終端機可直接使用指令自訂取樣間隔。

要單看寫入或讀取，可執行 `agenticos-monitor top-io --sort write --json` 或 `agenticos-monitor top-io --sort read --json`。Agent 和 MCP 可呼叫 `rank_io_processes`，儲存傳輸量的 `metric` 支援 `read`、`write` 和 `total`。結果的 `sort_by` 標示排行依據，`active_processes` 計算該指標非零的程序數。每次切換都會重新取樣，兩次排行的時間區間會不同。

在排行頁點選右上角的單位按鈕或按 Tab，可依序切換磁碟傳輸量、讀寫系統呼叫次數及邏輯讀寫量。左右鍵切換讀取、寫入或合計。要找出頻繁小量讀寫的程序，可用 `agenticos-monitor top-io --sort calls --json`，或以 `agenticos --local-tool rank_io_processes '{"metric":"calls"}'` 查詢。CLI 與 MCP 也支援 `read_calls` 和 `write_calls`。這三種排行會附上 `read_calls_per_sec`、`write_calls_per_sec` 和 `total_calls_per_sec`。數值來自 Linux 的 `syscr`、`syscw`，涵蓋快取、管線與通訊端，不能當成實體磁碟 IOPS。

若程式大量讀寫但磁碟活動很低，可用 `agenticos-monitor top-io --sort logical_total --json`。CLI 和本機 MCP 工具 `rank_io_processes` 的 `metric` 支援 `logical_read`、`logical_write`、`logical_total`。邏輯讀寫量依 `rchar`、`wchar` 差值計算，包含快取與管線等來源。結果的 `logical_read_bytes_per_sec`、`logical_write_bytes_per_sec` 和 `logical_total_bytes_per_sec` 可與同一筆的儲存層速率 `total_bytes_per_sec` 對照。兩者的差值不能直接當作快取命中量。

可問 Agent「哪個程序正在讀寫磁碟？」或執行 `agenticos-monitor top-io`。工具實際取樣一秒，按 Linux 核心記在各程序名下的儲存讀寫速率排序，列出最活躍的十個 PID。加上 `--json` 可取得個別速率、取樣間隔，以及因權限或程序結束而無法比較的數量。

要診斷儲存裝置是否讓應用程式等太久，可問 Agent「mmcblk0 的磁碟延遲與佇列深度」，或執行 `agenticos-monitor disk-latency mmcblk0 --json`。也可使用核心的主次編號，例如 `179:0`。工具取樣一秒，列出每秒讀寫量、平均每次讀寫量、請求次數、平均讀寫等待時間、平均佇列深度、忙碌百分比和取樣結束時的在途請求數。區間內沒有完成讀取或寫入時，對應的平均等待時間為 `null`。舊核心只提供四欄分割區統計時，仍可查吞吐量與請求次數。

可問 Agent「查 SSD 的磨耗和媒體錯誤」，或執行 `agenticos-monitor storage-health nvme0 --json`。NVMe 讀取控制器的 SMART 資料，顯示磨耗估計、備援區比例、溫度、警告位元和媒體錯誤。讀寫量以 512,000 位元組為單位向上取整，128 位元計數使用十進位字串。查詢會保留控制器的非同步事件，並回報目前身分是否有權限讀取 SMART。[NVMe SMART 規格](https://www.nvmexpress.org/wp-content/uploads/NVM-Express-Base-Specification-2.0c-2022.10.04-Ratified.pdf#page=196)

平板可用 `agenticos-monitor storage-health mmcblk0 --json` 讀取核心提供的 eMMC 磨耗區間及備援區狀態。裝置未回報的用量會顯示未知。查詢 `all` 時每頁最多四個裝置，下一頁使用 `storage-health all CURSOR`。前景與背景計畫都可透過工具查找執行相同的診斷。[Linux MMC 屬性](https://github.com/torvalds/linux/blob/v6.18/drivers/mmc/core/mmc.c#L752-L756) · [mmc-utils 磨耗代碼](https://kernel.googlesource.com/pub/scm/utils/mmc/mmc-utils.git/+/c6692d5f9bf1ab6fbf5694a0b61477621cc4d016/mmc_cmds.c)

在兩種架構的 6.18.66 QEMU 客體讀取同樣 1 MiB 的資料，NVMe SMART 讀取量都增加兩個單位。一般帳號可列出裝置並收到明確的權限狀態。Local_NVidia 實機也以一般帳號辨識兩個 NVMe 控制器。eMMC 使用與 Lenovo P10 板級核心一致的 sysfs 格式核對磨耗範圍、備援狀態和分頁。

`kernel_memory`、`swap_devices` 和 `process_limits` 直接讀取對應的 procfs 檔案，保留核心輸出的欄位與單位。

可問 Agent「查詢這個 PID 所屬的控制群組」，或執行 `agenticos-monitor cgroups PID --json`。輸出會指出程序的啟動計數、cgroup v1、v2 或混合階層、各階層的路徑與 v1 控制器。路徑以查詢端的 cgroup 命名空間為準。可另用 `process_memory_cgroup` 查看指定 PID 所屬群組的記憶體上限。[Linux 核心 cgroup 文件](https://docs.kernel.org/admin-guide/cgroup-v2.html#organizing-processes-and-threads)

活動監視器的「程序列表 → 選擇程序 → 控制群組」、`agenticos-monitor cgroups PID --limits --json` 與 Agent 工具 `cli.process_cgroup_limits` 共用查詢。可問 Agent「查 PID 42 的 CPU 額度與記憶體上限」，工具會回傳群組路徑、可見 CPU 額度、本群組額度造成的 CPU 節流週期數、群組記憶體用量與上限。CPU 額度以一個邏輯核心為 100%。記憶體用量涵蓋整個群組。畫面上的「—」表示沒有可顯示的數值，JSON 使用 `null`。桌面會核對程序啟動計數，查詢也會確認群組隸屬未變更，並標示無法讀取的限制。

要知道某個目錄還能存多少資料或建立多少檔案，可問 Agent「這個路徑的可用空間和 inode」，或執行 `agenticos-monitor filesystem-capacity /var/lib/agenticos-dev --json`。輸出會分列位元組與 inode 的總量、已用、全部剩餘，以及一般使用者可用量，並列出是否唯讀。`bytes.restricted` 與 `inodes.restricted` 分別表示一般帳號不能使用的剩餘位元組與 inode 數，均為 `free - available`。核心未提供計量時，該項顯示為 `null`。

可問 Agent「哪個程序正在監聽本機 443 埠？」或「列出本機所有監聽埠」。工具會列出 TCP 監聽埠、未連線的 UDP 通訊端及本機位址，並依目前帳號權限顯示程序名稱與 PID。需要通訊端總數時仍可查詢 `ss -s`。

從桌面左上系統選單開啟「硬體資訊」，左欄依核心回報的硬體類別列出名稱與裝置數量，右欄顯示所選類別的裝置。首次開啟時優先顯示主機板或處理器。點選裝置的「詳細內容」可查看匯流排、識別名稱、硬體版本、韌體版本、驅動程式及驅動版本。左欄末尾的「全部」可跨類別瀏覽。分類、裝置和詳細內容都有各自的捲軸，滾輪會捲動滑鼠所在區域。視窗可見時，硬體插拔與驅動程式綁定變更會自動更新清單。短時間內的多個事件會合併成一次背景掃描。視窗縮小或被完全遮住時會暫停監聽，再顯示時補掃一次。原先選取的裝置仍存在時會維持選取，也可按「重新整理」手動重查。版本欄位顯示「未提供」代表核心或裝置沒有公開該值。

點「搜尋硬體」圖示或按 Ctrl+F 可搜尋全部硬體，再點左側分類縮小範圍。輸入時即依匯流排、裝置名稱、識別碼或硬體、韌體與驅動版本的文字片段篩選。驅動程式名稱也可搜尋，英文字母忽略大小寫。首次載入或重新整理期間，符合條件的裝置會隨掃描結果出現。按 Enter 離開輸入欄以瀏覽結果，再按 Enter 可開啟詳細內容。點關閉搜尋圖示或在結果頁按 Esc 可清除條件。

終端機執行 `agenticos-monitor hardware` 可列出整份清單，加上 `--filter 'amdgpu' --json` 可依文字片段篩選並取得結構化資料。Agent 的 `list_hardware` 支援相同欄位與分頁，例如可問「列出 USB 裝置和它們的驅動」。掃描會依各裝置實際公開的 sysfs 屬性讀值，CPU 欄位可由逐核的 `/proc/cpuinfo` 補足，網卡另透過唯讀的 ethtool 介面查詢驅動與韌體版號。Agent 在同一次回答中以相同條件翻頁時共用該次清單，重查第一頁或變更條件時會重新掃描。回答結束即釋放清單。

在 Linux 6.18.66 的 ARM64 與 x64 QEMU 客體以一般帳號驗證。桌面與 CLI 分別取得 69 與 92 筆裝置，搜尋 `CPU` 時兩個架構的桌面及 CLI 均為 4 筆。原生桌面測試也核對滑鼠、Ctrl+F、Ctrl+C、Ctrl+V 和詳細內容的導覽。另以 731 筆測試資料檢查掃描期間即時出現的命中項目。

在 Linux 終端機可用 `lsusb` 查看 USB 主機列舉的周邊，用 `lspci -nnk` 查看 PCI 裝置、廠商和裝置代碼及綁定驅動。`nproc` 顯示程序可用的處理單元數，`getconf PAGESIZE` 以位元組顯示記憶體分頁大小。Agent 可用「USB 周邊」、「PCIe 裝置」、「可用處理器數」及「記憶體分頁大小」搜尋這些工具。有 PCI 匯流排的環境會提供 Agent 的 PCI 查詢。

TB-X705F 實機的一次查詢列出 621 個核心裝置節點，其中 345 個有綁定驅動。同一顆實體晶片可以公開多個節點。這台平板回報的 SoC 是 SDA450，硬體修訂版為 1.1，八個 CPU 核心的修訂版都是 r0p4。Adreno 506 的驅動是 `kgsl-3d`，內建 eMMC 的驅動是 `mmcblk`。這次查詢中沒有裝置公開獨立的驅動版本號。

Agent 根據目前與近期提問選出相關工具。需要其他能力時，可以呼叫 `find_tools` 搜尋完整目錄，取得名稱與參數，搜尋結果會保留到該次任務結束。例如「列出網路介面」、「找出這段文字含錯誤的行」或「請問新竹天氣如何」都能直接透過對話操作。

已知工具時可用完整識別碼，例如 `cli.ip_route`。搜尋也接受相容模型使用的 `cli__ip_route`。用 `cli:free` 可只找 Linux 工具，`system:` 可限定 AgenticFS 與客體核心，`desktop:` 則限定桌面工具。查無結果時會列出可用工具總數及最多 32 個完整識別碼，供模型縮小範圍。

終端機執行 `agenticos --find-tools '網路介面'` 可查工具名稱、說明與參數。可傳入 `cli.current_identity` 等完整識別碼，或用 `cli:`、`desktop:`、`system:` 瀏覽分類。加上 `--json` 會輸出與 Agent 相同的參數定義，`--limit` 可調整結果筆數，預設六筆、最多 32 筆。主機工具依本機安裝與核心介面篩選。從已解鎖的 Linux 桌面帳號執行時，會讀取該桌面公布的核心工具。無法取得核心目錄時，仍可查主機工具和內建桌面工具。前景對話依該次工作階段額外提供的互動工具由 Agent 自行登錄。查找全程只讀取工具定義。

當搜尋明確指向分頁清單、關閉紀錄或 Office 預覽時，系統會限制候選工具，避免用切換、還原或寫入代替查詢。查詢工具被排除時可回傳空清單。明列工具識別碼仍可搜尋，實際呼叫沿用原本的權限檢查。

官方 Agent 的 `--desktop-agent` 連線可用 `file_manager_tabs`、`file_closed_tabs` 查詢已解鎖桌面的資料夾位置和分頁 ID，並用 `terminal_reopen_status` 查詢終端機可還原的分頁數。這組連線不提供檔案分頁的關閉、切換、複製、重排或還原操作。

可用 `agenticos --find-tools 'app:壓縮檔管理員 multi:列出|搜尋|測試' --json` 一次取得清單、檔名搜尋與完整性檢查工具。使用 `agenticos --find-tools 'app:UART 串列埠工具 重新掃描'` 可查詢連接埠列舉工具。這些簡稱只在指定應用程式後生效，受限的 MCP 工作階段只會看到已授權的工具。

指定單一套件後，可以省略工具名稱中第一個底線前的部分。例如 `agenticos --find-tools 'app:development.table join'` 會找到 `table_join`。既有用途詞組也可以省略獨立的套件關鍵字，例如 `app:JSON 工具 列出鍵名` 對應 `json_keys`。同一套件的多項操作可用 `agenticos --find-tools 'app:development.json multi:rank | list keys | compare records' --json` 一次查詢。完整名稱優先，其次是操作簡稱，最後是用途詞組。操作仍受命名空間、參數、工具清單和連線權限限制。若指定的操作已停用，查詢會排除該操作，避免誤選描述相近的工具。套件前綴萬用字元維持原有搜尋方式。

需要先比較候選工具時，在整段查詢最前面加上 `brief:`。例如 `agenticos --find-tools 'brief:multi:app:development.json | cli.table_query' --json` 只回傳每個候選的完整識別碼 `id` 與參數名稱陣列 `params`，保留排名、分項位置和續頁資訊。省略 `--json` 時每行顯示一個工具及其參數。以 `agenticos --find-tools cli.json_tools --json` 取得選定工具的說明、參數限制與列舉選項。

按需 MCP 的 `agenticos.search` 可傳 `{"query":"brief:","limit":12}` 一次比較 12 項工具摘要。省略 `limit` 時沿用服務設定，未設定時每頁三項。未指定 `--page-size` 的服務接受摘要每次最多 128 項、完整規格最多三項。指定 `--page-size` 時，兩種查詢都以該值為上限。請使用回覆中的 `next_offset` 續查，避免跳過被分頁上限截短的結果。筆數須為 1 到 128 的整數，搜尋範圍仍受允許與排除清單限制。

內建 Agent 的 `find_tools` 用同一前綴預覽時，不會把候選加入下一輪模型的工具清單。傳入不含前綴的完整識別碼才載入該工具。若預覽有 `next_offset`，可用原查詢與該位置呼叫 `list_tools` 瀏覽後續名稱。內建 `list_tools` 和一般 MCP 的 `desktop.list_tools` 在 `brief:` 模式會附帶與 `tools` 索引對應的 `params`，每一項都是該工具的參數名稱陣列。一般 MCP 的 `desktop.find_tools` 摘要另附 `mcp_name`，按需 MCP 的 `agenticos.search` 摘要另附 `name`。兩種模式均遵守連線的允許與排除清單，調用前用 `id` 查回完整規格。

單獨查詢以底線連接的工具名稱（例如 `office_read`）時，系統會忽略大小寫並精確比對。若該平台沒有此工具、權限不足或不符合篩選條件，分項的 `task_offsets` 會是 `null`。例如 `agenticos --find-tools 'brief:first:試算表統計 | 簡報預覽 | json_keys' --json` 會按各項用途查詢，缺少 Office 工具時仍可找到 JSON 工具。若需指定命名空間，可使用 `cli.json_keys`。

若每項工作只需要一個工具，可執行 `agenticos --find-tools 'brief:first:app:development.json | cli.json_tools | app:development.table' --json`。每項只取權限與可用性篩選後的首選。前兩項共用同一工具時，結果只列兩筆，`task_offsets` 為 `[0,0,1]`。查無結果、未獲授權或已完成的項目保留原位置並標示 `null`。也可在待辦清單前單獨放一行 `first:`。需要更多候選時改用 `multi:`。兩種模式均支援 CLI、桌面 Agent、一般 MCP 和按需 MCP。

多步工作可用 `agenticos --find-tools 'multi:app:development.json | app:development.table | cli.data_codec' --json`。桌面工具目錄、Agent 的 `find_tools` 和 `list_tools`、一般 MCP 及按需模式的 `agenticos.search` 共用此語法。每次最多六項，以 `|` 分隔。各項按用途、應用程式、參數或工具 ID 分開搜尋，每輪各取一個尚未出現的工具，再依合併結果分頁。`cli:multi:文字統計 | 計算機` 會將全部項目限制在 CLI。搜尋沿用各連線的權限與可用性檢查，不執行工具。空項目、超過六項或巢狀查詢不回傳工具。

內建 Agent 收到整則都是 2 至 6 項清單的新提問時，也會分項挑選工具。每行用 `- `、`* `、`• `、`1. `、`1) ` 或 `1、` 開頭。含直線符號或混合一般段落的訊息沿用原本的整則搜尋。

工具目錄、Agent 的 `find_tools`／`list_tools`、終端機與 MCP 的 `agenticos.search` 共用參數篩選語法。

若手上已有多個欄位，想找出不必再補欄位的工具，可用 `inputs:`。例如執行 `agenticos --find-tools 'brief:cli:inputs:text,pointer,mode=sort app:development.json'` 會列出 JSON 排序、依路徑取值、列出鍵名等工具與各自需要的欄位。呼叫時只傳該工具宣告的參數。查詢中只需填欄位名稱和已知的列舉選項，請勿填入文件內容。篩選不會檢查資料內容是否有效。

每組 `inputs:` 接受 1 至 64 個互異欄位，工具至少需要其中一欄，所有必填欄位都須在清單內。若工具使用帶有 `=選項` 的欄位，該欄必須明列支援此選項。可疊加 `param:pointer`，只找需要路徑的工具。用 `ids:` 或 `brief:` 縮短回覆，選定後再用 `options:` 取得列舉值。

已有一組參數時，用 `agenticos --find-tools 'cli:args:text,mode=sort app:development.json'` 可找出只需要 `text` 和 `mode` 且明列支援 `sort` 的工具。欄位順序不限，名稱不可重複。用 `args:()` 只列無參數工具。若只知道部分欄位，改用 `param:text param:mode=sort`，或以 `param:*=sort` 查任一欄位有該選項的工具。未列舉的自由輸入值不做推測。搜尋不會執行工具，MCP 仍只回傳該連線獲准使用的項目。

在「工具執行紀錄」點搜尋圖示或按 F6，可切到「Agent 工具目錄」。可用關鍵字、完整識別碼或 `cli:`、`desktop:`、`system:` 分類搜尋。結果可捲動，點一列即可查看說明、必要參數與可選值。使用鍵盤時，按 Enter 離開搜尋欄，再用方向鍵選取並按 Enter。詳細頁右上角的圖示可複製查閱指令，Ctrl+C 也可複製。按 Esc 可逐層返回，原先的工具執行紀錄會保留。目錄與終端機共用查找規則，搜尋期間顯示等待動畫。

供應商省略命名空間時，Harness 可由完整識別碼認出工具，或由該輪已提供且在目錄中唯一的名稱補足。已知工具的參數不符時會回傳正確定義，並在紀錄標示「未派送」，模型須以新呼叫 ID 重送。已查出的工具在可用時會繼續顯示於後續回合。`list_tool_results` 也接受完整識別碼，可分開查閱同名工具的結果。

參考 NR-Intern 的原生工具登錄方式，工具定義可共用，可用狀態則在搜尋、建立模型工具清單與派送前分別核對。服務相依快取建立或開發工具安裝完成後，同一段回答就能搜尋到對應工具。工具停用或移除時，後續模型回合會更新清單，已送回的舊呼叫會在派送前再次驗證。若仍不可用，工具紀錄顯示「未派送」。有效工具清單相同時會沿用上一次的模型工具 JSON。

Agent 先依提問排序，再確認候選 CLI 在這台裝置是否可用。同一次回答內，共用執行檔的工具會重用探測結果。以 P10 的本機測試模型量測，一般問候的工具準備時間從 0.76 降至 0.34 毫秒，明確要求列出完整備援目錄時從 0.99 降至 0.91 毫秒。

前景對話與背景計畫共用工具定義。參考 NR-Intern 的工具檢索方式，英文描述詞首次需要時整理，後續搜尋共用結果。客體更新工具清單時使用新定義。ARM64 Linux 測試的 91 項工具中，301 組查詢在五種結果上限下的排名一致。已整理描述時，英文查詢中位數由 82.33 降至 36.93 微秒，中英混合由 91.71 降至 50.61 微秒。首次英文查詢因要整理描述詞，由 61.33 增至 106.83 微秒。

UDP 取樣使用協定、封包及緩衝區等詞作為搜尋別名。指定 PID 的缺頁率由 `pidstat` 優先處理。查詢 UDP 緩衝區錯誤的累計值仍對應 `nstat`，查詢取樣期間的丟包則對應 `udp_activity`。

Harness 在派送前會驗證整批呼叫的格式。參數 JSON 不完整、欄位型別不符，或不同操作共用呼叫 ID 時，整批退回模型修正，每次回答最多重試兩次。供應商明確回報輸出長度上限時，Harness 會清除未完成的畫面文字，並在同一重試預算內要求一次更短的回覆。重送已完成的 ID 與相同參數時，會沿用先前的呼叫與結果配對。每批最多八個呼叫，每次回答最多執行六批，達上限後仍會送出一次只整理現有結果的回合。工具 JSON 清單由同一回答內的各回合重用，新增可見工具時才重新產生。

Responses 與 Claude 共用模型連線重試，做法參考 NR-Intern。供應商忙碌、閘道逾時或串流在輸出前中斷等暫時性錯誤，會沿用同一份請求，最多重試兩次。已完成工具的輸出會隨同請求送出。若已收到模型文字、推理片段或工具呼叫後才中斷，回報原錯誤，先前保存的工具結果仍可查閱。系統遵守五秒內的 `Retry-After` 等待指示。若等待指示更久或額度已耗盡，就直接回報狀態。使用者可在等待期間停止，臨時對話仍受原期限限制。

Responses 必須收到已分隔的 `response.completed` 事件與回應本體，才確認文字與工具批次。終態需確認串流期間出現的工具呼叫。若終態只確認其中一部分，Harness 會退回整批，在同一重試預算內最多要求重送一次。已取得的完整回覆文字會補回串流未送達的末段。臨時語音對話遇到供應商錯誤時會清除未完成的文字，已完成的對話紀錄仍可在原模式查閱。[Responses 串流事件](https://developers.openai.com/api/reference/resources/responses/streaming-events)

Claude 的回覆文字會隨串流抵達而顯示。Harness 收齊工具參數、各內容區塊的結束事件及整則訊息的 `message_stop` 後，才依 `tool_use` 狀態派送工具。中途斷線或缺少結束事件時，該批工具不會執行。若相容供應商回傳完整 JSON，仍可在整份回應下載並通過驗證後使用。遇到上下文長度上限會沿用既有的上下文縮減流程。[Claude 串流事件](https://platform.claude.com/docs/en/build-with-claude/streaming) · [Claude 結束狀態](https://platform.claude.com/docs/en/build-with-claude/handling-stop-reasons)

一般與臨時對話參考 NR-Intern 的做法，在第一次送出前會限制附帶的對話內容。一般模型以 64 KiB 為對話預算，系統隨附的 llama.cpp 使用 12 KiB。一般對話會先為已啟用的全局記憶與目前問題預留空間，再選取能放入的最近問答。位元組依完整 JSON 編碼計算，包含換行與引號等字元的跳脫。若全局記憶與目前問題合計已超出預算，兩者仍完整送出，較早的問答可按需回查。臨時對話只計入自己的問答。

歷史超過預算時，若第一組提問與回答合計在剩餘對話預算的八分之一以內，且仍放得下最近一組完整問答，Agent 會同時帶入兩者。這讓開場的需求和後來的更正能一起送給模型。過長的開場及中間省略的討論可用 `read_conversation` 搜尋。此選取在本機完成，沿用原始對話存檔。[Codex 上下文壓縮實作參考](https://github.com/openai/codex/blob/main/codex-rs/core/src/compact.rs)

最近問答的起點會盡量對齊固定的訊息位置，避免相鄰回合反覆改寫請求前綴。對齊最多額外省略對話預算的八分之一。模型、工具定義、供應商路由與快取有效期限也會影響實際命中。[OpenAI 提示快取](https://developers.openai.com/api/docs/guides/prompt-caching)

一般對話超過預算時，新提問若含明確引文或技術識別碼，例如 `Local_NVidia` 或「原始決策」，Agent 會搜尋同一對話被省略的訊息。查找優先採用符合最多線索的問答，分數相同時選較近的一輪。如果其他問答含有第一輪未找到的線索，最多附帶各一則片段。一般訊息可全文比對，超過 32 KiB 的長訊息優先搜尋開頭和末尾，總掃描量最多 512 KiB。片段與原文位置依 JSON 跳脫後的大小合計，額外上限為 1 KiB，並附在目前提問內。此方式保留前面穩定的問答前綴。用 `read_conversation` 搭配片段的 `read_cursor` 和空查詢可直接讀原文，若配對的另一側未附帶，`related_read_cursor` 可讀取該則提問或回答。原文逐頁回傳，每頁最多 4 KiB。供應商回覆上下文超限時，重試會移除附帶片段並保留使用者原文。臨時對話沿用獨立的上下文。

當提問沒有明確引文或技術識別碼時，Agent 可用中文、日文、韓文和英文的自然語句查找同一對話中省略的問答。中日韓語以連續四字為主，也採用有空格分隔的短韓文詞。英文忽略常見問句用語，以不區分大小寫的完整單字比對，並支援混合語言的提問。比對會略過保留訊息已出現的線索，候選問答至少要命中兩個其餘線索。只有技術識別碼且未找到完全符合的原文時，也會用剩餘的掃描額度嘗試自然語句比對。這些查找合計沿用 512 KiB 上限及原文片段的位元組預算，片段仍放在當前提問。做法參考 NR-Intern 以字組覆蓋率檢索記憶的設計。

以 460 輪合成對話重播，超出預算後仍能保留首輪原文。在 64 KiB 預算下，264 組相鄰請求中有 198 組連最近問答的起點也相同。12 KiB 預算下則有 317／422 組。採用單純由後往前填滿預算的對照組，兩者均為零組。這項量測比較本機組成的請求，供應商的實際快取命中率可在「使用量」查看。

可在一般對話側欄的「⋯」選「壓縮上下文」。Harness 以目前設定的 AI 供應商分批摘要較早已完成的問答，保留最近兩則提問及其後的原文。較早問答的原始位置仍可用搜尋、匯出及 `read_conversation` 查閱。摘要請求只帶對話文字，使用者可停止壓縮。所有摘要批次成功後才更新存檔。之後可再次壓縮新完成的問答，或選「清除上下文摘要」恢復一般對話的上下文選取規則。 [Codex App Server 手動壓縮](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md)

從已解鎖的桌面帳號執行 `agenticos --conversation-compact start 對話識別碼` 可送出壓縮要求，其回傳表示桌面已接受。執行 `agenticos --conversation-context --thread 對話識別碼 --summary --json` 可核對已儲存的摘要與原文位置。`compacted_through` 為摘要涵蓋的最後一則原始訊息位置，從 1 起算。當預覽的預算放得下摘要時，另回報 `context_summary_bytes`。使用 `agenticos --conversation-compact reset 對話識別碼` 可清除摘要。

從「系統設定 → 系統 → 使用量」可預覽目前一般對話會帶入的完整歷史訊息、另附的舊訊息片段數，以及全局記憶與問答合計占用的 KiB。開啟視窗或按重新整理圖示、F5 時會計入聊天草稿。切換對話、切換模型或收到新回覆後，會以已儲存的訊息重新計算。預覽在本機使用與 Agent 相同的歷史選取規則，草稿不寫入紀錄。系統指示、當輪工具紀錄及供應商回報的 token 用量各自計算。[Codex 上下文狀態參考](https://developers.openai.com/blog/codex-for-documentation-dagster)

終端機可執行 `agenticos --conversation-context --json` 預覽目前已儲存的對話。`dialogue_bytes` 包含全局記憶、問答與附帶片段，`global_memory_bytes` 是其中全局記憶訊息的序列化大小，停用一般對話記憶或尚無記憶時為零。加上 `--local` 可套用內建本機模型的 12 KiB 預算，`--stdin-draft` 可把 UTF-8 草稿從標準輸入計入。`recalled_history_messages` 顯示草稿預計附帶的較早訊息片段數。原生桌面服務的資料存於 `/var/lib/agenticos-dev/home/.local/share/agenticos`，可從具備該目錄讀取權限的帳號使用 `--data-dir` 指定。此命令可離線執行。

「使用量」與終端機的 `last_reply_usage` 也會顯示目前對話最近一次完成回覆的模型輸入用量，包含完成該次回覆的執行中，工具前後各模型回合的已回報用量。Responses 使用回應中的輸入與快取 token，Claude 的輸入總量包含一般輸入、建立快取的輸入及讀取快取的輸入。命中率以明確回報快取讀取量的回合所使用的輸入 token 為分母。沒有快取讀值時顯示「—」，JSON 的 `cache` 為 `null`，供應商明確回報零命中時則顯示 0。臨時對話及背景計畫的用量不寫入這個欄位。[Responses 快取診斷](https://developers.openai.com/api/docs/guides/prompt-caching/diagnostics) · [Claude 提示快取](https://platform.claude.com/docs/en/build-with-claude/prompt-caching)

使用量視窗可用滑鼠、觸控或左右方向鍵切換「最近回覆」與「對話累計」。累計值隨一般前景對話的完成回覆保存，依各回合回報的 token 加總。已知快取讀取量除以同一批回合的輸入 token 總量，即為累計命中率。舊存檔從保留的最近一筆讀值開始累計，分支從本身的新回覆開始計算。臨時對話與背景計畫各自獨立。`agenticos --conversation-context --json` 的 `conversation_usage` 可取得相同的累計讀值。

前景回覆的 `last_reply_usage`、`conversation_usage` 與計畫的 `model_usage` 共用輸出統計。供應商有回報輸出時，`output.reported_rounds` 表示有輸出讀值的回合數，`output.output_tokens` 表示那些回合的輸出總量。輸入和輸出的回報次數可以不同。Claude 串流各段的輸出讀值採用最後回報的累計值，每次模型呼叫只登記一次。若沒有任何輸出讀值，JSON 省略 `output`，舊資料也不會補零。

`output.reasoning_tokens` 已包含在輸出中。只有推理量介於零與該回合輸出量之間的回合才計入 `output.reasoning_rounds` 與 `output.reasoning_base_tokens`。例如三回合輸出 240、180 和 120 tokens，若僅前兩回合回報 120 和 48 個推理 tokens，則推理占比為 168 ÷ 420，即 40%。沒有推理回報時 `reasoning_rounds` 為零，桌面以「—」呈現未知讀值。需要從獨立紀錄統計時，可用[模型用量報表](apps/usage-report/README.md)、`agenticos --usage-report` 或本機 MCP 的 `usage_report`。

桌面通訊保留原先的輸入用量封包，有輸出時再傳 `output-v1` 或 `total-output-v1`。識別碼後的六個整數依序為總回合數、已回報輸出的回合數、輸出量、已回報推理的回合數、這些回合的輸出量與推理量。桌面須核對對話查詢序號或計畫識別碼與總回合數，並以新快照取代先前讀值。

ARM64 與 x64 的隨附 llama.cpp 均在隔離的 Linux 容器完成串流驗證。以小型 TinyStories 模型測試，首筆請求快取讀取為 0／339 token，第二筆沿用開頭並變更末尾，快取讀取為 310／341 token（90.9%）。雲端供應商欄位使用模擬回應驗證。[TinyStories 測試模型](https://huggingface.co/ggml-org/models-moved/blob/main/tinyllamas/stories260K.gguf)

本地模型的工具清單會把固定工具放在前方，按任務載入的工具接在後方。在 ARM64 與 x64 Linux 容器中，以 TinyStories 權重和隨附的 Qwen4 對話範本測試兩次連續請求。兩次都提供 `find_tools` 和 `system_info`，第二次把 `calculate` 換成 `curl`。每組從冷快取開始，兩種架構的第二次請求都由 182／1,783 token 命中（10.2%）提升至 706／1,783（39.6%）。這項測試量測工具切換時的提示快取，模型回覆品質與實機延遲需另行量測。

一般桌面對話使用 Claude 官方 Messages API 時，會標記穩定的系統指示，並在系統指示固定的回合讓 Claude 自動更新對話快取位置。上一輪已保存的問答也會標記一個斷點，讓暫時附在最新提問的舊對話引用變動時，仍可重用前面相同的內容。若回合需附上重試或續接等臨時系統指示，只有其前方的穩定部分會被標記。Claude 使用預設五分鐘快取，寫入與讀取依供應商費率計算。OpenAI 官方 Responses API 使用對話識別碼的雜湊作為 `prompt_cache_key`，同一對話在後續回合與重試使用相同鍵。最後仍由供應商依模型、前綴及可用期限決定是否命中。[Claude 提示快取](https://platform.claude.com/docs/en/build-with-claude/prompt-caching) · [OpenAI 快取路由](https://developers.openai.com/api/docs/guides/prompt-caching) · [Codex 快取鍵測試](https://github.com/openai/codex/blob/main/codex-rs/core/tests/suite/prompt_cache_key.rs)

已儲存的背景計畫使用 OpenAI 官方端點時，草擬、逐步執行及重試共用依計畫 ID 產生的快取鍵。複製計畫會取得新 ID 和新鍵。使用 Claude 時，快取範圍到固定的草擬或執行指示為止。各輪仍重新取得進度、裝置讀值及已允許使用的全局記憶。計畫的用量獨立於前景對話的統計。

計畫把草擬時可用的驗收工具清單、語言、目標、使用者補充及回合上限排在裝置讀值與進度之前。若下一輪只有讀值或進度改變，支援前綴快取的引擎可沿用這段相同內容。變更目標、補充或工具清單時，下一輪會使用新內容。

以同一組 Linux 計畫內容在 ARM64 與 x64 容器重播，使用隨附 llama.cpp 和 TinyStories 測試權重。每組從冷快取開始，第二輪改變剩餘空間與回合數。含五個驗收工具的草擬內容由 22／1,158 提升至 1,112／1,158 個快取 token，執行內容由 22／281 提升至 154／281。兩種架構的讀值相同。量測範圍是計畫 JSON，完整對話還會包含系統指示、已啟用的全局記憶與模型範本。可設定 `AOS_PLAN_CACHE_FIXTURE` 為空目錄，執行 `plan_prompt_keeps_stable_fields_ahead_of_live_readings` 測試，取得供 llama.cpp 重播的合成請求。

點計畫詳細頁右上方的「計畫模型用量」圖示，可查看已回報回合數、輸入與輸出 token、其中的推理量及快取讀取比例。計畫執行中會隨回合結果更新。也可從同頁匯出 Markdown 報告，或執行 `agenticos --plan-status 計畫識別碼 --json`，可查詢該計畫累計的模型輸入、輸出、推理和快取用量。`model_usage.rounds` 計入已接受結果的模型呼叫，包含排程重試，工具讀值不計入。報告的命中率只採計供應商明確回報快取量的回合。舊計畫尚無統計時，JSON 的 `model_usage` 為 `null`。複製計畫會從頭計數。

Responses 的工具清單先列桌面、再列系統，最後列按需發現的 CLI。每個分類都先列固定工具。在測試對話中首次加入 `cli.sha256sum` 時，新舊兩次請求的工具 JSON 共同開頭由 17 增至 2,073 位元組。接著加入 `desktop.get_weather` 時，共同開頭由 1,256 增至 1,513 位元組。Claude 與本地 llama.cpp 共用固定工具優先的排列規則。Claude 的已儲存前景對話會在最後一個固定工具標記快取斷點，後方工具可隨任務增減。實際讀取的快取 token 以供應商回報為準。[Claude 工具快取](https://platform.claude.com/docs/en/build-with-claude/prompt-caching)

若自訂 Responses API 支援快取路由，例如 llmproxy，可在「系統設定 → AI 供應商」開啟「依對話快取鍵路由」。每個自訂端點預設關閉，也可用 `agenticos --provider-setup cache-routing installed on` 或 `off` 調整。桌面開關會即時重新載入設定。對話鍵依端點與對話產生，臨時對話及背景計畫不傳送鍵。切換供應商時選擇保留設定，日後切回即沿用原選擇。更換端點網址後須重新開啟。可在「使用量」查看供應商實際回報的快取讀取量。

超出預算的原始訊息可透過 `read_conversation` 在目前對話搜尋及分頁讀取。若只記得幾個線索，例如「平板 韌體」，Agent 可以用 `matches:0` 搜尋同時包含這些詞的訊息，順序不限。可用空白分隔一至八個關鍵字，每頁最多六則摘要，從最新訊息開始排列。摘要取自第一個關鍵字附近，可用該筆的 `read_cursor` 搭配空查詢讀取對應原文。搜尋完整片語則從游標 `0` 開始。兩種搜尋都忽略英文字母大小寫，用 `next_cursor` 與原查詢繼續。讀取原文時，`start_cursor` 搭配空查詢可跳回同一則訊息的開頭。

若最近一組完整問答因長度被省略，且目前還有對話空間，Agent 會在目前提問前附上那組問答的原文片段。回覆較長時可附開頭和結尾，空間較少時優先保留原提問與回覆結尾。片段沿用原訊息的 `read_cursor`，用 `read_conversation` 可查閱完整內容。一般對話仍優先採用符合新提問明確線索的歷史片段。新增片段使用既有位元組預算及已保留的對話範圍，臨時對話只從自己的記憶體取得原文。「使用量」與 `agenticos --conversation-context --json` 會把片段計入一般對話的預覽。

如果線索分散在同一輪的提問與回覆，例如提問寫「P10」，回覆只寫「韌體」，可用 `turns:0` 查詢「P10 韌體」。每筆結果分別附上提問和回覆的摘要與 `read_cursor`，可用空查詢讀取任一側原文。每頁最多六組，依時間由近至遠排列。只有緊鄰的使用者提問與助理回覆才會配成一組。

知道原文位置時，可在目前對話直接輸入「比對 `at:18:0` 與 `at:27:0`」。第一個數字是從 1 起算的存檔訊息序號，第二個數字是從 0 起算的 UTF-8 位元組位置。Agent 優先加入最多兩處指定位置的原文片段，並用相同位置續讀。一般對話和臨時對話都各自從當前對話解析位置。即使原文仍在近期紀錄，引用片段也會標出訊息序號供模型定位。這些片段與一般歷史查找共用現有的位元組預算。

`agenticos --conversation-search 文字 --json` 的訊息命中項目含對話 `id` 和 `read_cursor`。可在該對話用回傳位置提問。`agenticos --conversation-context --json --stdin-draft` 的 `recalled_read_cursors` 列出草稿預計附帶的原文位置，同一份預覽也供桌面的使用量視窗計算片段數。

臨時對話只查閱該次對話的記憶體，原文沿用 30 分鐘期限。供應商明確回報輸入超限時，Harness 仍可縮短一次後重試，保留目前的問題、系統指示與已完成的工具配對。[OpenAI 錯誤代碼](https://developers.openai.com/api/docs/guides/agents-api/errors)

前景 Harness 參考 NR-Intern，在送出下一個模型回合前依 JSON 跳脫後的大小控制同一次回答的工具輸出。一般模型的工具輸出預算為 96 KiB，本機 llama.cpp 為 12 KiB。超過預算時，先為各筆結果保留續讀參照，再以剩餘空間保留最近取得的完整輸出。較早的長結果視空間附上最多 256 位元組的 UTF-8 預覽，可用 `read_tool_result` 從提供的位置續讀。本機模型使用較小的續讀頁。工具呼叫與結果仍按原編號配對，正式紀錄保留原文。

明確收到輸入超限時，一般模型會以 32 KiB 的工具輸出預算重試一次，本機 llama.cpp 會用 6 KiB。最後一個整理回合只有在空間足夠時才補回完整結果。使用合成讀值模擬一般及臨時對話的本機模型，首次送出工具輸出由 66,160 降至 12,159 位元組。一般模型測試由 132,320 降至 94,645 位元組。另以六筆結果模擬供應商回報輸入超限，重試的歷史 JSON 由 70,473 降至 27,068 位元組。

在本機以最佳化建置及 200 組合成問答交錯量測九輪，對話 JSON 由 1,396,460 位元組降至 62,958 位元組。採用本機模型預算時為 6,764 位元組。整理問答及完成 JSON 序列化的時間中位數由 738.4 微秒降至 74.8 微秒和 6.8 微秒。

同一批中連續的唯讀效能取樣可並行，例如記憶體回收、核心網路接收、程序 I/O 和 CPU 用量。同一服務程序內的前景對話、背景計畫與單筆主機診斷共用一至四個取樣名額。可用 CPU、系統負載、記憶體壓力與設定上限會影響名額數量。結果依原呼叫順序回傳，個別取樣失敗時仍會保存其他結果。這套分組沿用 NR-Intern 的連續唯讀分組方式，桌面操作、核心通訊與工具搜尋依序執行。一般對話會合併保存連續的查詢結果，在修改桌面、執行可能改變客體狀態的操作，或進入下一個模型回合前寫入磁碟。同批後續工具仍能續讀已取得的資料。臨時對話將紀錄留在記憶體。

當其他批次尚未取得名額時，已在執行的批次會讓出補位機會。等待中的批次收到釋出通知後會重試，最長每 250 毫秒重新檢查一次。負載上升時讓已派送的查詢完成，再依新上限派送。等待期間取消不會寫入已派送紀錄。此限制不涵蓋其他程序內獨立啟動的 CLI、MCP 服務或模型推論執行緒。

前景對話會在同一模型回合的連續唯讀取樣中合併工具名稱與參數完全相同的呼叫，即使依並行上限分組也可沿用已完成的樣本。每個呼叫依原編號保留完整結果，可用既有的續讀工具查閱。共用的結果加上 `sample_from_call_id`，避免把一次取樣當成多次觀察。其他操作與下一個模型回合會重新開始取樣。畫面上的等待動畫反映實際執行中的工具。

檔案屬性、權限、連結目標、掛載點及容量等唯讀查詢也可並行，沿用相同的工作數量上限、原呼叫順序和進度提示。相同工具與參數可在連續查詢中共用一次結果。工作區或桌面操作會結束這一組查詢，之後重新讀取。若回覆中斷，可以重新執行相同查詢取得新讀值，工具紀錄會保留先前結果未知的項目。

一般前景對話中，須寫入工具紀錄的循序查詢結果會在下一個工具開始前保存到檢查點。並行取樣則在個別結果回傳時保存，包含共用該筆取樣的呼叫。正常完成時依原呼叫順序合併，之後移除檢查點。服務中斷後重開時，Harness 會把同一提問尚未合併的結果補回工具紀錄，使用者可接續提問並讀取原始結果。臨時對話的工具結果保留在記憶體。

在 macOS、ARM64 與 x64 Linux 上，測試在其中一項取樣仍執行時強制終止程序。重新開啟資料庫兩次後，原提問、已完成結果及其共用呼叫均可查閱，且各只保留一份。兩種 Linux 架構另以實際的 `agenticos-monitor` 驗證一般與臨時對話的取樣順序及紀錄隔離。

以 ARM64 與 x64 Linux 的實際 `agenticos-monitor` 驗證，五個相同的 `cgroup-pressure` 查詢共啟動一次子程序。指定不同 PID、變更介面語言後，以及下一個模型回合，均另行取樣。另以兩個工作槽測試跨組共用與錯誤結果的保存順序。

使用實際的 `agenticos-monitor` 執行上述四項約一秒的取樣，在 OrbStack 交錯測量新舊版七輪。一般對話的中位數在 Linux ARM64 由 2.008 降至 1.006 秒，在 x64 轉譯環境由 2.046 降至 1.043 秒。臨時對話分別由 2.010 降至 1.007 秒、由 2.023 降至 1.015 秒。計時包含四項取樣、隨後的桌面設定操作與工具結果處理，模型使用固定測試回覆。將 ARM64 測試程序限制為兩個核心後，四項取樣以兩組完成，結果與進度順序亦通過核對。

一般對話送出客體變更前，會把待確認的工具紀錄與同批已完成的查詢一併存檔。收到客體的成功或明確拒絕回覆後補上結果。連線中斷、回覆逾時、回覆格式錯誤或客體回報磁碟 I/O 錯誤時，`list_tool_results` 仍可查到結果未知的紀錄。這項紀錄跨服務重啟保留。同一對話再次提出結果未知的相同操作時，Harness 只讀取目前檔案內容、目錄類型或路徑是否存在。若已達到要求的狀態，就回報「已驗證現況」並保留原操作紀錄。觀察結果不足時維持未知。臨時對話的紀錄只在單次回答期間留於記憶體。這個流程參考 NR-Intern 的派送紀錄及未知結果回復。

在 x64 與 ARM64 的 QEMU 客體上，測試代理在核心完成 `mkdir`、`write` 與 `rm` 後破壞回覆。重開主機資料庫後，兩種架構都只收到 `stat`、`cat`、`stat` 三個唯讀請求，核對了目錄、完整檔案內容及已移除的路徑。

參考 NR-Intern 對已成功操作的重送處理，同一次回答內即使模型更換呼叫 ID，相同目標的 `create_plan` 也會回傳先前建立的計畫。若客體已確認成功的 `mkdir`、`write` 或 `rm` 被重送，Harness 會先唯讀查驗。狀態相符時回傳 `already_applied`，無法查驗時回傳 `verification_unavailable`，兩種情況都不再派送原操作。查驗確認狀態已變更時，仍可執行新請求。重用結果會回傳 `previous_call_id`，持久工具紀錄保留實際執行的結果。

一般對話中的計畫、語言與 App 變更會把桌面狀態和工具結果一起存檔。提交前中斷時，服務重啟後可從原提問查到尚未套用的操作。原生 App 建置在啟動編譯前另記下派送狀態，可用 `agenticos --tool-log --watch --state running --json` 查看。建置結果尚未保存就中斷時，工具紀錄會顯示「結果未知」。成功保存的工具結果優先於派送檢查點。這項復原規則沿用 NR-Intern 的工具稽核設計。

同一回答中，若工作區兩次明確拒絕對同一路徑的相同操作，Harness 會先唯讀核對當前的拒絕條件。例如父目錄仍不存在時，會回傳 `repeated_rejection` 與先前的呼叫編號，避免再次派送寫入，以及寫入兩筆對應的磁碟紀錄。父目錄建立、目標狀態改變或錯誤與檔案內容有關時，仍可執行修正後的操作。這項處理參考 NR-Intern 的重複錯誤判定。

Agent 透過 `cli.host_file_present` 開啟、預覽或定位本機檔案時，會在派送前記下待確認狀態。收到桌面回覆後，工具紀錄會區分已接受、明確拒絕、未派送與結果未知。桌面接受表示收到操作，應用程式載入狀態需要另外查詢。若回覆遺失，同一提問及接續作業中的相同路徑與動作會回傳原結果參照，讓 Agent 可以核對視窗與檔案分頁。臨時對話的紀錄只留在當次回答的記憶體。

x64 與 ARM64 Linux 虛擬機以本機模擬模型和桌面端點驗證。端點收到第一筆定位請求時，磁碟已存在待確認紀錄。端點關閉連線後，相同定位未再次派送，接著提出的預覽仍收到桌面確認。CLI 也能依結果狀態查閱這兩筆操作。另以重開資料庫驗證接續提問中的行為。

用 x64 與 ARM64 QEMU 客體測試，模型提出八次檔案變更請求，其中三筆重送只觸發唯讀查驗，五筆實際派送變更。測試也先覆寫檔案，再還原含換行與定位字元的原內容。兩次相同計畫請求都回傳同一個計畫 ID，重開資料庫後只讀到一份計畫。

對話模式與助理模式在工具開始時顯示名稱與等待動畫。並行查詢每完成一項，狀態文字便更新為還在執行的工具。整組完成後回到等待助理回覆。畫面收到的是工具名稱，詳細參數與結果仍由原有工具紀錄處理。

在「工具執行紀錄」點執行狀態旁的圖示，或按 F7，可查看這批尚在執行的工具。清單逐列顯示工具名稱與命名空間，並以桌面收到開始通知的時間計算已等待多久。部分工具完成時，清單移除已完成項目，批次計時繼續。工具全部結束後，頁面顯示目前沒有執行中的工具。按 Esc 或返回圖示可回到原有紀錄與篩選。搭配舊版服務時，桌面仍會顯示原有的工具名稱提示。執行狀態參考 NR-Intern 的工具開始、更新與結束事件。

「執行中的工具」右上方提供「停止回覆」圖示。按下後顯示正在停止，沿用對話內的停止流程。

助理模式側欄底部的「工具執行紀錄」可查閱目前對話，最新紀錄列在最上方，向下捲動可查看較早的紀錄。視窗顯示執行中的工具，以及已回傳、失敗、未派送、結果未知與已查驗現況等狀態。完成的工具會記錄耗時，並行取樣由各工作分別計時。舊紀錄、未派送、直接重用取樣及沒有回覆的客體變更會以「—」顯示。耗時會隨結果留存，`list_tool_results` 也可回傳 `duration_ms`。背景讀取期間會顯示等待動畫。切換或刪除對話會清除原有清單，並載入目前對話的紀錄。桌面接收工具名稱、命名空間、狀態及耗時。臨時對話仍沿用記憶體保留期限。

點選紀錄可查看當時保存的工具輸出。結果以純文字呈現，長內容依 UTF-8 邊界分頁，每次讀取約 4 KiB。新增紀錄後仍會開啟原先選取的結果。憑證金庫紀錄只顯示工具狀態與耗時。切換對話、鎖定畫面或離開詳情時，桌面會清除已載入的結果。

在工具結果詳情點搜尋圖示或按 Ctrl+F，可在原始 JSON 內跨頁尋找文字。輸入後會顯示搜尋動畫，找到時跳到該頁並高亮。可點上下箭頭，或用 F3、Shift+F3 找下一筆及上一筆。按 Esc 關閉搜尋，保留目前頁面。搜尋區分大小寫，上限為 256 個 UTF-8 位元組。桌面會依服務回報顯示搜尋控制項。

在工具結果詳情點「JSON 欄位」圖示或按 F8，可輸入 `/bytes/available` 等 JSON Pointer 並按 Enter 查詢。可點右上的來源按鈕，在原始結果和標準輸出的 JSON 之間切換。空路徑會讀取整個 JSON，陣列從索引 0 開始。結果可捲動。多頁時，底部顯示目前頁碼與總頁數，按左右方向鍵或點底部箭頭翻頁。Ctrl+C 或複製圖示只複製當頁，按 Esc 回到原頁。找不到的路徑和有值的 `null` 會分開顯示。欄位與 CLI、Agent 共用查詢和讀取上限，憑證金庫紀錄維持遮蔽。[JSON Pointer RFC 6901](https://www.rfc-editor.org/rfc/rfc6901.html)

要比較同一對話中兩次工具執行的結果，可在第一筆詳情的右下角點圖釘，或按 F11 設為比較基準。回到清單開啟第二筆，再點「比對 JSON 結果」或按 F12。畫面以減號顯示基準值，加號顯示目前值，可切換原始結果與標準輸出的 JSON，也可輸入 JSON Pointer 限定欄位。陣列按索引比對，新增的 `null` 與欄位缺少會分開呈現。用箭頭或左右方向鍵查閱後續差異，可按 Ctrl+C 複製當頁。再次點基準的圖釘可清除，切換對話時會重設。

Linux 的 `cli:host_file_open_info` 可查詢檔案相容的程式。使用者要求開啟時，可用 `cli:host_file_present` 傳入絕對路徑和 `action=table`。桌面回覆僅代表已接收要求。表格工具只接受檔案選擇器或桌面指定的 CSV、TSV 與 JSON，讀取上限 256 KiB。系統會核對安裝狀態和內建程式內容，網頁不能指定任意讀取路徑或回寫檔案。

[JSON 工具](apps/json-tools/README.md)可在「比對 / 合併」預覽部分設定變更。命令列使用 `agenticos --json-tools merge 原始檔 合併檔`，本機 MCP 使用 `json_merge`。物件逐層合併，欄位值 `null` 會移除欄位，陣列整組替換。

JSON 工具的「取值」、`agenticos --json-tools select /items/0/id` 及 `cli:json_pointer` 都會保留選取值的 JSON 原文。路徑上若有重複的同名鍵，會回報歧義。命令列與 Agent 共用 `--transform` 的查找邏輯。若下一步需要字串內文，可用 `--transform` 的 `select` 步驟解開字串引號及跳脫序列。

[測試穩定度](apps/test-stability/README.md)由桌面、Mac 本機工具、`--test-stability` 與 MCP `test_stability` 共用 JUnit 案例解析器。只對實際出現的案例保存輪次、狀態、行號和耗時，輸出當頁時才補齊缺測欄位。系統選檔器只接受前景視窗的固定請求，工具僅處理傳入的文字。單次轉為失敗與反覆變化分別統計，退出條件依未篩選的摘要判斷。一般 MCP 清單與純計算連線依同一份計算工具目錄標示唯讀，實際調用仍受允許清單約束。

應用程式庫的[表格工具](apps/table-tools/README.md)與 `agenticos --table`、`cli:table_tools` 可轉換 CSV、TSV、JSON 二維字串陣列及 JSON 物件陣列（`records`）。物件欄位依首次出現順序合併，查詢固定保留標題列。缺欄及 null 轉成空字串，物件陣列輸出值一律為字串。工具結果轉換也支援 `table` 步驟。指定 `from`、`to` 與 `action` 即可轉換格式、轉置或保留每組重複列的第一列。預覽只呈現前 100 列、20 欄，複製和 CLI 使用完整轉換結果。桌面「篩選與排序」、命令列 `--table csv tsv --query`、`cli:table_query` 與工具結果的 `table_query` 步驟可用 `starts_with`、`ends_with`、`not_contains` 和 `not_equals` 篩選前綴、後綴或排除文字。文字區分大小寫並保留前後空白。查詢依序執行篩選、分組或樞紐分析、穩定排序、依欄去重、分頁和選欄。預設按文字排序，指定 `sort.numeric` 為 `true` 時按十進位數值排序，空白和非數值排在最後。欄號從 1 起算，標題列可選擇保留。

分組計數可在「篩選與排序」填入分組欄號，或透過 `--table`、`cli:table_query` 和 `table_query` 轉換步驟設定 `group_by`。例如 `{"header":true,"group_by":[2,1]}` 會在篩選後按第二欄與第一欄的原始文字分組，輸出這兩欄及 `count`。標題不計入筆數。排序與選欄使用分組後的欄號。

加總欄可在 GUI 或透過 `--table`、`cli:table_query` 和 `table_query` 的 `sum` 指定原始欄號。省略 `group_by` 時合計整張篩選後的表格。`count` 後依序附上 `sum_欄號`，以十進位逐位加總。空白格只計筆數，整欄皆空時合計留空。

表格工具的 `first_nonblank` 與 `last_nonblank` 接受從 1 起算的原始欄號陣列，可用於全表、分組或樞紐分析。篩選後按輸入順序為每欄保留首末非空白值的參照，不複製整組資料。輸出欄依序接在 `mode` 之後，全空時留空。查詢內的排序發生在彙總之後。[工單狀態範例](apps/table-tools/README.md#比較每張工單的初始與最新狀態)

表格工具也能在單次查詢中指定 `avg`、`min`、`max` 原始欄號陣列，依序在加總欄後輸出平均、最小值與最大值。相同來源欄在每列只需解析一次。平均與加總共用十進位累加結果，除以非空白數值筆數後四捨五入到小數第六位。GUI、CLI、MCP 和 Agent 轉換步驟使用相同的欄位順序與空值規則。

Agent 可用 `desktop:transform_tool_result`，以 `call_id` 指定本次呼叫或同一對話的結果參照，`steps` 傳入 JSON 陣列字串。第一步讀取完整的原始結果，後續每一步都接收上一步的文字。只接受成功回傳的非金庫紀錄。終端機可用 `agenticos --tool-log --result 參照 --transform '[{"op":"sha256"}]' --json` 取得參照、位元組數與結果文字。省略 `--json` 則輸出原文，不另加換行。

本機檔案和標準輸入也可使用相同的 1 到 8 步轉換，每步輸入和輸出上限為 256 KiB。支援 JSON 欄位擷取、編解碼、表格轉換、JSON 排版或驗證與 SHA-256。以下指令會輸出「中文」。

```sh
printf '%s' '{"stdout":"5Lit5paH"}' | agenticos --transform '[{"op":"select","pointer":"/stdout"},{"op":"codec","from":"base64","to":"utf8"}]'
```

若工具回傳一批資料，可用 `project` 從每筆資料擷取 1 到 16 個欄位。以下範例保留工作編號與執行狀態，輸出 `[{"編號":9007199254740993,"狀態":"完成"}]`。數字沿用原文，字串保留 JSON 引號與跳脫字元。

```sh
printf '%s' '[{"job":{"id":9007199254740993},"status":"完成","detail":"略過"}]' |
  agenticos --transform '[{"op":"project","fields":[{"name":"編號","pointer":"/job/id"},{"name":"狀態","pointer":"/status"}]}]'
```

輸入預設為 JSON 陣列。每行一筆 JSON 的日誌可指定 `"from":"jsonl"`，空白行會略過，錯誤行號仍依原檔計算。每個 `pointer` 以該筆資料為起點，空字串表示整筆。輸出依指定欄位順序排列。名稱不得空白或重複。若選取的路徑缺少欄位或遇到重複鍵，整次操作會失敗，錯誤列和欄從 1 開始。

資料放在巢狀陣列時，可在「陣列路徑」填入 `/data/items`，或在 `project` 步驟中指定 `rows_pointer`。欄位路徑仍以每個陣列元素為起點。JSONL 會依輸入順序合併各行的指定陣列，空陣列不產生資料列。路徑留空時，JSON 使用最外層陣列，JSONL 則把每個非空行當作一筆。指定的陣列不存在、路徑有重複鍵或值不是陣列時，整批停止，不回傳部分結果。

```sh
printf '%s' '{"data":{"items":[{"id":42},{"id":43}]}}' |
  agenticos --transform '[{"op":"project","rows_pointer":"/data/items","fields":[{"name":"編號","pointer":"/id"}]}]'
```

### 擷取工具結果的指定範圍

在 `agenticos --transform`、Agent 的 `desktop:transform_tool_result` 或按需 MCP 的 `agenticos.call` 使用 `slice`，可先在本機取出需要的資料，再交給後續步驟。MCP 僅限搜尋結果列入 `transformable` 的工具。查閱已保存的成功結果時，Agent 可直接使用原本的 `result_ref`，免去重新執行工具。

`limit` 指定最多取幾筆，必須為非負整數。`offset` 預設為 0，負數從尾端起算，超過開頭就從首筆開始，超過結尾則傳回空結果。資料順序不變。輸入與每步結果上限均為 256 KiB。

- `array` 是預設來源，可用 `pointer` 指定巢狀陣列。含有斜線的鍵名請以 `~1` 表示斜線。
- `jsonl` 跳過空白行，每行一筆 JSON。這兩種來源都輸出 JSON 陣列，保留數字原文，並驗證未選取的資料。
- `lines` 按行截取，保留換行符號。單純的文字日誌可用負偏移查看最後幾行。
- `text` 按 Unicode 碼點截取，組合字與多碼點表情可能被分開。

下例從最後兩筆記錄取出編號，結果為 `[{"編號":42},{"編號":43}]`。

```sh
printf '%s' '{"items":[{"id":41},{"id":42},{"id":43}]}' |
  agenticos --transform '[{"op":"slice","pointer":"/items","offset":-2,"limit":2},{"op":"project","fields":[{"name":"編號","pointer":"/id"}]}]'
```

例如 Agent 讀取成功命令的逐行日誌時，可把下列陣列序列化為 `desktop:transform_tool_result` 的 `steps` 字串。這樣就能直接將巢狀欄位轉成 CSV，省去逐行複製的步驟。

```json
[
  {"op":"select","pointer":"/stdout"},
  {"op":"project","from":"jsonl","fields":[{"name":"編號","pointer":"/job/id"},{"name":"狀態","pointer":"/status"}]},
  {"op":"table","from":"records","to":"csv","action":"convert"}
]
```

需要檢查記錄中的錯誤時，可先用 `select` 取出原始的 `stdout` 字串，再用 `lines` 逐行搜尋。以下範例列出符合 `error` 的行、前後各兩行，以及原始行號。套用到本機純文字檔時可直接從 `lines` 開始。

```sh
agenticos --tool-log --result 目前參照 --transform '[{"op":"select","pointer":"/stdout"},{"op":"lines","contains":"error","ignore_case":true,"before":2,"after":2,"numbered":true}]'
agenticos --transform '[{"op":"lines","start":30,"end":45,"numbered":true}]' build.log
```

`start` 和 `end` 從 1 開始，包含首尾，省略時取到該端的邊界。搜尋及前後文都受這個範圍限制。`contains` 比對單行字面文字，預設區分大小寫。`ignore_case` 會以 Unicode 小寫比對。`before` 和 `after` 預設為 0，各最多 100 行。重疊的行只輸出一次，沒有命中時輸出空字串。輸出保留原始 LF、CRLF 和最後一行是否換行。`numbered` 開啟時，在每行前加上原始行號和定位字元。行擷取沿用每步 256 KiB 上限。

終端機可執行 `agenticos --tool-log --result 目前參照 --compare 基準參照 --source stdout --pointer /bytes --json`。Agent 可用 `compare_tool_results` 傳入兩筆參照、來源、JSON Pointer 及起始差異位置。兩個入口都可從 `next_offset` 接續。體積較大的值會顯示型別，可用原結果參照續讀。比較只讀取既有紀錄，匯出的差異保留原有 JSON 型別，憑證金庫的紀錄維持遮蔽。

當資料列順序會變動，可用 `agenticos --tool-log --result 目前參照 --compare 基準參照 --pointer /widgets --key /id --json`。桌面「工具紀錄」的比對欄也接受 `["/widgets","/id"]`，第一項為陣列路徑，第二項為每筆資料的識別欄位。陣列在根目錄時用 `["","/id"]`。省略 `--key` 或只輸入一般路徑時仍按陣列索引比較。

Agent 可用 `desktop.compare_tool_records` 讀取同一對話的兩次工具結果。指定 `before`、`after`、`source`、`pointer`、`key` 與 `offset`，只在本次回答保留比對結果。識別值須為不重複的字串或整數，JSON 編碼後最多 128 位元組。先按基準順序列出修改和移除，再按目前順序列出新增，每頁最多四項差異。每項的 `pointer` 相對於該列，`row.before_index` 和 `row.after_index` 分別是兩份原始陣列中的位置，缺少該列時為 `null`。例如 `row.after_index` 是 2、差異路徑是 `/slot/x`，可用 `read_tool_result_field` 查詢 `/widgets/2/slot/x`。

在工具結果詳情點儲存圖示，或按 Ctrl+S、Command+S，可將整筆結果匯出為 JSON。儲存期間顯示等待動畫，完成後可點資料夾圖示，在檔案管理員定位報告。桌面匯出上限為 16 MiB。檔案以桌面帳號權限儲存在 `Documents/AgenticOS Reports`，包含工具名稱、對話識別碼、結果參照、執行狀態、耗時和完整輸出。憑證金庫紀錄維持遮蔽。[macOS Console 的報告操作](https://support.apple.com/guide/console/cnsl664be99a/mac)

終端機可用 `agenticos --tool-log --result 參照 --export-json` 將同格式輸出至標準輸出，再重新導向至指定檔案。JSON 中的 `output` 是原始輸出字串，保留換行與控制字元，適合後續比對。

在工具紀錄清單點儲存圖示或按 F9，可將目前的對話、最近提問或指定訊息範圍存為工具稽核 JSON。報告依記錄順序保留篩選到的執行狀態、時間、耗時、執行識別碼及查閱參照，並統計各狀態筆數。報告只保存執行中繼資料，憑證金庫項目的查閱參照和執行識別碼會以空值表示。完成後可點資料夾圖示定位報告。這個匯出流程參考 NR-Intern 將同一工作階段的多次工具執行整理成可攜紀錄的做法。

終端機可用 `agenticos --tool-log --audit-json --latest-question` 匯出最近提問，或用 `--question 12 --state failed` 查指定訊息的失敗紀錄。`--name` 可依工具名稱篩選，`--contains` 可依結果片段篩選。終端機報告會納入已寫入檢查點的工具讀值，搜尋詞和工具輸入輸出仍留在原紀錄。

Agent 寫入 AgenticFS 並收到確認後，工具結果會記錄成果路徑。從該則提問開啟工具執行紀錄，點選對應的 `system.write`，再點「儲存產出的檔案」或按 Ctrl+Shift+S。系統以桌面帳號將該次寫入的原文儲存到 `Documents/AgenticOS Reports`。檔名保留原檔名及副檔名，前綴用於區分不同寫入。儲存完成後點資料夾圖示，即可在檔案管理員定位成果。這個操作沿用 NR-Intern 將已完成寫入標為工具成果的做法。

已完成的回答下方，會顯示最後產出的檔名及其他成果數量。點檔名可開啟這則回答的「產出檔案」視窗，在清單點選檔案或按 Enter 即可儲存。桌面可用 Alt+Shift+F 開啟目前畫面上最近一則有成果的回答。相同作答範圍內若多次寫入同一路徑，清單採用最近一次確認的版本。重新開啟舊對話或返回較早的訊息時，成果依該則回答的已保存紀錄顯示。

在「產出檔案」視窗右上點儲存圖示，或按 Ctrl+S、Command+S，可將這則回答的所有已確認成果一起儲存到 `Documents/AgenticOS Reports` 下的新資料夾。匯出保留 AgenticFS 的相對目錄、檔名和原始內容。儲存完成後可點資料夾圖示開啟。命令列用 `agenticos --tool-log --outputs 12 --json` 列出第 12 則訊息的回答成果，或加上 `--export-folder` 一次匯出並回傳目錄位置。資料夾匯出沿用報告的 16 MiB 上限。Agent 的 `list_tool_results` 也會為已確認的寫入提供 `file_path` 與 `file_bytes`。[Finder 的多檔案資料夾操作](https://support.apple.com/en-euro/guide/mac-help/mh26885/mac)

可用 `agenticos --tool-log --json` 查詢結果參照與 `file_path`，再以 `agenticos --tool-log --result 參照 --export-file > 報告.md` 取回該次寫入的內容。輸出保留原有換行、定位字元和空檔。若 AgenticFS 內的同名檔案後來改寫，舊紀錄匯出的仍是該次已確認的內容。失敗或尚未確認的寫入沒有可匯出的成果。

工具執行紀錄可依工具名稱或 `cli.` 等命名空間搜尋，也可篩選「失敗」「未派送」或「結果未知」。輸入後會在目前對話的完整紀錄中查詢，再分頁回傳符合項目。可按 Ctrl+F 或 Command+F 聚焦搜尋欄，按 F5 重新整理目前的篩選。一般工具的詳情可按「複製當頁」或按 Ctrl+C、Command+C 複製目前顯示的純文字。桌面搭配舊版服務時會繼續顯示原有清單。[macOS Console 搜尋](https://support.apple.com/en-us/guide/console/cnslbf30b61a/mac)

開啟搜尋欄旁的「最近提問」，可把名稱與狀態篩選限於目前對話最新一則已保存的提問。中斷後用「接續」重試時，該提問的各次工具執行都會納入，回答完成或重新開機後仍可查閱。舊存檔若只保存最後一次執行的識別碼，篩選會依該次執行查詢。最近提問沒有執行工具時會顯示空清單。切換對話時會重設篩選。這項功能參考 NR-Intern 依執行識別碼關聯工具事件的方式。

可在已保存的提問、補充指示或回答旁點「工具紀錄」，直接查看該輪各次嘗試的工具。也可先搜尋舊訊息，再按 Alt+Shift+T 查詢畫面最後一則訊息。工具清單仍可依名稱與狀態篩選。點「訊息」篩選旁的關閉圖示可回到整段對話。更新前已保存的歷史結果仍可從整段對話查閱。從對話建立分支後，工具結果仍歸屬來源對話。

終端機執行 `agenticos --tool-log` 可列出目前對話的工具紀錄。加上 `--name cli.disk --latest-question --json` 可依名稱查詢最新提問，`--state failed` 可查回傳失敗的工具。每頁預設 48 筆，可用 `--offset`、`--limit` 改變頁面，也可用 `--thread` 指定對話。JSON 項目會列出執行狀態、耗時和結果參照。

加上 `--watch` 可在終端機持續追蹤同一段對話。指令先依存檔順序列出最近的紀錄，再於工具將結果保存到檢查點或正式紀錄時輸出變更。`--limit` 只限制初次列出的筆數，仍可依名稱、狀態和提問篩選。`--watch --json` 每行輸出一筆事件，`existing` 為初次列出的紀錄，`recorded` 為新出現的結果，`updated` 為狀態或保存位置變更。檢查點合併後沿用同一個結果參照。按 Ctrl+C 結束追蹤。桌面的工具紀錄工具列可複製目前對話與篩選範圍的追蹤指令，F8 也可複製。

CLI 工具開始派送時會顯示 `running`，並提供稍後查閱結果所用的參照。`agenticos --tool-log --watch --state running --json` 可追蹤進行中的工具及其結束狀態。派送程序異常退出後，追蹤指令會將未回覆的項目更新為 `outcome_unknown`，即使桌面服務尚未重新啟動。暫時需要核對程序是否仍在執行時會檢查派送檔案的鎖，其餘時間等候目錄變更。[Linux 檔案鎖](https://man7.org/linux/man-pages/man2/flock.2.html)

工具紀錄清單與詳細頁會顯示紀錄當時的本機日期與時間。終端機文字使用 UTC，JSON 清單、結果匯出與 Agent 的 `list_tool_results` 提供 `recorded_at_ms`，單位為 Unix 毫秒。客體操作尚未確認時使用派送前的紀錄時間，確認後更新為結果寫入的時間。紀錄依存檔順序排列。時間欄位參考 NR-Intern 稽核事件的 `created_at`，適用於本版開始寫入的一般工具紀錄。

指定歷史訊息可用 `agenticos --tool-log --question 12 --json`。索引從 1 起算，與對話搜尋的訊息索引相同。Agent 可用 `list_tool_results` 的 `question:12:0` 游標查同一輪，接著沿用回傳的 `next_cursor` 繼續查詢。

同批工具仍在執行時，終端機已可查閱寫入檢查點的讀值。這些項目標記為「檢查點」，合併進正式紀錄後，原有參照仍可查閱同一結果。`agenticos --tool-log --result 參照` 顯示保存的輸出，加上 `--page 2` 可讀取第二頁。憑證金庫的結果內容維持遮蔽，臨時對話維持記憶體保存。逐筆回報參考 NR-Intern Harness 的工具事件。

CLI 查詢與並行取樣也會在開始派送前留下紀錄。服務突然終止時，已取得的結果優先復原，沒有回覆的工具標示「結果未知」，依賴該筆取樣而未執行的共用查詢標示「未派送」。執行中的桌面與終端機仍依已完成的檢查點呈現結果。對已確認唯讀的工具，重新查詢相同目標可用新讀值補足答覆，原紀錄保留其結果未知的狀態。[Codex 中斷事件](https://github.com/openai/codex/blob/main/codex-rs/core/src/context/turn_aborted.rs)

一批工具在開始執行前，Harness 會先保存一般對話中待派送的有效呼叫。前一項工具寫入結果或準備變更工作區時，後續呼叫仍可在服務強制終止後復原。接續同一提問時，`not_dispatched:turn:0` 可查這些未執行的步驟，已派送但沒有回覆的操作仍保留原本的未知紀錄。臨時對話及原本只在當回合使用的結果查閱工具沿用記憶體保存。

ARM64 與 x64 的 Linux 6.18.66 QEMU 各通過 20 項相關測試。其中一項在模擬客體收到寫入嘗試後強制終止 Agent。重開資料庫兩次，已完成的查詢、結果未知的寫入及兩個尚未派送的後續呼叫各保留一筆。接續時可用原結果參照查閱未派送狀態。兩種架構亦使用實際的 `agenticos-monitor` 核對取樣順序及臨時對話隔離。

在已安裝的 Linux 桌面，開啟一般工具的結果後可點「複製查閱指令」，把同一筆結果的終端機指令放入剪貼簿。原生桌面服務的存檔在 `/var/lib/agenticos-dev/home/.local/share/agenticos`，讀取需符合 Linux 帳號權限，複製的指令包含 `sudo`。自行啟動的工作階段可用自己的個人資料夾，或用 `--data-dir` 指定存檔目錄。

前景 Agent 參考 NR-Intern 的完成度核對。模型準備回答時，若目前提問仍有失敗、結果未知或因中斷而未派送的操作，Harness 會依原始工具紀錄要求模型核對一次。仍有工具回合時，可用結果參照讀取原始資料，包括同一提問早期嘗試的結果，並依原提問判斷哪些未派送的步驟仍有必要。相同工具與參數的成功可消除先前的明確失敗與未派送狀態。若曾中斷的是本機檔案校驗、比對或搜尋等唯讀查詢，重新取得相同查詢的結果也會結束該筆待核對事項。結果未知的變更操作須有現況查驗紀錄。若最後仍有未處理的操作，桌面依系統語言附上未成功、結果尚未確認及未派送的項數。內部核對指示只列工具名稱、結果參照與狀態。

在 Linux 桌面的「工具紀錄」清單，點搜尋欄旁的「執行摘要」或按 `F11`，即可展開或收合統計。視窗較矮時，點摘要列可輪流查看三列數據。摘要涵蓋符合目前篩選條件的所有頁面，列出五種執行狀態的筆數、工具種類、計時筆數、累計與最長耗時。平行執行的工具會分別計時，因此累計值可能超過實際等待時間。沒有計時資料時顯示「—」。

查詢工具使用次數與耗時時，執行 `agenticos --tool-log --summary-json`。可加上 `--latest-question`、`--question 12`、`--name`、`--state`、`--contains` 或原有的 JSON 欄位篩選條件。摘要涵蓋篩選後的全部紀錄，不能搭配分頁、追蹤或匯出。要找上一個已儲存問題中最常失敗的工具，可用以下指令。

```sh
agenticos --tool-log --latest-question --state failed --summary-json
```

Agent 與已解鎖桌面的本機 MCP 可呼叫 `desktop.list_tool_results`，將游標末尾的 `0` 換成 `summary`。例如 `{"tool":"","cursor":"failed:latest:summary"}` 查最近一次已儲存提問的失敗統計，`{"tool":"cli.nproc","cursor":"summary"}` 查所有已儲存的指定工具紀錄。Agent 在對話內可用 `turn:summary` 包含本次和接續前次的結果。臨時對話只能查本次回覆。CLI 可另外統計目前執行中的 `running` 紀錄。

`total` 和 `status_counts` 是全部符合的紀錄筆數和狀態分布。`tool_count` 依命名空間與工具名稱區分，`top_tools` 最多列出 12 種，先依筆數遞減，同筆數再依命名空間與名稱排序。`timed` 只計入有時間的紀錄，包含 0 毫秒。`duration_sum_ms` 累加每一筆的執行時間，並行時可能超過實際經過的時間。沒有計時紀錄時 `max_duration_ms` 為 `null`。摘要不含參數、原始結果或檔案路徑。

若要接續中斷的工作，先看重試後仍待處理的操作。以下指令只讀取紀錄，不會重新派送工具。

```sh
agenticos --tool-log --latest-question --unresolved --json
agenticos --tool-log --question 12 --unresolved --state failed --summary-json
```

`--unresolved` 限定單一提問，適用於清單和摘要。系統先核對該提問各次嘗試的完整紀錄，再套用狀態、文字或 JSON 欄位篩選。相同工具和參數重試成功後，舊失敗與中斷未派送的項目會從待處理清單移除。結果不明的寫入仍須核實。進行中的工具不列入此清單。省略此選項可查完整歷史。

Agent 或已解鎖桌面的 MCP 可用 `desktop.list_tool_results`，例如 `{"tool":"","cursor":"unresolved:turn:0"}`。也可指定 `current`、`latest`、`interrupted` 或 `question:12`。若要限制狀態，請將狀態放在 `unresolved:` 之後，例如 `unresolved:failed:latest:summary`。文字及 JSON 欄位搜尋也支援同一前綴。接續分頁時沿用 `next_cursor`。若游標指向的操作已解決，請從第一頁重新查詢。

Agent 的 `list_tool_results` 與 CLI 的 `--state` 使用相同的結果狀態。模型可用 `failed:latest:0` 查最新已儲存提問的失敗結果，或用 `outcome_unknown:current:0` 查目前回答中尚未確認的操作。查詢可同時指定工具名稱，回傳的 `next_cursor` 會保留篩選條件，`result_ref` 可直接交給 `read_tool_result`。清單預覽留在記憶體，原始工具結果仍照常存檔。臨時對話的查詢範圍限於該次回答。

接續回覆時，`list_tool_results` 與 `find_tool_results` 可用 `turn:0` 同時查閱這次回覆已取得的結果，以及同一提問先前嘗試保存的結果。兩種結果的參照都能交給 `read_tool_result`。要檢查這則提問各次嘗試的未知結果，可用 `outcome_unknown:turn:0`。新提問與臨時對話的 `turn:0` 只含當次結果。

每次前景回覆有獨立的停止編號。Harness 收到相符的停止要求後會中止模型串流、回收該次啟動的 CLI 程序群組，並停止派送後續工具。已確認的工具結果會保存，已派送但尚未取得結果的客體變更會保留「結果未知」紀錄，之後可用唯讀方式查驗。帳號權杖更新若已送出，會完成更新及保存後才結束前景工作。

前景與背景 Harness 都要求工具參數的 JSON 物件使用唯一欄名，並拒絕重複欄名造成的值覆蓋。Claude 的串流與完整回覆都保留原始參數 JSON，由同一個驗證器核對。前景遇到格式錯誤時，修正提示會標明呼叫在批次中的位置，該批次不會派送。工具收到不合規格的欄位時，會回報缺漏欄位、額外欄位數及有效的選項。修正提示不帶入模型送出的原始參數值。

前景 Agent 連續兩批只收到相同的拒絕或已完成結果時，會提早進入整理回覆的回合，說明哪些操作已完成、哪些仍待處理。比對使用工具名稱、參數和實際結果，忽略模型重新產生的呼叫編號及同批順序。修正參數、結果出現變更或有工具實際派送時，仍按原預算繼續。這項處理參考 NR-Intern 的工具迴圈防護。

參考 NR-Intern 的派送紀錄，同批中尚未開始執行的工具會保存為 `not_dispatched`。下一次回答可透過 `list_tool_results` 查閱這些紀錄。若未派送的請求與已送出的操作相同，兩筆紀錄各自保留，後續重試遇到結果未知的操作時仍須先查驗。臨時對話使用同一套狀態並保留在記憶體。天氣查詢沿用前景停止訊號，等候地點或預報的 HTTP 標頭和內文時都可中止。登出會先保存背景計畫的暫停狀態，再通知工作執行緒結束，晚到的結果不會覆寫檢查點。

一般對話參考 NR-Intern 先記錄使用者訊息的流程。桌面開始等待回覆前，先將原始提問、對話與執行識別碼同步到獨立的小檔。工具沿用同一執行識別碼，完整回覆則與提問一次寫入原對話。若服務非預期終止，重開後會將尚未存入歷史的提問還原為未回覆的使用者訊息。完整問答已寫入時，重開會依執行識別碼去除遺留的小檔，避免重複入列。臨時對話仍在記憶體。測試以真實程序強制終止並重開兩次，確認提問只出現一次，已完成的工具紀錄仍可查閱。

一般桌面回覆中斷時，已確認的原提問與工具紀錄會保存在同一對話並顯示錯誤。使用者可選「繼續回覆」，Harness 會提示模型先讀取工具紀錄。連續多次中斷時，所有未回覆提問的執行識別碼會一併保存，重啟後可回查這些提問所做的操作。對已確認成功的建立目錄、寫檔與刪除，重送時先以唯讀查詢核對目前的工作區。狀態相符時沿用已完成的結果，無法查驗時回報原因。同目標的計畫會回傳原計畫的識別碼、目前狀態與工具紀錄參照。完成答覆後，新的提問可另建同名計畫。

在約 12.7 MiB 的對話測試資料上，八筆連續查詢結果從八次磁碟交易減為一次。外接 SSD 上以測試建置交錯執行三輪，存檔中位數由 4.16 降至 0.57 秒。計時涵蓋序列化、檔案替換與同步。

超過 12 KiB 的工具結果，先傳給模型最多 4 KiB 預覽及續讀位置。模型可以呼叫 `read_tool_result`，在同一次回答中每次續讀最多 8 KiB，直到讀完原始 JSON。切頁保留完整的 UTF-8 字元。達到工具回合上限時，最後整理回合會還原預覽所對應的完整結果。請求內已附上完整原文的續讀分頁只傳呼叫 ID、位元組範圍及下次續讀位置。模型回報上下文超限時，重試會恢復分頁內容，再將大型原始結果縮回預覽。一般對話保存完整的原始結果，續讀分頁只留在當前回答的記憶體中。臨時對話的原始結果也只存在於記憶體。

以模擬模型讀取約 40 KB 的多位元組工具結果三次分頁，最後整理回合的對話 JSON 約減少 29%。測試也檢查續讀原文、超限後的重試與寫入磁碟的紀錄。

在一般對話可問「列出前次工具結果」，由 `list_tool_results` 每頁列出最多 12 筆歷史結果，並用 `result_ref` 呼叫 `read_tool_result` 取得當時留下的原始資料。列表支援依工具名稱篩選，範圍限於目前這個一般對話。`cursor: "0"` 從整個對話開始查詢，`cursor: "latest:0"` 只查最新已保存提問的各次嘗試。沿用回傳的 `next_cursor` 可繼續在相同範圍分頁。

支援的檔案操作和 App 安裝紀錄會提供 `requested_target`，可辨識原本要處理的路徑或 App 識別碼，即使操作失敗或尚未派送也可查到。在 Agent 的工具清單、首段結果及 `agenticos --tool-log --result 參照 --json` 可查看此欄位，內容限於定位資訊。先核對操作的執行狀態，再判斷這個目標還需要查驗或處理。

工具清單、文字搜尋及 JSON 欄位搜尋的 `next_cursor` 會從上一頁最後一筆紀錄接續。即使兩頁之間新增工具結果，續頁仍會接在原處。欲查看新結果，可用原本的起始位置重新搜尋。若接續位置已移除，系統會提示重新查詢。此做法參考 NR-Intern 依既有紀錄的位置接續讀取。

知道工具輸出中要找的文字時，可請 Agent 在那筆結果找關鍵字。`search_tool_result` 按原始 JSON 文字比對，區分大小寫，每次最多傳回四筆命中、附近文字及 UTF-8 位元組位置。用 `next_offset` 找後續命中，用 `excerpt_offset` 從相同結果續讀周圍文字。終端機可執行 `agenticos --tool-log --result 參照 --contains '關鍵字' --json`，再用 `--offset` 接續。終端機也接受 Agent 的 `history:` 參照，並核對所選對話。搜尋直接使用已保存的輸出。Agent 的搜尋結果只保留在當次回覆，憑證金庫紀錄僅提供執行狀態與耗時。

要從最後一筆命中往前查，可在 `search_tool_result` 的 `offset` 傳入 `"end"`，或執行 `agenticos --tool-log --result 參照 --contains '錯誤' --offset end --json`。命中依位置由後往前列出。下一頁請將 `next_offset` 原樣傳給 `offset`，保留 `before:` 前綴，直到回傳 null。位置均為原文 UTF-8 位元組邊界。反向與正向採相同的非重疊比對方式，查詢工具清單仍使用數字分頁。

只記得輸出片段時，在「工具執行紀錄」點搜尋欄旁的工具圖示切至「搜尋工具輸出」。名稱搜尋與輸出搜尋沿用相同欄位，輸出搜尋區分大小寫，可搭配狀態、最近提問與指定訊息。開啟命中列會跳到原始結果的第一個符合位置，並沿用詳情的上下筆導覽。終端機可用 `agenticos --tool-log --contains '關鍵字' --json`，也可搭配 `--name`、`--state`、`--question` 或 `--watch`。清單中的 `match_offset` 是第一筆命中的 UTF-8 位元組位置。

Agent 可用 `find_tool_results` 在目前對話的工具輸出找片段，取得結果參照及附近原文，再用 `read_tool_result` 續讀。續頁沿用同一個搜尋片段、工具名稱及 `next_cursor`。查詢只讀取現有紀錄，臨時對話限於目前回答，憑證金庫輸出不納入搜尋。工具清單保留精簡欄位，開啟後才取回原文，參考 Codex App Server 的工具結果按需讀取。[Codex App Server 工具歷史](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#item-history-anchors)

知道欄位位置時，Agent 可用 `read_tool_result_field` 取得該欄位與原工具執行狀態。指定 `source=result` 讀原始 JSON，或指定 `source=stdout` 解讀 CLI 標準輸出的 JSON。例如 `/bytes/available` 可讀可用位元組，`/devices/0/name` 可讀第一筆裝置名稱，空指標選取根值。找不到欄位時回傳 `found=false`，找到 JSON 的 `null` 時回傳 `found=true`。欄位值的 JSON 超過 1.5 KiB 時只回傳型別、可用的子項數或部分鍵名，可再用更精確的指標查詢。終端機可執行 `agenticos --tool-log --result 參照 --source stdout --pointer /bytes/available --json`。兩個入口都受指定對話的工具紀錄範圍與憑證金庫保護約束。[JSON Pointer 規格](https://www.rfc-editor.org/rfc/rfc6901.html)

若回覆含有 `value_included=false` 和 `first_page=1`，可用 `desktop.read_tool_result_field_page` 查閱完整欄位。沿用相同的 `call_id`、`source`、`pointer`，另傳從 `"1"` 起算的 `page` 字串。用 `pages` 可直接跳到末頁，或依 `next_page` 逐頁讀取，直到回傳 `null`。CLI 可用 `agenticos --tool-log --result 參照 --source stdout --pointer /items --page 1 --json`。這些入口會將選中的 JSON 值重新序列化為緊湊格式，依序串接各頁的 `chunk` 後再解析。分頁以約 1.5 KiB 為單位，界線會避開 UTF-8 字元中間。單筆原始工具結果上限為 2 MiB。

若要保留外部 JSON 的數字寫法與欄位順序，可用 `agenticos --json-tools page /items 1 資料.json`，或呼叫本機 MCP `json_pointer_page`。此工具只讀取傳入的 `text`、`pointer` 和 `page`，不接受對話紀錄參照。

要在目前對話找出含有特定 JSON 欄位的工具結果，Agent 可用 `find_tool_results_by_field`，指定 `source` 與 `pointer`，並在 `equals_json` 填入要比對的 JSON 值。`equals_json` 留空時，只檢查欄位是否存在。終端機可執行 `agenticos --tool-log --pointer /exit_code --equals 0 --json`，或加上 `--source stdout` 搜尋 CLI 輸出中的 JSON。比對保留原有型別，例如布林值 `false`、字串 `"false"` 及 `null` 各自比對。命中值的 JSON 超過 256 位元組時，清單只顯示型別，可用結果參照續查。CLI 可搭配 `--watch` 或 `--audit-json`，稽核報告只記錄是否套用欄位篩選。憑證金庫資料不納入搜尋。

要彙整同一欄位的數值，Agent 可在 `find_tool_results_by_field` 使用 `turn:stats` 查目前提問，或用 `stats` 查已儲存的紀錄。可先指定工具名稱與條件，避免混入不同單位。CLI 範例為 `agenticos --tool-log --name cpu_activity --source stdout --pointer /usage --field-stats`。這會讀取全部符合的可見紀錄，不重新執行原工具。

`count` 是數字筆數，`non_numeric` 是命中但非數字的筆數，包含字串與 null。缺少欄位的紀錄不計入。數字的 `min`、`max`、`mean` 分別是最小值、最大值與浮點平均值。`newest` 和 `oldest` 依紀錄順序取最新與最早的數字。沒有數字時這五欄為 null。整數無法精確轉成雙精度浮點數時，請逐筆讀取。一般摘要與稽核不附帶欄位數值。

在桌面的「工具執行紀錄」清單，點「依 JSON 欄位篩選」或按 F3，輸入 JSON 路徑及選填的比對條件。用來源圖示在原始結果與標準輸出之間切換，再點搜尋圖示或按 Enter 套用。可同時使用現有的名稱、原文、狀態及提問範圍篩選。重新點選該圖示或按 Esc 即可清除欄位篩選。複製追蹤指令與儲存稽核報告會沿用已套用的篩選條件。

桌面 F3 的值欄、Agent 的 `equals_json` 與 CLI 的 `--where` 共用條件語法。下列指令只讀取已記錄的結果，不會重新執行原工具。

```sh
agenticos --tool-log --source stdout --pointer /usage --where '>=80' --json
agenticos --tool-log --pointer /exit_code --where '!=0' --summary-json
agenticos --tool-log --pointer /stderr --where '~"timeout"' --json
```

| 條件 | 比對規則 |
| --- | --- |
| `>80`、`>=80`、`<80`、`<=80` | 僅比對 JSON 數字。字串 `"80"` 不算數字 |
| `!=false`、`!=0`、`!="ready"` | 僅比對同型別布林值、數字或字串。缺欄或 `null` 不命中 |
| `~"逾時"` | 在指定字串欄位中尋找非空文字片段，區分大小寫，依 JSON 規則處理跳脫 |
| `">=80"` | 精確比對包含運算符的字串 |

數值門檻和計畫驗收使用相同的純量比較規則。兩個可表示為 64 位整數的值直接以整數比較。若一邊是小數，另一邊是絕對值大於 2⁵³ 的整數，這筆不命中，避免因轉成浮點數而誤判。過濾時可沿用狀態、對話範圍、摘要、追蹤與分頁選項。

桌面存檔達 1 MiB 後，只新增工具紀錄的批次會寫入與目前存檔識別相符的 `observations-<id>.json`，並在下一輪模型開始前完成同步。暫存上限為 64 筆，文字欄位合計最多 1 MiB。小型桌面存檔可以直接更新。回答完成、桌面設定變更、客體變更派送或暫存超過上限時，工具結果會一起寫入 `desktop.json`。完整存檔同步後移除上一份暫存。檔案替換前失敗時會撤回記憶體中的新增項目。

重啟時會依存檔識別讀回同一份暫存，並清除先前已合併的暫存。舊格式資料可以直接載入。備份尚有暫存的工作階段時，需一併保存 `desktop.json` 和相符的暫存檔。若中途切回舊版服務，需先讓新版服務完成一次存檔，以便舊版讀到尚未合併的工具結果。

在 macOS 外接 SSD，以最佳化建置交錯量測七輪。既有桌面資料為 12.7 MiB，每輪新增六批共 48 筆工具結果。批次存檔的中位數從 524.8 降至 206.5 毫秒，六批序列化寫入的資料量從 76.7 MiB 降至 693 KiB。計入回答完成後的完整存檔，總存檔時間從 611.7 降至 313.9 毫秒。量測涵蓋序列化、檔案替換與同步，使用固定的工具結果資料。

從狀態列開啟「網路 → 網路診斷 → 名稱解析」，輸入主機名稱或 IP 位址並按「查詢」。查詢時可繼續操作桌面，並按「取消」或 Esc 停止。完成後可捲動查看最多 64 個 IPv4、IPv6 位址，並按「複製位址」複製這批結果。透過 Linux 終端機執行 `getent ahosts localhost`，或用 `agenticos-monitor resolve-host localhost --json` 取得結構化結果。Agent 的 `cli.resolve_host` 使用同一實作，可問「用系統解析器查詢 localhost 的 IP 位址」。查詢包含 `/etc/hosts`，支援國際化網域名稱，並依系統回傳的順序去除重複位址。需要直接比對 DNS 伺服器回應時，可使用 Agent 的 `dns_query`。[Linux getent 手冊](https://man7.org/linux/man-pages/man1/getent.1.html)

在同一面板切到「Ping 連線測試」可輸入一個 IPv4、IPv6 位址或主機名稱。主機名稱使用系統解析順序中的第一個可用位址。測試沿用 Linux 的 Ping 權限，約每秒送出一個 ICMP 封包，共四個，逐筆顯示往返延遲或「未回覆」。取消後可複製已完成的結果。未回覆也可能是對方未開放 ICMP。終端機可用 `agenticos-monitor ping 127.0.0.1 --json`，Agent 可透過 `cli.network_ping` 查相同資料，結構化延遲以微秒表示。[Windows Ping 說明](https://learn.microsoft.com/en-gb/windows-server/administration/windows-commands/ping)

在「網路診斷 → 路由追蹤」可逐跳查看路由位址、往返時間與路由器回傳的註記。追蹤沿用 Linux `traceroute` 的 UDP 探測模式，每跳送出一個探測封包，最多 24 跳。等待時繼續顯示已回傳的跳數，按 Esc 或「取消」會停止並保留可複製的結果。路由器沒有回應時，該跳顯示「未回覆」。工具接受單一主機名稱、IPv4 或 IPv6，主機名稱使用系統解析順序中的第一個可用位址。[Linux traceroute 手冊](https://man7.org/linux/man-pages/man8/traceroute.8.html)

終端機可用 `agenticos-monitor trace-route 127.0.0.1` 逐跳查看，或加上 `--json` 取得完整結構化結果。Agent 可查找「路由追蹤」並呼叫 `cli.network_trace`。JSON 以微秒表示往返時間，未回覆的位址與時間為 `null`。當最後一跳為目的位址且回覆無錯誤註記時，`reached_destination` 為 `true`。

「網路診斷 → 本機路由」可查單一 IPv4 或 IPv6 位址，顯示 Linux 選用的介面、來源位址、閘道，以及核心回報的路由表和度量。查詢期間可按 Esc 取消，完成後可複製結果。終端機可用 `agenticos-monitor route-get ::1` 取得原始 `ip route get` 輸出，或加上 `--json` 取得結構化欄位。Agent 的 `cli.ip_route_get` 同時提供原始 `stdout` 和 `route` 物件。查詢只向本機核心取得路由，不會向該位址送出封包。路由依執行查詢時的網路命名空間與路由規則決定。[Linux ip-route 手冊](https://man7.org/linux/man-pages/man8/ip-route.8.html)

在「網路診斷」右上方按「路由表」，可瀏覽目前網路命名空間的 IPv4 或 IPv6 路由，包含預設、區域、非主路由表與核心列出的特殊路由。當背景查詢收到結果時，會逐筆加入清單。可用 F5 重新整理、Esc 取消或返回、Ctrl+C 複製桌面已讀取的資料。桌面顯示前 64 筆，過長的列會縮短並顯示提示。終端機可執行 `agenticos-monitor routes ipv4`，或用 `agenticos-monitor routes ipv6 --json` 取得完整的結構化快照。標準命令為 `ip -4 route show table all`，Agent 可用 `cli.ip_route` 查相同來源。[Linux ip-route 手冊](https://man7.org/linux/man-pages/man8/ip-route.8.html) · [Windows route print](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/route_ws2008)

可執行 `agenticos-monitor dns-config --json`，或問 Agent「查系統 DNS 伺服器設定與搜尋網域」。它按 `/etc/resolv.conf` 的順序列出 IPv4、IPv6 及回送伺服器，並顯示檔案中的搜尋網域與選項。這份結果描述設定檔，適合在背景計畫中收集。系統解析器實際查得的位址可另外用 `resolve_host` 核對。[解析器設定手冊](https://man7.org/linux/man-pages/man5/resolv.conf.5.html)

從「網路 → 網路診斷」點右上角的資訊圖示，可查看 DNS 設定。清單顯示 DNS 伺服器、搜尋網域、解析器選項及無效的伺服器設定列數。回送位址會標為本機 DNS 伺服器。可用重新整理圖示或 F5 重讀，並複製結果。桌面最多顯示 64 筆，超出時會提示，CLI JSON 可讀取完整設定。這項查詢只讀取目前的設定檔。[macOS 的 DNS 與搜尋網域](https://support.apple.com/guide/mac-help/change-dns-settings-on-mac-mh14127/mac)

前景 Agent 使用 `dns_query` 向其中一個已配置的伺服器查指定網域的 A 或 AAAA 紀錄。伺服器欄留空時使用設定檔中第一個有效位址。工具沿用系統隨附的 `dig`，回報 DNS 狀態、查詢耗時及應答內容。伺服器回覆 `NXDOMAIN` 或 `SERVFAIL` 會保留原狀態，沒有收到回應則回報 `no_response`。查詢使用絕對網域名稱，無須套用本機的搜尋後綴。[BIND 的 dig 使用手冊](https://bind9.readthedocs.io/en/latest/manpages.html#dig-dns-lookup-utility)

在「活動監視器 → 資源壓力」可比較 CPU、記憶體和 I/O 的停等。上方三張圖追蹤各資源近 10 秒內至少一項工作停等的時間比例，採用相同的縱軸尺度，方便比較。下方列出 10、60、300 秒的停等比例，並顯示近 1、5、15 分鐘的平均負載、可執行工作數及等待 I/O 的工作數。視窗隱藏、螢幕熄滅或鎖定時會停止取樣。P10 等核心未提供 PSI 時，停等欄位顯示「—」，可用的排程讀值仍會顯示。

終端機可執行 `agenticos-monitor pressure` 讀取原有文字輸出，或加上 `--json` 取得結構化讀值。Agent 的 `cli.system_pressure` 將同一份讀值放在 `pressure` 欄位。百分比之外，JSON 也保留累計等待微秒。缺少的讀值會是 `null`，包含全機 CPU 的 `full` 欄位，因為該欄位在系統層級未定義。排程資料來自個別的核心檔案，工作數可能在兩次讀取之間改變。[Linux 核心 procfs 文件](https://docs.kernel.org/filesystems/proc.html) · [Linux 核心 PSI 文件](https://docs.kernel.org/accounting/psi.html)

要確認記憶體不足是否拖慢正在配置記憶體的程序，可問 Agent「配置停滯和直接回收的速率」，或執行 `agenticos-monitor memory-reclaim --json`。工具取樣約一秒，分別列出核心背景執行緒 `kswapd` 與配置記憶體的程序各掃描、回收多少頁，並列出配置停滯的次數。取樣涵蓋整個 Linux 核心，無法比較的計數會顯示 `null`。

在活動監視器開啟網路介面的詳細資料，可查看每秒接收及傳送封包數（pps）與累計封包數。位址和流量統計並排時，較短的一欄會停在最後一列。首筆取樣尚無速率時顯示「—」，閒置時顯示 0。

終端機執行 `agenticos-monitor net-rates --json`，或讓 Agent 呼叫 `cli.network_rates`，會間隔約一秒讀取兩次本機計數，不主動傳送測速資料。結果的 `elapsed_seconds` 是實際間隔，`interfaces` 逐一列出 `rx_bytes_per_second`、`tx_bytes_per_second`、`rx_packets_per_second`、`tx_packets_per_second`，均四捨五入為整數。介面名稱、索引或硬體位址改變時，速率顯示為 `null`。若只有某項計數倒退，僅該項顯示為 `null`。桌面沿用現有更新週期，因此取樣區間可能不同。

想知道哪個網路介面出現錯誤或丟棄封包，可問 Agent「檢查網卡錯誤和封包丟棄」，或執行 `agenticos-monitor net-counters`。加上 `--json` 可取得每個介面的累計收發位元組、封包、錯誤與丟棄數量，計數來源是 `/proc/net/dev`。[Linux 介面統計說明](https://docs.kernel.org/networking/statistics.html)

要查核心網路接收壓力，可問 Agent「各 CPU 的網路接收佇列有沒有積壓」，或執行 `agenticos-monitor net-rx --sample --json`。工具讀取 `/proc/net/softnet_stat`，列出各 CPU 累計處理和丟棄的封包，以及接收軟中斷達到工作量或時間上限的次數。支援的核心另提供目前佇列長度。帶 `--sample` 時會比較間隔約一秒的兩份資料。計數下降時，該欄增量會標為 `null`。每頁至多 16 個 CPU，可在 `--sample` 前傳入 `next_cursor` 查下一頁。計數涵蓋整個執行中的核心，包括其他網路命名空間使用的同一組接收佇列。[Linux 6.18.66 接收統計原始碼](https://github.com/gregkh/linux/blob/v6.18.66/net/core/net-procfs.c#L115) · [接收軟中斷的取樣限制](https://github.com/gregkh/linux/blob/v6.18.66/net/core/dev.c#L7428)

舊核心省略 CPU 編號時，工具會核對讀取前後的上線 CPU 清單和列數。無法核對時保留原始列並將 CPU 編號標為 `null`。ARM64、x64 的 Linux 6.18.66 客體都在 CPU 1 離線時，從 CPU 2 發送並接收 256 個同機測試封包。工具回報 CPU 2 增加 256，其他 CPU 增量為零，且與核心欄位和另一個網路命名空間的讀值一致。在隔離客體內降低接收預算後，再送同樣的流量，兩種架構都回報 CPU 2 達到預算上限的次數增加 256。Local_NVidia 的原生 Linux 也完成 16 個 CPU 的取樣。[Linux 3.18 欄位定義](https://github.com/torvalds/linux/blob/v3.18/net/core/net-procfs.c#L137)

要查中斷集中在哪些核心，可問 Agent「列出目前的硬體中斷來源與 IRQ 親和性」，或執行 `agenticos-monitor irq-load hard --sample --json`。可用 IRQ 編號、向量名稱或驅動名稱片段篩選。`agenticos-monitor irq-load soft NET_RX 2 --sample --json` 則只查 CPU 2 的網路接收軟中斷。省略 `--sample` 會按開機後累計次數排序。取樣模式依約一秒內的新增次數排序，最多列出十項中斷來源，每項顯示最忙的四個 CPU。核心有提供時，會另列硬體 IRQ 設定及實際生效的親和性。[Linux procfs 中斷統計](https://docs.kernel.org/filesystems/proc.html) · [Linux IRQ 親和性介面](https://docs.kernel.org/core-api/irq/irq-affinity.html)

中斷次數表示事件量。CPU 欄位按核心輸出的編號配對。IRQ 重新分配、計數重置或 CPU 欄位在兩次取樣間不同時，無法比較的增量為 `null`。Linux 6.18.66 的 ARM64 和 x64 客體在 CPU 1 離線時，從 CPU 2 發送並接收 256 個回送封包，兩種架構的 `NET_RX` 都只在 CPU 2 增加 256。硬體中斷表依上線核心列出三個 CPU 欄位，軟中斷表仍保有可能的四個欄位。[Linux 6.18.66 軟中斷統計](https://github.com/gregkh/linux/blob/v6.18.66/fs/proc/softirqs.c#L10-L23) · [Linux 6.18.66 IRQ 統計](https://github.com/gregkh/linux/blob/v6.18.66/kernel/irq/proc.c#L390-L460)

要查 Linux 網路協定的累計數，可問 Agent「查詢 TCP 重傳次數」，或在終端機執行 `nstat -a -s -z -j 'Tcp*'`。`cli.nstat` 可依 TCP、UDP、IP 或 ICMP 篩選，會保留數值為零的欄位。每次查詢獨立讀取核心提供的計數。

要確認連線卡頓期間發生了哪些 TCP 事件，可問 Agent「取樣 TCP 重送速率與監聽佇列溢位」，或執行 `agenticos-monitor tcp-activity --json`。工具比較約一秒內的 `/proc/net/snmp` 與 `/proc/net/netstat`，列出 TCP 區段重送、連線失敗、逾時及監聽佇列溢位或丟棄的累計數與區間增量。`sample_ms` 是實際取樣時間，可用來換算每秒速率。核心未提供欄位或計數回落時，無法比較的值顯示為 `null`。統計依目前的網路命名空間彙整。[Linux TCP 統計說明](https://docs.kernel.org/networking/snmp_counter.html)

UDP 通訊中斷或丟包時，可問 Agent「取樣 UDP 接收緩衝區丟包率」，或執行 `agenticos-monitor udp-activity --json`。它分列目前網路命名空間的 IPv4、IPv6 累計數與約一秒的變化，包含正常傳輸、目的埠未監聽、接收和傳送緩衝區錯誤、校驗碼錯誤。較舊核心缺少的欄位、計數回落或該通訊協定未啟用時會標示缺值。這些是整個命名空間的計數，可與應用程式及介面的診斷資料交叉比對。[IPv4 計數來源](https://github.com/torvalds/linux/blob/master/net/ipv4/proc.c) · [IPv6 計數來源](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/%2B/80119a77e5b03747b8886505df1b3cb26f49168d/net/ipv6/proc.c)

`current_established` 保留本機核心回報的 `TcpCurrEstab` 即時值。上游 Linux 3.18 計入 `ESTABLISHED`，6.18.66 另計入 `CLOSE_WAIT`。[Linux 3.18 計數實作](https://github.com/torvalds/linux/blob/v3.18/net/ipv4/tcp.c#L1822) · [Linux 6.18.66 計數實作](https://github.com/gregkh/linux/blob/v6.18.66/net/ipv4/tcp.c#L2828)

要查單一介面的鏈路設定，可問 Agent「查 wlan0 的網卡 MTU」，或執行 `ip -details link show dev wlan0`。結果包含介面編號、狀態旗標、最大傳輸單元（MTU）、佇列規則與硬體位址。執行 `ip -details link show` 可列出全部介面。[ip link 使用手冊](https://man7.org/linux/man-pages/man8/ip-link.8.html)

無線介面消失時，可執行 `agenticos-monitor wifi-diagnostics`，或讓 Agent 呼叫 `cli.wifi_diagnostics`（無參數）。加入 `--json` 可讀取無線介面、WLAN 軟硬體封鎖狀態及 PCI 候選裝置。工具只讀取本機狀態，不掃描基地台，也不收集 SSID、MAC 位址或密碼。

PCI 候選裝置的 `unbound` 表示沒有綁定驅動，`bound_no_interface` 表示已有驅動但尚未看到無線介面，`interface_present` 表示介面已建立。未綁定時會比對執行中核心的 `modules.alias`，候選模組的 `loaded` 只代表模組已載入。部分 PCI 網路控制器可能另有用途，未建立介面的 USB 或平台裝置也可能無法辨識。無法讀取的清單顯示為 `null`。每類最多顯示 32 筆，每個控制器最多列出 8 個模組，結果省略時 `truncated` 為真。

要查網線反覆斷線或網卡協商速率，可問 Agent「查乙太網路協商速率、雙工與載波切換」，或執行 `agenticos-monitor network-link --interface eth0 --json`。結果分列管理啟用狀態、運作狀態、載波、MTU、鏈路速率（Mbit/s）及雙工，並保留核心提供的載波切換、上線與斷線累計值。列出所有介面時可省略介面名稱，依 `next_cursor` 使用 `--cursor` 取得下一頁。每頁最多 12 筆，分頁反映當下裝置。一般鏈路資料來自 sysfs，虛擬介面或較舊核心缺少的欄位顯示為 `null`。[Linux 網卡 sysfs ABI](https://docs.kernel.org/6.18/admin-guide/abi-testing-files.html#abi-file-testing-sysfs-class-net)

「網路 → Wi-Fi → 詳細內容」會並排顯示 IP 設定與無線鏈路。無線卡片列出頻段、頻道、工作頻率、頻寬、傳送鏈路速率、雜訊及金鑰管理類型。驅動有回報時也會顯示平均訊號和一或兩段中心頻率。同一筆取樣有即時訊號及雜訊時，會顯示兩者的差值作為訊雜比（SNR）。資訊沿用 `STATUS` 和 `SIGNAL_POLL`，斷線或取樣超過八秒就會移除顯示。平均訊號及中心頻率的補充資料需與基本取樣的介面及時間相同才會顯示。[wpa_supplicant 取樣實作](https://chromium.googlesource.com/external/w1.fi/cgit/hostap/%2B/c4ca476ad224fd376ee52a70dbb5b0f9f7f82408/wpa_supplicant/ctrl_iface.c#8625) · [Linux 無線頻道表](https://wireless.docs.kernel.org/en/latest/en/developers/documentation/channellist.html)

`agenticos-monitor network-link --interface wlan0 --json` 和 Agent 的 `cli.network_link_status` 共用 `wifi_radio` 欄位，其中 `average_signal_dbm`、`signal_to_noise_db`、`center_frequency1_mhz` 與 `center_frequency2_mhz` 在無讀值時為 `null`。可問 Agent「查 Wi-Fi 訊雜比和平均訊號」。基本取樣格式沿用既有版本，可供先前的桌面與 CLI 讀取。

兩種架構的隔離測試均將虛擬網卡的對端斷開再恢復。查詢回報的載波切換次數依序為 2、3、4，與核心的總次數、斷線次數和上線次數一致。Local_NVidia 的實體 `eth0` 回報 1000 Mbit/s 全雙工。ARM64 VirtualBox 的 `eth0` 回報載波已連線，速率和雙工皆留空。兩台使用的 Linux 核心均為 6.18.66。

磁碟還有容量卻無法建立檔案時，可問 Agent「檢查可用索引節點」。工具 `filesystem_inodes` 對應 Linux 終端機的 `df -Pi`，它會列出各掛載點的 inode 總數、已用和可用數量。

要確認 Wi-Fi 或有線網路使用哪個閘道，可問 Agent「IPv4 的預設閘道是什麼？」。`ip_route` 可從所有路由表篩出預設閘道，也可列出其他目的地。`ip_rule` 可查路由規則的優先順序，`ip_neigh` 可查核心已記錄的 IPv4 ARP 或 IPv6 鄰居。三項工具均可選 IPv4 或 IPv6。

要查飛航模式或實體開關對 Wi-Fi 與藍牙的影響，可問 Agent「查無線電硬體封鎖」，或執行 `agenticos-monitor rfkill --json`。結果分列硬體和軟體封鎖。核心沒有提供的欄位顯示為 `null`，清單為空表示目前核心沒有登錄任何 rfkill 裝置。[Linux rfkill sysfs ABI](https://docs.kernel.org/admin-guide/abi-stable.html#file-sysfs-class-rfkill)

要在多張網卡之間確認指定 IP 的實際出口，可問 Agent「到 192.0.2.10 會走哪張網卡」，或在終端機執行 `ip -4 route get 192.0.2.10`。查詢只向核心取得路由決策，列出選用的介面、來源位址及閘道，過程不會向該位址送出封包。

Agent 在服務內直接執行 `head`、`tail` 與 `sha256sum`，保留原始換行和 UTF-8 位元組。一般文字的 `grep`、`sort` 與 `uniq` 也在服務內處理。含 NUL 的資料、多行比對樣式，以及 `uniq` 最後一行缺少換行時，由系統指令沿用當地實作的行為。工具庫另依裝置上的執行檔提供 `curl`、`ip`、`ss` 和 `wc`。Agent 的 `curl` 使用 HTTPS GET 讀取公開端點，每次最多 32 KiB。文字工具讀取傳入的文字，可接續處理前一個工具的輸出。Agent 內建的 `cut` 能以定位字元分隔資料，傳入欄位 `2,4-` 即可取出第二欄與第四欄以後的資料。各列長度不同時只輸出該列實際存在的欄位，並保留選中的空欄位。Linux 有提供核心模組資訊時，可查詢「已載入的核心模組」，由 `lsmod` 列出模組名稱、大小和使用次數。`get_weather` 透過 Open-Meteo 查找城市並取得當地時間的氣溫、風速、濕度和七日預報。[Open-Meteo 預報資料說明](https://open-meteo.com/en/docs)

要查絕對路徑在哪一層中斷，可用 `namei -l -- /路徑`，或問 Agent「查這個路徑的逐層權限」。輸出會列出沿途目錄和檔案的權限位元、擁有者與群組，並展開符號連結。遇到無法解析的元件時，Agent 會保留已查出的路徑和程式結束碼。[util-linux namei 手冊](https://github.com/util-linux/util-linux/blob/master/misc-utils/namei.1.adoc)

要核對某個使用者或群組的檔案存取權，可執行 `getfacl -pn -- /路徑`，或問 Agent「查這個目錄的檔案存取控制清單」。結果保留數字 UID、GID、ACL 遮罩與實際生效權限。目錄若設定預設 ACL，也會列出新建子項目繼承的權限規則。[getfacl 手冊](https://man7.org/linux/man-pages/man1/getfacl.1.html)

要核對 Linux 正在使用的核心參數，可執行 `sysctl -n vm.swappiness`，或問 Agent「查程序編號上限 `kernel.pid_max`」。Agent 逐次從 `/proc/sys` 唯讀取得一個值，也接受 `kernel/pid_max` 這類斜線格式。網路介面名稱含句點時，可用 `net/ipv4/conf/vlan.10/forwarding` 保留名稱。[Linux 核心 sysctl 文件](https://docs.kernel.org/admin-guide/sysctl/index.html)

要核對 SSH 或其他系統服務的狀態，可問 Agent「查系統服務運作狀態」。`service_status` 會依開機的服務管理器執行 OpenRC 的 `rc-status --all` 或 systemd 的 `systemctl --type=service --all list-units`。前者列出執行層級與服務狀態，後者列出已載入的服務單元及其狀態。[systemctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/systemctl.html)

在「活動監視器 → 系統服務」可依名稱篩選服務，點選卡片查看運作狀態與啟動設定。OpenRC 顯示直接登錄的執行層級，systemd 顯示單元檔設定及已載入服務的狀態。已安裝但未載入的 systemd 單元會列在清單上，執行狀態顯示「未知」。可在終端機執行 `agenticos-monitor services sshd --json` 查單一服務，省略名稱可列出全部。視窗開啟時約每五秒更新，最小化即暫停查詢。[OpenRC rc-status 手冊](https://github.com/OpenRC/openrc/blob/master/man/rc-status.8) · [systemctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/systemctl.html)

在服務詳細頁切換「開機自動啟動」或「預設層級啟動」，再以本機管理員授權。終端機可用 `sudo agenticos-monitor service-control enable sshd`，停用時用 `disable`，在 systemd 須填入完整的 `.service` 名稱。OpenRC 會調整 `default` 層級的登錄，systemd 會套用單元的持久啟動設定，兩種操作都保留服務目前的運作狀態。可切換的項目在 JSON 中會包含 `startup_enabled`。[OpenRC rc-update 手冊](https://github.com/OpenRC/openrc/blob/master/man/rc-update.8) · [systemctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/systemctl.html)

選定 OpenRC 或 systemd 服務後，點右上角「服務相依關係」或按 F6，可查看必要與選用的相依項目、反向相依及先後順序。這份唯讀報告可複製、匯出，或按 F5 更新。終端機可執行 `agenticos-monitor service-dependencies sshd --json`，也可問 Agent「查 sshd 的服務相依關係」。OpenRC 使用目前的相依快取，也會列出其中標記缺少的必要服務。systemd 使用單元目前生效的屬性，結果可包含計時器、通訊端與目標單元。[OpenRC 相依快取來源](https://github.com/OpenRC/openrc/blob/master/src/librc/librc-depend.c) · [systemd 單元相依性](https://www.freedesktop.org/software/systemd/man/latest/systemd.unit.html)

「活動監視器 → 排程工作」可查閱 cron 排程與 systemd 系統計時器。開啟後會逐筆顯示，點「詳細內容」或選取後按 Enter，可查看實際來源、週期、帳號和執行目標。按 Ctrl+F 可依名稱、來源、帳號或執行目標搜尋，輸入後按 Enter 或點搜尋圖示，結果會逐筆更新。按 F5 可保留關鍵字重新查詢，點清除圖示可回到完整列表。常見的 Alpine `run-parts` 排程會列出具執行權限的週期性指令檔。systemd 計時器可顯示單元檔路徑、單元狀態、啟動設定、最近和下次觸發。開機相對時間依單調時鐘另外列出。Cron 的週期來自設定檔，執行時間與結果可另從服務日誌查閱。[crontab 手冊](https://man7.org/linux/man-pages/man5/crontab.5.html) · [systemctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/systemctl.html)

終端機可執行 `agenticos-monitor scheduled-tasks --filter agenticos-packages --json`，Agent 可用 `cli.scheduled_tasks` 查詢。欄位保留排程描述與已知的目標資訊。Cron 的命令本文和環境變數留在本機的 crontab。查詢依執行帳號權限讀取 `/etc/crontab`、`/etc/cron.d`、`/etc/crontabs` 及該帳號的個人 crontab。資料來源無法完整讀取時會顯示提示，最多回傳 256 筆。[crontab 命令手冊](https://man7.org/linux/man-pages/man1/crontab.1.html)

「活動監視器 → 系統日誌」會顯示可讀取的近期事件，可跨服務依關鍵字篩選、重新整理及複製。終端機可用 `agenticos-monitor system-log --filter Wi-Fi 20 --json`，Agent 可用 `cli.system_logs`。關鍵字以不分大小寫的原文比對。systemd 模式從最近 256 則 journal 事件篩選，syslog 檔案模式最多讀取尾端 256 KiB。三個入口均依目前帳號權限讀取，查詢最多回傳 100 行。[journalctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html)

點播放圖示或按 F6 可即時接收新增日誌。畫面沿用目前的關鍵字，可暫停追蹤或複製已顯示的內容。停在清單底部時會跟隨新事件，往上捲動便能留在前面的紀錄。清單最多保留最近 16 KiB。視窗最小化或被遮蔽時暫停收集，恢復後接收新增事件。鎖定畫面會結束追蹤。檔案式 syslog 由 Linux 檔案變更通知驅動，輪替後會接續新檔案。[Linux inotify 手冊](https://man7.org/linux/man-pages/man7/inotify.7.html)

終端機用 `agenticos-monitor system-log --follow --filter Wi-Fi` 追蹤新事件，按 Ctrl+C 結束。加上 `--json` 會先輸出一筆 `ready` 事件，再逐行輸出 JSON 記錄。systemd journal 和 BusyBox 緩衝區分別使用各自的即時追蹤模式。跨來源的單行讀取上限為 4 KiB。[journalctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html) · [BusyBox logread 手冊](https://www.busybox.net/BusyBox.html#logread)

在「活動監視器 → 服務」選擇服務並開啟日誌後，可點播放圖示或按 F6 開始追蹤新事件。暫停時可以繼續捲動、複製與匯出已載入的資料。終端機可用 `agenticos-monitor service-log sshd --follow`，也可加上 `--json`。systemd 依單元選取日誌，syslog 和 BusyBox 則核對完整的服務標籤。追蹤沿用當前帳號的日誌存取權限。[journalctl 單元與追蹤選項](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html) · [BusyBox logread 手冊](https://www.busybox.net/BusyBox.html#logread)

系統、服務與核心日誌都可用「匯出日誌」圖示或 Ctrl+S、Command+S 儲存目前篩選結果。按下匯出時會保留當下已載入的內容，可在另存視窗選擇檔名和位置。活動監視器仍可見時，即時追蹤會繼續更新。寫入以桌面帳號執行，已有的同名檔會保留。終端機也可把 `agenticos-monitor system-log --filter Wi-Fi 20` 的輸出重導向到檔案。[macOS Console 的日誌報告操作](https://support.apple.com/guide/console/cnsl664be99a/mac)

標準版安裝時，若 OpenRC 已提供 BusyBox syslog 且還沒有登錄其他 syslog 服務，會把它加入預設啟動項目。P10 使用 BusyBox init 監督 syslogd，日誌寫到 RAM 中的 `/run/agenticos-messages`，以 256 KiB 為輪替門檻並保留一份輪替檔，重開機後重新收集。[BusyBox syslogd 手冊](https://busybox.net/downloads/BusyBox.html#syslogd)

P10 的 BusyBox init 以 `/etc/inittab` 列出開機動作和受監督的服務。新版平板套件在開機時登錄受監督的服務 PID，活動監視器以 `/proc` 核對程序的啟動時間與父程序，服務即使換成另一個執行檔仍可追蹤同一個 PID。開機執行一次的項目也會顯示啟動方式。舊設定與權限受限的環境只顯示可核對的程序，無法確認的狀態顯示「未知」。例如可執行 `agenticos-monitor services tablet-wifi --json`。[BusyBox inittab 範例](https://github.com/mirror/busybox/blob/master/examples/inittab) · [Linux procfs 文件](https://docs.kernel.org/filesystems/proc.html)

在服務詳細頁按「服務日誌」可查看、重新整理、捲動與複製近期紀錄。終端機可執行 `agenticos-monitor service-log sshd 20 --json`，也可問 Agent「查 sshd 最近 20 行日誌」。三個入口共用同一套唯讀查詢。systemd 使用服務單元查詢 journal，syslog 則比對完整的程式標籤。在系統無日誌檔且提供 BusyBox `logread` 時，可讀取 syslogd 的環形緩衝區。查詢依執行帳號的權限運作，最多回傳 100 行。桌面保留可透過系統剪貼簿完整複製的最近 16 KiB。[journalctl 手冊](https://www.freedesktop.org/software/systemd/man/latest/journalctl.html) · [BusyBox logread 手冊](https://busybox.net/downloads/BusyBox.html)

要查 Linux 開機後的驅動、韌體或裝置錯誤，可問 Agent「查核心日誌裡的網卡驅動警告」，或在終端機執行 `agenticos-monitor kernel-log "mt7921" warning 30 --json`。關鍵字比對會忽略英文字母大小寫，也可以留空查看各種訊息。`warning` 從警告開始，`error` 從錯誤開始，兩者都涵蓋更嚴重的訊息。`all` 涵蓋所有等級。結果保留開機後的時間、等級和訊息。核心省略時間戳時，JSON 會顯示 `null`。

CLI、Agent 與背景計畫共用唯讀核心日誌查詢。每次擷取核心環狀緩衝區最新最多 512 KiB，再依條件取最近 1 至 100 筆。若帳號缺少權限，會回報權限錯誤。查詢保留原有日誌及讀取位置。[Linux printk 的唯讀快照實作](https://github.com/torvalds/linux/blob/v6.18/kernel/printk/printk.c#L1573-L1620)

「活動監視器 → 核心日誌」以同一個查詢列出開機後的裝置和驅動訊息。可選「所有等級」「警告以上」或「錯誤以上」。輸入關鍵字後按「搜尋」或 Enter，Ctrl+F 可回到搜尋欄，F5 或重新整理圖示可更新畫面。最新訊息在底部，可用滑鼠滾輪、捲軸或鍵盤回看。讀取時顯示等待動畫，完成後可按「複製」或 Ctrl+C 複製顯示的內容。桌面保留可完整複製的最新 16 KiB，達到範圍上限時會顯示提示。標準核心限制一般帳號讀取時，可點「管理員讀取」，以本機管理員密碼開啟唯讀檢視。離開該頁、關窗或鎖屏會結束授權。CLI 與 Agent 的查詢仍依各自的 Linux 權限執行。[macOS Console 日誌篩選](https://support.apple.com/en-ae/guide/console/cnsl9b816dc1/mac)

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

### 全局記憶

在「系統設定 → 系統 → 全局記憶」可查看、新增、編輯及移除工作區的記憶。內容可分行，並可用系統剪貼簿複製貼上。桌面修改時會比對讀取當下的內容。若同一筆已由其他介面變更，儲存時會保留草稿。可點右上「另存副本」或按 Ctrl+Shift+S，輸入新鍵名後儲存，也可返回清單重新讀取原項目。按重新整理圖示或 F5 可重新讀取。

點搜尋圖示或按 Ctrl+F，輸入關鍵字後按 Enter。系統會在本機比對鍵名和完整記憶內容，包含第二行以後的文字，並忽略英文字母大小寫。編輯後會依目前關鍵字重新篩選。按 Esc 可關閉搜尋並恢復完整清單。

在助理模式輸入 `/remember units 慣用公里與公尺`，可在目前工作區保存一筆共用記憶。相同鍵會更新原項目，`/forget units` 則會移除。命令在本機處理，結果顯示在輸入框上方。鍵最長 32 個字元，可用小寫英文字母、數字、連字號和底線。最多 24 筆，每筆內容最多 768 個 UTF-8 位元組，整份存檔上限為 4 KiB。

「供一般對話使用」預設開啟。一般 Agent 對話會在模型請求開頭附上全局記憶，順序按鍵名固定。在全局記憶視窗關閉此開關後，下一次提問或續接回答就會略過共用記憶，終端機用量預覽的 `global_memory_bytes` 也會變成零。已儲存的記憶仍可查看和編輯，重新開啟即可沿用。先前已送出的內容和對話紀錄會保留。此設定可跨重啟使用，臨時對話持續使用獨立記憶。

CLI 的 `get 鍵 --json` 會傳回 `key`、`text` 和內容版本 `revision`。在 `set` 或 `remove` 後附上 `--if-match 版本` 可在寫入時核對原內容。建立新項目可用 `set 鍵 內容 --if-absent`。條件未滿足時會保留現有資料，並回傳非零結束狀態。

「供背景計畫使用」是獨立的開關，預設關閉。開啟後，工作區內的背景計畫在草擬與執行步驟時，每個模型回合都會讀取最新的全局記憶。修改、移除記憶或關閉背景開關，均從下一個計畫回合生效。計畫會依模型的上下文容量調整附帶的讀值預覽。使用線上模型時，已啟用記憶的對話或計畫會將記憶送給該供應商。

```sh
agenticos --global-memory list --json
agenticos --global-memory search '公里' --json
agenticos --global-memory set units '慣用公里與公尺'
agenticos --global-memory get units --json
agenticos --global-memory remove units
agenticos --global-memory chats
agenticos --global-memory chats off
agenticos --global-memory chats on
agenticos --global-memory plans
agenticos --global-memory plans on
agenticos --global-memory plans off
```

原生桌面安裝由系統服務持有工作區資料。從有讀寫權限的帳號執行時，可在上述命令後加上 `--data-dir /var/lib/agenticos-dev/home/.local/share/agenticos`。

#### 將全局記憶移到另一台裝置

在原生桌面的「系統設定 → 全局記憶」點選備份圖示或按 `Ctrl+E`，即可將記憶匯出為 JSON。完成後可點選資料夾圖示定位檔案。檔案儲存在桌面使用者的 `~/Documents/AgenticOS Reports/`，可用下列 CLI 匯入另一台裝置。

在來源裝置執行第一行，把產生的 JSON 檔複製到目的地。第二行可預覽合併結果，第三行才會寫入。備份包含記憶鍵與文字。目的地沿用自己的「供一般對話使用」與「供背景計畫使用」設定。

```sh
agenticos --global-memory export memory-backup.json
agenticos --global-memory import memory-backup.json --dry-run --json
agenticos --global-memory import memory-backup.json
```

匯出會建立僅擁有者可讀寫的新檔案，已使用的檔名會提示錯誤。匯入時只新增目的地缺少的鍵。同名且內容不同時，會列出鍵名並保留目的地的內容。`--json` 的 `added`、`identical`、`conflicts` 分別列出新增、相同及衝突的鍵，`dry_run` 表示是否為預覽。匯入可讀取最多 64 KiB 的 JSON，包括縮排與跳脫字元。格式錯誤或合併後超過系統的 24 筆、4 KiB 容量限制時，整批取消。可用 `import -` 從標準輸入還原先前 `list --json` 或 `export -` 的輸出。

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

### Rust 原始碼的分組

`src/` 根部保留共用骨幹：`agent`、`session`、`store`、`plans`、`apps`、`wire`、`process`、`http`、`machine`、`monitor`、`vault` 與工具結果。其餘模組依領域放在下列目錄，同名的 `.rs` 檔列出該領域的模組及適用平台。

| 目錄 | 內容 |
| --- | --- |
| `models/` | AI 供應商、授權、本機推論與用量計量 |
| `calc/` | 不讀寫檔案的試算工具 |
| `data/` | 文字、表格、JSON 與報表的轉換及檢視 |
| `documents/` | 文件、試算表、PDF 與列印 |
| `files/` | 檔案的讀取、比對、校驗與目錄監看 |
| `network/` | 防火牆與網路診斷 |
| `desktop/` | 視窗、終端機、計時與播放器的控制契約 |
| `device/` | 硬體、音訊、語音與智慧家庭裝置 |
| `development/` | 版本控制、原生 App 建置與逆向檢視 |
| `workspace/` | 日曆、待辦、郵件與天氣 |
| `games/` | 內建遊戲的規則與提示 |

新增模組時放進對應領域，在該領域的 `.rs` 檔宣告，並以 `crate::領域::模組` 引用。`desktop/` 的 `single_line`、`terminal_draft`、`workspace_name` 和 `media_speed/time` 也由 `linux/desktop_policy` 以 `no_std` 編譯，這四個檔案只能使用 `core`，彼此以 `super::` 引用。

### Linux 桌面原始碼的分組

`linux/` 的桌面程式與系統檔案依用途分組。引擎與服務（`webview/`、`browser/`、`graphics/`、`media/`、`installer/` 等）各自維持獨立目錄。

| 目錄 | 內容 |
| --- | --- |
| `shell/` | 桌面主程式、視窗管理、系統選單、快速搜尋、Widget、解鎖與電源 |
| `ui/` | 畫布、字型、圖示、主題與共用控制項 |
| `display/` | 顯示輸出、色彩、放大鏡與截圖 |
| `input/` | 鍵盤、滑鼠、觸控板、輸入法與剪貼簿 |
| `files/` | 檔案管理員與選檔器 |
| `apps/` | 計算機、文字編輯器、媒體播放、Git 等內建視窗與宣告式 App |
| `agent/` | 計畫、工具紀錄、記憶與對話草稿 |
| `terminal/`、`clock/`、`monitor/` | 終端機、時鐘與活動監視器 |
| `connectivity/` | Wi-Fi、藍牙、AirDrop、防火牆與網路查詢 |
| `sharing/` | 螢幕分享、VNC 與 YourDesk |
| `audio/`、`wallpaper/` | 音訊控制、桌布與水族箱場景 |
| `system/`、`tablet/` | 安裝到系統的指令與服務、TB-X705F 專用檔案 |

`theme.h`、`theme.def`、`theme-presets.def` 和 `theme-widgets.def` 留在 `linux/` 根部，由原生桌面、WebView 容器、Rust 服務與測試共同讀取。標頭以相對於該檔案的路徑引用，例如 `#include "../ui/surface.h"`。新增 `.c` 檔時，也要加入 `scripts/build-linux-desktop.sh` 的連結清單。

## App 與系統套件

| 格式 | 用途 | 安裝與更新 |
| --- | --- | --- |
| `.aosapp` | 共用於 ARM64 與 x64 的宣告式 App，支援欄位、動作、WebView 與 Vulkan 視圖 | 在 Apps 匯入，或由 Agent 設計與安裝。同一個 ID 可匯入較高的 `revision` |
| Alpine `.apk` | 桌面、服務、語音、網路工具、Chrome、WebView 與編譯器 | 由 Alpine 的 `apk` 驗證簽章、解析相依與架構，在本機套件庫安裝、升級與移除 |

Flatpak 與 AppImage 列入後續階段。這裡的系統更新 APK 使用 Alpine 套件格式。Android APK／XAPK 由[內建直接執行路徑](docs/android-direct.md)讀取，兩種格式用途不同。

### 宣告式 App

`.aosapp` 是 UTF-8 JSON。`format: 1` 指檔案結構，正整數 `revision` 則是同一個 App 的發行版號。既有檔案省略版號時視為第 1 版。更新保留安裝狀態與已儲存的欄位資料，有資料的欄位必須沿用原 ID 與型別。卸載後重新安裝也可沿用原資料。範例見 [計數器](apps/counter.aosapp) 與 [記事本](apps/notebook.aosapp)。

套件可宣告 `category`，值為 `productivity`、`utilities`、`development`、`media`、`games` 或 `other`。既有內建套件會使用系統設定的分類，其他未宣告分類的套件會列在「其他」。

| 欄位 | 可用動作 |
| --- | --- |
| `number` | `set`、`add`、`clear` |
| `text` | `set`、`clear` |
| `list` | `append`、`pop`、`clear` |

動作以 `target` 引用欄位。值可以是常數，或以 `$input` 取得使用者輸入。C 桌面負責繪圖與編輯，Rust 執行器驗證套件、套用動作並保存結果。操作以安裝狀態為前提。每個套件可定義最多 12 個欄位與 12 個動作，程式庫可翻頁。同一 ID 與版號重複匯入相同內容會沿用原有項目。內容衝突或降版時會拒絕變更。

桌面建立交易快照時，網頁的 `html` 和 `script` 各自共用原有字串。Rust 端建構 `AppView::Web` 時可將既有的 `String` 用 `.into()` 轉成 `Arc<String>`，編輯時以 `Arc::make_mut` 取得可寫入的內容。只會複製仍由其他快照共用且即將被修改的欄位。取消交易時原件不變。`.aosapp`、`desktop.json` 及桌面傳輸仍使用完整字串，不需要轉換舊資料，也不依賴另外的資源檔。

### 應用程式下載與原始碼

每版應用程式下載頁與 `app-downloads.json` 提供「下載套件」及「下載原始碼」。兩種檔案各有獨立網址、大小及 SHA-256，可按需下載。套件放在 `apps/files/`，原始碼放在 `apps/source/<App ID>/`，檔名包含 App 識別碼和版次。宣告式 App 會保留原始 `.aosapp`。以程式產生的套件和有原生介面的 App，使用 `apps/downloads.json` 的 `source_files` 欄位指定用到的專案檔案。封存保留檔案在專案中的相對路徑。五子棋、圍棋與踩地雷的可安裝套件由 `agenticos --bundled-apps-json` 匯出。

含額外執行檔的 App 在同一份設定中登記各架構的下載檔案及對應來源。影片生成的原始碼包包含 AgenticOS 的介面及整合程式，另外提供固定上游修訂和子模組的 H3 引擎原始碼。可用 `scripts/build-linux-h3.sh SOURCE` 產生上游來源封存。

下載 `.aosapp` 後，可在檔案管理員直接開啟，或在應用程式庫按「匯入」或 Ctrl+O 選取。兩個入口共用套件檢視視窗，可核對名稱、識別碼、版次、分類及 SHA-256。確認時匯入畫面上已核對的檔案內容。匯入後可在對應分類按「安裝」，再按「開啟」。在檔案管理員按空白鍵仍可預覽套件文字。

終端機可用 `agenticos --files app-info 套件.aosapp` 輸出套件資訊與 SHA-256 的 JSON。也可以問 Agent「檢查這份 .aosapp 的套件版次與分類」，並提供本機檔案的絕對路徑。前景對話透過工具查找使用 `cli.app_package_info`，背景計畫也可使用同一個唯讀診斷。桌面、終端機和 Agent 共用同一套格式檢查與摘要計算。單一 .aosapp 的上限為 64 MiB（67,108,864 位元組），以整份 UTF-8 JSON 檔案計算，包含 HTML、JavaScript、欄位及中繼資料。讀取期間檔案被修改或替換時會回報錯誤。桌面匯入仍需使用者確認。

Apple 版在桌面就緒時主動查詢已安裝的套件，讓應用程式服務同步 Dock 和可用的螢幕保護場景。這筆背景查詢使用保留序號，不會開啟應用程式庫。大型套件、HTML 和 JavaScript 的桌面訊框在長度達 65,535 位元組時，以 `0xffff` 加上小端序 32 位元長度傳送。更新時須配套使用支援此格式的桌面、服務及 Apple 執行層。

可以用 `node scripts/package-app-downloads.cjs 輸出目錄` 檢查四語下載頁及各檔案的 SHA-256。正式發行將這些資產寫進已簽章的 `versions.json`。上傳時用 `node scripts/package-app-downloads.cjs --release-files versions.json` 列出同版全部資產，並同步上傳下載頁、套件和原始碼。缺少原始碼時封裝會停止。

### Linux 安裝媒體與套件來源

ARM64 與 x64 的標準 UEFI 安裝 ISO 內含已簽章的基本系統套件庫，可在離線時完成安裝及開機。其餘標準套件會在首次開機後連線時補裝。安裝精靈詢問是否加裝 GCC、G++、Rust 與 Cargo，預設略過，有勾選時也會延後補裝。可選取至少 12 GiB 的空白磁碟，預設容量 `0` 會使用整顆磁碟。輸入 13 以上的整數可指定十進位 GB 容量，其餘空間保留為未配置。確認後才開始寫入。選擇清除已有資料的磁碟時，確認對話框會顯示目標及「立即安裝」。完成後預設自動重新啟動，開關位於磁碟選項卡片左下。P10 使用板型專用的開機與救援流程。

使用外接套件媒體或線上套件站時，精靈同樣只會安裝基本系統。外接套件庫若已包含基本系統及開機工具所需相依套件，安裝全程使用該套件庫。選定可安裝的磁碟後可從頁尾直接開啟「立即安裝」確認。安裝成功後，由安裝服務執行預設開啟的自動重啟，精靈負責顯示倒數。

整碟與指定分割區安裝共用 Wi-Fi 執行元件和區域規範資料，並以 `0600` 權限沿用精靈中儲存的無線設定。新系統會以按下「立即安裝」時的語言開啟桌面。首次開機會等候已儲存的無線網路完成連線與位址分配，等候期間可用有線網路自動完成此步驟。等候結束仍沒有網路時，桌面才開啟 Wi-Fi 設定。ISO 收錄常見無線韌體，安裝時由 Alpine 依已載入的核心模組選用。背景服務會透過已驗章的套件來源先補裝標準套件，再處理勾選的開發工具，從 `/var/log/agenticos-deferred-packages.log` 可查看進度。[Alpine 安裝器的韌體選擇](https://github.com/alpinelinux/alpine-conf/blob/master/setup-disk.in)

| 架構 | 安裝映像 |
| --- | --- |
| ARM64 | [標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0612/AgenticOS-ARM64-standard.iso) |
| x64 | [標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0612/AgenticOS-X64-standard.iso) |

略過開發工具後，開啟「系統設定 → 系統 → 開發工具」，按「安裝」即可補裝。系統管理員也可執行 `agenticos-dev --install`。兩種方式都會從套件媒體或正式站台取得同一份簽章套件。安裝完成後，可以直接請 Agent 用 C、C++ 或 Rust 建立 App。管理員執行 `agenticos-dev` 可進入開發環境，或用 `agenticos-dev rustc --version` 查詢編譯器版本。

自製套件庫位於 `dist/InstallerSource/repository/{aarch64,x86_64}`。QEMU 可將 `dist/InstallerSource` 以唯讀 9p 分享，掛載標籤為 `agenticos-packages`。VirtualBox 可掛載另一片卷標為 `AOSPACKAGES` 的資料光碟，其根目錄須含 `repository/`。安裝 ISO 內建驗證公鑰。

安裝精靈只在 AI 供應商選擇頁顯示「稍後設定」。進入供應商後可按「上一步」返回。OpenAI、Claude 或自訂 HTTPS Responses API 都會先驗證金鑰再選預設模型。自訂服務未提供模型清單時可手動輸入模型識別碼。桌面的「系統設定 → 連線 → AI 供應商」可再次變更，右上角的人像圖示顯示本機管理員帳號。

若安裝時略過 AI 設定，從目標磁碟首次開機會顯示「本地 AI」。首次網路設定視窗若有開啟，本地 AI 會在關閉網路設定後顯示。可選 Qwen3-0.6B、Qwen3-1.7B、Qwen4-35B-A3B 或 Inkling 2 Mini。清單顯示各模型的下載大小與建議記憶體。確認後才下載所選模型與套件，並依序顯示安裝、下載、驗證與服務啟動進度。略過後也可從 AI 供應商設定重新開啟。

模型目錄固定來源修訂、檔案位元組數與 SHA-256。下載中斷後可續傳，Qwen4 的兩個 GGUF 分片通過驗證後才切換服務。先前的權重保留供切換回用，沿用舊版 Qwen3-0.6B 權重路徑。新版模型使用固定修訂的 llama.cpp。安裝程式依 CPU 能力選用 x64 的 AVX2 套件或 x64、ARM64 通用套件。推論服務只監聽本機，使用內部產生的驗證金鑰，閒置三分鐘後卸載權重。安裝精靈等候服務載入，接著用新設定的金鑰核對服務提供所選模型，兩項都通過才切換 Agent 的供應商。若檢查失敗，安裝程式會還原原先的模型與服務狀態。[模型目錄](linux/installer/local-models.json) · [llama.cpp v1.1.1](https://github.com/ggml-org/llama.cpp/releases/tag/v1.1.1) · [Inkling 2 Mini 模型卡](https://thinkingmachines.ai/model-card/inkling-2-mini/)

偵測到 NVIDIA 顯示卡時，安裝 Alpine 的 NVIDIA 韌體及 Mesa NVK。有可用的 NVIDIA Vulkan 裝置時，Qwen4 與 Inkling 由 llama.cpp 依顯示記憶體安排 CPU 與 GPU 計算，目標預留 1 GiB 給桌面。參考 Tanpopo 使用 GGUF 記憶體映射和 Inkling 的 8,192 token 上下文及 128／64 批次上限。Qwen4 使用引擎內建的詞嵌入按需讀取。Inkling 將 CPU 張量的運算留在 CPU，控制 Vulkan 暫存空間。沒有可用的裝置或 Vulkan 程序啟動失敗時，使用 CPU。[Mesa NVK](https://docs.mesa3d.org/drivers/nvk.html) · [Qwen4 GGUF](https://huggingface.co/unsloth/Qwen4-35B-A3B-GGUF/tree/252c8a4e6592fd0e6e9a603f0230eb55eddcbe5c/UD-Q4_K_M) · [Inkling GGUF](https://huggingface.co/ggml-org/Inkling-2-Mini-GGUF/tree/e8a2cecf0e78914f07cc27b9be711a9b2c7561d9)

Inkling 2 Mini 的 IQ4_NL 權重約 16.4 GiB，安裝精靈顯示建議 24 GiB 系統記憶體。Agent 目前支援文字對話和系統工具呼叫。Local_NVidia 的 RTX 4060 Ti 使用隔離的 Vulkan 測試服務，服務約 8 秒完成載入，並通過串流文字回覆與 `local_time` 工具呼叫。重測的串流對話處理了 2,027 個輸入 token（約 69 token/s），生成 93 個 token（約 16 token/s），從送出請求到收到完整回覆約 35 秒。x64 和 ARM64 均通過安裝選單與進度的 Smoke 測試，且已從本機 APK 來源驗證推論套件的簽章、安裝及原生啟動。ARM64 與 P10 的完整模型推論仍待實機驗證。

在同一台 Local_NVidia 上，以 532 個輸入 token 和 16 個生成 token 比較引擎。通用版和 AVX2 版均使用同一份 IQ4_NL 權重與 Vulkan 設定。選用 AVX2 後，該次提示處理從 11.9 提升到 67.9 token/s，生成從 9.1 提升到 15.2 token/s。這是單次短提示量測。支援 AVX2 的 x64 裝置優先選用該套件，ARM64 和其餘 x64 裝置使用通用版。

### NVIDIA CUDA 相容性評估

Local_NVidia 的 RTX 4060 Ti 在 NVIDIA 開放核心模組的支援清單內。AgenticOS 的 Alpine／musl 環境未列入 NVIDIA CUDA 驗證矩陣。主機需要與執行中 Linux 核心匹配的 NVIDIA 核心模組，以及同一驅動版本的 GSP 韌體與 NVIDIA 使用者空間元件。試驗版透過獨立的 Ubuntu 24.04 glibc 載入器執行 llama.cpp CUDA 後端。執行本地模型只需要 CUDA 執行函式庫，開發工具可另行安裝。[NVIDIA 核心模組](https://github.com/NVIDIA/open-gpu-kernel-modules) · [CUDA 驗證矩陣](https://docs.nvidia.com/cuda/cuda-installation-guide-linux/)

實機比較先固定 GGUF、量化、上下文與批次，再分別調整各後端的批次。提示處理和文字生成各自計算 token/s。核心更新時須為新核心建置模組，並保留可復原的開機設定。

x64 試驗版可用 `scripts/build-local-ai-runtime.sh X64 <輸出目錄> cuda` 打包 llama.cpp 官方 CUDA 13.5 成品。建置會驗證兩份下載的 SHA-256。官方成品的 b12977 版和系統推論套件固定在同一個原始碼修訂 `1579b025`。試驗版安裝於 `/opt/agenticos/local-ai/cuda`，提供 glibc 載入器、CUDA 執行函式庫、llama-server 與服務入口。`libcuda.so.1` 由主機的 NVIDIA 驅動提供，可放在 `/opt/agenticos/local-ai/nvidia/lib`。標準安裝流程沿用既有套件，CUDA 試驗版另行打包與安裝。[llama.cpp 官方成品](https://github.com/ggml-org/llama.cpp/releases/tag/b12977)

本地 AI 服務實際偵測到 CUDA 裝置後才優先啟動 CUDA，保留原模型與上下文設定，並讓自動配置預留 1 GiB 顯示記憶體。CUDA 探測失敗或程序異常退出時，服務嘗試既有 NVK 或其他可用的硬體 Vulkan 裝置。GPU 後端不可用時由 CPU 接手。Alpine BusyBox 與本機 shell 的 Smoke 測試涵蓋裝置缺席、探測程序失敗、CUDA 程序異常終止、混合顯示卡及軟體 Vulkan。

在「系統設定 → 連線 → AI 供應商 → 本地 AI」點選標題列的資訊按鈕或按 F7，開啟「推論啟動建議」。頁面並排列出生成執行緒、批次執行緒及前綴快取容量的建議值與啟動值。「自動」表示由引擎選擇執行緒數。按 F5 或點選重新整理會重讀桌面程序可用的資源，過程不會載入模型或改動服務設定。點選複製按鈕或按 Ctrl+C 可取得與 `--local-ai-budget` 相同格式的建議值 JSON，供比對不同環境的啟動建議。按 Esc 或 F7 回到原本的模型清單。

執行 `agenticos --local-ai-budget` 可查詢當下的推論啟動建議。MCP 的 `system_pressure` 回傳相同算法的 `agent_dispatch.inference`。讀值依查詢程序所在的群組計算，與另一個群組中執行的服務可能不同。查看已啟動的後端請使用 `--local-ai-status`。

在 Linux「活動監視器 → 資源壓力」的 Agent 並行上限下方，可同時查看記憶體餘額、CPU 配額、親和性、剩餘工作名額與推論啟動建議。終端機可用 `agenticos-monitor pressure` 查看相同讀值，或加上 `--json`。本機 MCP 呼叫 `system_pressure` 時，從 `agent_dispatch` 讀取下列欄位。

| 桌面 | 文字 CLI | JSON 欄位 |
| --- | --- | --- |
| 調度可用記憶體 | `agent_ram` | `load.effective_available_mib` |
| 主機可用記憶體 | `agent_host_ram` | `load.host_available_mib` |
| 群組記憶體餘額 | `agent_group_ram` | `load.cgroup_available_mib` |
| 群組 CPU 槽位 | `agent_cpu_quota` | `load.cgroup_cpu_slots` |
| 親和性 CPU 數 | `agent_affinity` | `load.affinity_cpu_slots` |
| 群組剩餘名額 | `agent_tasks` | `load.cgroup_pids_left` |
| 建議推論執行緒 | `agent_threads` | `inference.threads` |
| 建議前綴快取 | `agent_cache` | `inference.cache_ram_mib` |

無法取得讀值或沒有偵測到個別限制時，介面顯示「—」，JSON 回傳 `null`。推論執行緒的 `null` 表示自動選擇。群組記憶體餘額取目前群組及可見父群組中最小的剩餘位元組數，再向下取整到 MiB。若主機讀值缺失，調度可用記憶體會保持未知，避免單憑群組餘額放大快取。若只有主機讀值，就使用主機可用量。每次查詢都會重新取樣，工作負載不同時讀值可能變動。

主機或群組任一已知餘額低於 128 MiB 時，Agent 將唯讀工具的可用並行名額減半（無條件進位），並建議新推論引擎使用至多一半的可用 CPU 執行緒。低於 16 MiB 時，一次只派一項，對話中的批次取樣由呼叫端直接執行。新推論建議改為四分之一的可用執行緒，至少保留一條，並設定 `host_offload_blocked`。這些門檻不會分配或保留 RAM。其他限制仍然生效，已開始的工作會繼續。下次取樣若餘額恢復，調度器會重新計算名額。

Linux 會比對目前執行緒的 `Cpus_allowed_list` 與線上 CPU 數。可用核心較少時，`system_pressure` 會在 `agent_dispatch.load.affinity_cpu_slots` 顯示可用數量，未受限或無法讀取時為 null。取樣與推論啟動會套用親和性與群組配額中較小的上限。活動監視器以「CPU 親和性」標示因核心集合縮小而受限的取樣。已啟動的推論程序不會被重啟。

在 Linux cgroup v2 中，Agent 每批取樣和本機推論啟動時會檢查目前群組與可見父群組的 [CPU 頻寬上限](https://docs.kernel.org/admin-guide/cgroup-v2.html#cpu)。每層以 `cpu.max` 的額度除以週期，取整數部分，至少保留一個工作槽。所有有限額度中最小的槽位數記在 `agent_dispatch.load.cgroup_cpu_slots`。未讀到有限額度時為 `null`，繼續按原本的可用 CPU 與壓力資訊調度。活動監視器會以「群組 CPU 配額」標示這項限制。

例如 `275000 100000` 對應兩個槽位。CPU 等待率升高時會從這個上限繼續縮減。使用者的並行取樣上限只約束取樣工作，不改變推論執行緒數。調整配額後，已啟動的推論程序沿用原設定，下一次啟動才套用新的建議。

在 Linux 使用 `agenticos --local-ai-status --json` 或桌面 Agent 的 `local_ai_status`，可在 `launch` 取得啟動命令中明確指定的 `threads`、`threads_batch` 和 `cache_ram_mib`。本機 MCP 工具 `system_pressure` 在 `inference_launch` 提供同一組欄位，並保留 `agent_dispatch.inference` 的建議值。桌面建議頁和資源壓力查詢只讀取系統資料，不向模型服務發出請求。

啟動值只反映啟動器傳入的數字。引擎內部自動選擇的執行緒數、環境變數與即時快取用量無法從此欄位得知。未指定、無法讀取，或程序識別碼與啟動時間不符時，桌面以「—」表示。快取明確設為零時則顯示 0 MiB。服務重啟後請重新整理以讀取新的啟動值。

系統的 llama-server 啟動器在啟動或後端回退時重新取樣。主機可用記憶體與可見 cgroup v2 各層的軟硬上限餘額取最小值，結果記在 `agent_dispatch.load.effective_available_mib`。已量測的 GPU 配置在標準視窗內，餘額至少 24 GiB、主機與群組餘額均超過 12% 且記憶體等待率低於 2% 時，才啟用 1,536 MiB 前綴快取。其餘預設 128 MiB。快取大小不代表載入模型所需的總記憶體。

CPU 等待率達 25% 時，生成與批次處理執行緒採用可用 CPU 數的一半，達 60% 時採用四分之一，至少一條。一般情況由引擎選擇，對應 `threads` 為 `null`。HIP 保留既有設定。指定 `LLAMA_ARG_THREADS` 或 `LLAMA_ARG_THREADS_BATCH` 會停用自動執行緒配置，`LLAMA_ARG_CACHE_RAM` 可覆寫快取。啟動後不會因負載變動中斷正在生成的回覆。

Strata 安裝器在同一個安裝鎖下，共用 `control`、`lib` 與 `engine` 中相同的唯讀執行檔。比對涵蓋完整內容、檔案模式、擴充屬性及存取控制。舊套件的群組權限與其他使用者完全相同時，其唯讀檔案可沿用現行服務群組。Local_AMD2-2 與 Local_NVidia 的已安裝環境實測分別釋放 384.75 MiB 與 337.93 MiB。兩站以推論服務帳號核對兩套執行環境皆能啟動。

「系統設定 → 連線 → AI 供應商 → 本地 AI」可查看目前的推論後端與就緒狀態，用重新整理圖示或 F5 更新。終端機可執行 `agenticos --local-ai-status` 或加上 `--json`。Agent 可透過工具搜尋找到 `desktop.local_ai_status`。三個入口共用相同的狀態查詢，核對推論程序的啟動時間並讀取本機健康端點。這項查詢可在模型休眠時執行。

本地 AI 確認推論程序後，可點擊狀態旁的顯示器圖示或按 F6，直接開啟活動監視器的程序 GPU 頁籤。活動監視器以 PID 和啟動時間核對程序，服務已重啟時可回到本地 AI 按 F5 取得目前的程序。若系統缺少 GPU 統計支援，仍可查看已確認程序的基本資訊。

`agenticos --local-ai-status --json` 同時回傳已確認推論程序的 `pid` 和 `start_ticks`。使用 `agenticos-monitor process-gpu PID --json` 可查閱裝置與記憶體。兩次查詢的 `start_ticks` 一致時，表示讀值屬於同一次程序啟動。

「使用量 → 推論效能」顯示最近一則已儲存回覆中，最後一個有回報有效時間的本地 AI 回合。首段文字時間從送出該回合請求起算，涵蓋等待模型及接收第一段可見文字的時間。提示處理與文字生成速度由 llama.cpp 回報的 token 數及階段時間計算。服務程序在整個回合一致時會附上後端。終端機可執行 `agenticos --conversation-context --json` 查看 `local_inference`，Agent 可查詢 `desktop.local_ai_performance`。這些資料沿用對話存檔，查詢時無須執行模型。臨時對話的量測隨回合結束清除。

在同一台機器比較本地模型或後端，可執行 `agenticos --local-ai-benchmark --runs 3 --json`。預設執行兩次，每次使用固定提示、最多生成 64 個 token，並列出首段文字延遲、總耗時、提示處理與生成速度，以及快取 token 數。測試會使用本機 Responses 服務並可能喚醒模型，可在服務閒置時執行。重複請求可能命中快取，請搭配快取欄位比較各次結果。結果直接輸出到終端機，推論程序在量測期間變更時會回報錯誤。

[推論效能報表](apps/inference-report/README.md) 可將另一份測速結果設為基準。GUI、`agenticos --inference-report` 與本機 MCP `inference_report` 共用量測格式，核對模型、工作負載及輸出上限後比較各組首段文字和總耗時分位數。報表分開列出純生成及包含等待的端到端速度，兩者均用總 token 數除以對應的總時間。參考 [LocalAI 的量測說明](https://localai.io/docs/models/capabilities/index.print.html)及 [Codex 首個 token 計時](https://github.com/openai/codex/blob/main/codex-rs/otel/src/events/session_telemetry.rs)。本機的首段文字取自串流首段可見輸出，與引擎內部第一個 token 的時間可能不同。

NVIDIA 620.85.02 的官方 `libcuda.so.1` 已通過 Alpine x64 容器內的獨立 glibc 載入測試，回報 CUDA Driver API 13.5。打包後的 llama-server 也在同一種環境成功啟動、載入 GGUF，並透過本機 API 用 CPU 產生回覆。容器無 GPU，CUDA 裝置初始化回報 `CUDA_ERROR_NO_DEVICE`。Local_AMD2-2 的現有 llama.cpp 另成功列出 Radeon 8060S 的 Vulkan 裝置。[GGUF 測試模型](https://huggingface.co/ggml-org/models-moved/blob/96f460f/tinyllamas/stories260K.gguf)

官方安裝檔內預編譯的 NVIDIA 620.85.02 物件曾在 Alpine x64 的 `MITIGATION_RETHUNK` 核心觸發 objtool 警告。實機模組改用同版開放原始碼及 Alpine 驗章的核心開發套件建置。建置腳本依核心設定為 NVIDIA 資源管理程式加上返回跳板，檢查 objtool 訊息、驅動版本與核心版本。Local_NVidia 使用 `6.18.66-0-lts`，搭配同版 GSP、微碼與 glibc 驅動函式庫。OpenRC 依核心登記的字元裝置主編號與 GPU 次編號建立 CUDA 節點，推論服務帳號透過 video 群組存取。[模組建置腳本](scripts/build-local-ai-nvidia-modules.sh) · [OpenRC 裝置服務](linux/installer/local-ai-nvidia-compute.openrc)

[本地 AI 效能歷程與製圖資料](docs/local-ai/2026-12-12/README.md) 收錄 2026-12-10 至 12-12 從 NVK、CPU 起始基準到正式部署的 17 個階段，包含前後對照、完整九級上下文、逐題問答、生圖與未採用配置。可直接下載 [階段比較 CSV](docs/local-ai/2026-12-12/stages.csv)。

**2026-12-10 雙站實測。** Inkling 2 Mini 的官方上下文視窗最高為 1M tokens，輸入與生成內容共用這個視窗。Local_NVidia 當次將服務視窗設為 8,192 tokens。兩站的吞吐量比較各自固定模型、量化與服務視窗，每次送入 397 個 token、生成 48 個 token，關閉提示快取。下表取一次暖機後三輪的中位數，單位為 token/s。[Inkling 2 Mini 官方模型卡](https://thinkingmachines.ai/model-card/inkling-2-mini/)

| 站台與模型 | 基準 → 最終設定 | 提示處理 | 文字生成 |
| --- | --- | ---: | ---: |
| Local_NVidia · Inkling 2 Mini IQ4_NL · 8,192 上下文 | RTX 4060 Ti 的 NVK → CUDA，批次／微批次由 128／64 改為 512／256 | 70.2 → 104.0 | 15.9 → 24.2 |
| Local_AMD2-2 · Qwen4-35B-A3B UD-Q4_K_M · 16,384 上下文 | CPU → Radeon 8060S Vulkan，批次／微批次由 256／128 改為 1,024／512，每次用內建 MTP 預測 1 個 token | 164.1 → 1,011.0 | 25.1 → 59.5 |

NVIDIA 先沿用 128／64 批次只切換後端，提示處理與生成分別達 98.9、24.5 token/s。最終批次提高提示吞吐量。重新開機後，服務帳號可使用 `CUDA0`，`nvidia-smi` 可辨識推論程序，桌面經 NVIDIA framebuffer 維持 1920×1080。GRUB 提供 `AgenticOS - Nouveau recovery` 項目。既有的 64-token 故事測試在 Inkling 上可能用完整個額度才結束思考，該次沒有可見文字。另以 256-token 上限實測 Responses 串流取得正確答案及完成事件，同一個 64-token 故事請求將 `reasoning_budget_tokens` 設為 0 也取得可見文字。

AMD 先只切換 Vulkan，已達 793.0、48.0 token/s。參考 TANPOPO 的 Qwen4 配置再測試批次與 MTP。在相同的 1,024／256 批次下，每次預測 1、2、3 個 token 的生成中位數分別為 61.0、54.6、53.8 token/s。最終選用 512 的微批次以提高提示吞吐量，並以正式 Responses API 核對串流與算術回覆。[TANPOPO 的 Radeon 8060S 實測](https://github.com/VaderChen/Tanpopo/blob/v1.26.1204-build-1535/docs/QWEN4-AMD.md) · [AMD 的 Qwen4 推論測試](https://www.amd.com/en/developer/resources/technical-articles/2026/day-0-qwen4-35b-a3b-on-amd-ryzen-ai-max.html)

**系統自動套用實測設定。** 本地 AI 啟動器依作用中的模型、後端、引擎列出的 GPU 名稱與總容量選擇參數。8 GiB RTX 4060 Ti 上的 Inkling 使用 CUDA、512／256 批次與 Q8_0 的 K、V 快取。Radeon 8060S 的引擎回報至少 48,000 MiB 時，Qwen4 使用 Vulkan、2,048／1,024 批次及內建 MTP。兩站都已移除舊的站台專用設定。管理員仍可在 `/etc/conf.d/agenticos-local-ai` 匯出 `LLAMA_ARG_BATCH`、`LLAMA_ARG_UBATCH`、`LLAMA_ARG_CACHE_TYPE_K`、`LLAMA_ARG_CACHE_TYPE_V`、`LLAMA_ARG_SPEC_TYPE` 或 `LLAMA_ARG_SPEC_DRAFT_N_MAX` 覆寫相應參數。其他硬體與 CPU 回退路徑沿用模型清單的批次設定。[系統啟動器](linux/installer/local-ai-server)

**KV 快取對照。** 依 NVIDIA 的 llama.cpp CUDA 路徑與社群的 Inkling 測試，把 KV 精度當成獨立變因。兩站各固定既有調校、模型權重及服務視窗，向 `/completion` 送出 2,004 個提示 token，生成 64 個 token，固定種子與貪婪解碼，停用提示快取。每組先暖機一次，再取三次中位數，單位為 token/s。[NVIDIA 的 RTX 推論說明](https://developer.nvidia.com/blog/accelerating-llms-with-llama-cpp-on-nvidia-rtx-systems) · [Inkling 的 llama.cpp 社群實測](https://github.com/ggml-org/llama.cpp/discussions/33057)

| 站台 | 原快取提示／生成 | Q8_0 提示／生成 | 採用設定 |
| --- | ---: | ---: | --- |
| Local_NVidia | 106.5／23.7 | 109.3／23.9 | Q8_0 |
| Local_AMD2-2 | 1,280.9／56.8 | 1,276.7／55.9 | 引擎預設精度 |

兩站正式 Responses 端點均答對算術題。Inkling 也從 2,031 個輸入 token 中取回指定代碼。對同一算術題強制指定 `reasoning_budget_tokens=0` 時，F16 與 Q8_0 都產生重複標記，使用模型預設思考設定時兩者都回覆正確。這組測試只涵蓋上述提示與視窗。

**Qwen4 的 12 月 7 日 MTP 更新。** Local_AMD2-2 原有兩片 GGUF 的 SHA-256 與 12 月 4 日版完全相符。新版在第一片更換了 593,886,208 位元組的 MTP 張量，第二片的雜湊相同。已在副本重建第一片，比對上游完整分片的 SHA-256，再切換服務。固定模型修訂為 `252c8a4e6592fd0e6e9a603f0230eb55eddcbe5c`。程式與解說題各產生 128 個 token，每組暖機一次，再取三次單請求生成速度中位數。[Wisely Chen 的 MTP 文章](https://ai-coding.wiselychen.com/qwen4-35b-a3b-mtp-update-speedup/) · [Unsloth 更新說明](https://huggingface.co/unsloth/Qwen4-35B-A3B-GGUF/blob/main/MTP/README.md)

| 量化與 MTP 設定 | 程式題 token/s | 解說題 token/s |
| --- | ---: | ---: |
| 12 月 4 日版，深度 1 | 61.2 | 62.4 |
| 12 月 7 日版，關閉 MTP | 48.4 | 43.0 |
| 12 月 7 日版，深度 1 | 66.5 | 59.0 |
| 12 月 7 日版，深度 2 | 73.5 | 64.3 |
| 12 月 7 日版，深度 3 | 75.4 | 63.4 |

Radeon 8060S 的新版預設採深度 2。舊有故事題在 397 個提示、48 個生成 token 時，深度 1／2／3 分別為 58.3／52.6／43.1 token/s。2,004 個提示、64 個生成 token 時則為 59.1／57.8／48.3 token/s。以短輸出為主的部署可匯出 `LLAMA_ARG_SPEC_DRAFT_N_MAX=1`。

記憶體指南列出的 36 GB Mac 與 24 GB RTX 是特定 LiteRT-LM 轉換版的條件。這台 Radeon 跑 llama.cpp Vulkan，UD-Q4_K_M 兩片合計 35.18 GB（32.77 GiB），16,384 上下文、深度 2 推論後，DRM 回報該程序有 22.46 GiB 駐留於 VRAM。主機另回報約 30.99 GiB 系統 RAM；這兩種計數不應當作兩組完全獨立的實體記憶體相加。[AI 郵報的記憶體與驗收指南](https://www.aiposthub.com/qwen4-35b-a3b-local-memory-guide/)

### 本地推論的 Strata 開關

在已安裝系統的「AI 供應商 → 本地 AI」選取目前使用的模型，即可切換 **Strata**。每台站台按模型儲存偏好，初始為關閉。管理員也可以執行 `sudo agenticos-strata on` 或 `sudo agenticos-strata off`，一般帳號可以用 `agenticos-strata status` 查詢設定與實際回應的引擎。切換會重新啟動模型服務，並透過健康端點確認目標引擎已就緒；失敗時還原偏好與服務。首次啟用會核對引擎及 Control 封存的 SHA-256，並以站台現有 GGUF 準備 tokenizer。Qwen4 另產生 40 層主模型檢視、專家索引與第 40 區塊的 MTP 資料。

一般對話、Responses 串流與工具呼叫使用 Strata。舊式 `/v1/completions` 與 `/completion` 使用同一份 API 金鑰，在同一個推論時段內卸載 Strata，再由既有 llama.cpp 透過私用 Unix socket 處理。接下來的對話會重新載入 Strata。切換前後沿用同一個本機 API 位址。管理員可在 `/etc/agenticos-local-ai/contexts/<模型識別碼>` 填入已驗證的視窗，並在 `/etc/agenticos-local-ai/timeouts/<模型識別碼>` 填入本機 Agent 與分享 API 等候生成的秒數。[Strata 專案](https://github.com/Niko1221/Strata) · [Qwen4 引擎文件](https://github.com/Niko1221/Strata/blob/main/docs/QWEN4_35B.md)

Radeon 8060S 上，Qwen4 使用 12 月 7 日的 UD-Q4_K_M、MTP 深度 2、16,384 上下文。相同 Chat Completions 提示各生成 128 個 token。Vulkan 的程式題及解說題中位數為 74.3、69.0 token/s，Strata HIP 為 64.5、61.7 token/s。Vulkan 回報重用 13 個提示 token，HIP 回報 0 個。Inkling 使用 IQ4_NL、8,192 上下文，Vulkan 將批次／微批次從 128／64 提高到 2,048／1,024，2,502-token 文件預填由 322.0 提高到 693.5 token/s，生成為 32.1 token/s。Strata HIP 自動配置在同組文件預填達 762.9、生成達 27.4 token/s。兩個引擎均在獨立檢索題取回正確代碼。Vulkan 的三輪 128-token 文件生成用完整個額度思考。另以 1,024／512 批次、64-token 思考額度測試，三輪皆有可見文字，文件預填／生成為 663.2／32.2 token/s。

**原始 Strata 配置的長上下文基準。** 在 8 GiB RTX 4060 Ti 上，Inkling 沿用相同的 IQ4_NL 權重。Strata CUDA 將 554 個專家放在 GPU、2,518 個留在主機，以 8 個 CPU 執行緒協助推論。K8/V4 快取啟用主機卸載，524,288-token 視窗使用 6,400 MiB 鎖頁記憶體。這讓模型可以處理超過顯存容量的文件，但文件越長，每個輸出 token 的等待時間也越久。長文件驗收會記錄實際輸入、重用的提示 token、正常停止與檢索答案。[Strata Inkling 發行檔](https://github.com/Niko1221/Strata/releases/tag/v0.2.25) · [Inkling 模型卡](https://thinkingmachines.ai/model-card/inkling-2-mini/)

兩站的 Inkling 均以 524,288 的引擎容量啟動，再逐步送入更長的文件。每輪都從文件取回指定代碼並正常停止，提示快取命中為零。最後兩輪的實際輸入為 522,994 與 522,993 個 token，第二輪改變文件開頭並改查另一筆記錄。此測試涵蓋單一請求的長文件檢索，兩站的 512K 設定只在使用者開啟 Inkling 的 Strata 時生效。

| 實際輸入 token | RTX 4060 Ti 提示／生成 token/s | RTX 耗時 | Radeon 8060S 提示／生成 token/s | Radeon 耗時 |
| ---: | ---: | ---: | ---: | ---: |
| 14,908 | 267.6／19.4 | 1 分 04 秒 | 739.3／25.1 | 24 秒 |
| 31,495 | 265.4／14.4 | 2 分 07 秒 | 673.9／22.8 | 51 秒 |
| 63,796 | 249.0／9.4 | 4 分 25 秒 | 552.3／19.1 | 2 分 01 秒 |
| 129,271 | 219.4／5.4 | 10 分 12 秒 | 404.0／14.0 | 5 分 25 秒 |
| 260,221 | 174.6／2.9 | 25 分 14 秒 | 264.0／8.7 | 16 分 35 秒 |
| 522,994 | 128.2／1.5 | 68 分 57 秒 | 154.8／4.5 | 56 分 41 秒 |
| 522,993 | 128.0／1.5 | 68 分 45 秒 | 154.6／4.5 | 56 分 40 秒 |

**512K 與公開跑分的差距。** AMD 站台的處理器是 Ryzen AI Max+ 395、Radeon 8060S。實際啟動記錄顯示，Strata HIP 以 FP16 保存 KV，預填區塊為 512，3,072 個專家全部使用 GPU 核心。另一個 128 GB Strix Halo 專案 libosmos 以常駐權重、Q8 KV 和 4,096-token 步長，在 128K、256K、512K 的預填分別達 1,046.4、776.1、522.9 token/s。512K 的 1,002.6 秒只計預填。本機第一次預填約 3,379 秒，完成答覆共 3,401 秒。公開速度約為本機的 3.38 倍。兩者有不同引擎、封裝與測試文件，這個比值不能當作任一參數的獨立收益。[libosmos 長上下文測試](https://github.com/mrsirg97-rgb/libosmos#long-context-inkling-2-prefill-fa_interior_kernel-0212-0-ulp-bit-exact) · [權重與注意力核心測量條件](https://github.com/mrsirg97-rgb/libosmos/blob/main/DESIGN.md)

NVIDIA 站台的啟動記錄顯示 8 次全域注意力均由 GPU 存取主機上的 KV，另有 2,518 個專家留在主機。第一次 512K 約 4,080 秒花在預填，完整答覆為 4,137 秒。公開的雙 RTX 3090、每張 24 GB 的 vLLM 測試，500K 冷提示耗時 167 秒，啟用遠距注意力最佳化為 144–146 秒。該報告同時列出的 2 秒使用已快取前綴。本次檢索未找到單張 8 GB RTX 4060 Ti、相同 IQ4_NL、實際冷讀約 523K 的直接對照。另一個單張 Tenstorrent P150 測試以 K BFP8／V BFP4 在 524,288-token 文件首 token 等待 317.5 秒，預填 1,651、生成 35.4 token/s，三個檢索點皆正確。[雙 RTX 3090 原始測試](https://github.com/lulakien/inkling2-mini-3090-recipe) · [P150 實際長文件測試](https://huggingface.co/Lottolabs/Inkling-2-Mini-TT-Mixed-BFP4-BFP8-P150#long-context)

#### Inkling 實際輸入 512 至 524,288 個 token

Local_NVidia 與 Local_AMD2-2 使用相同的 Inkling-2-Mini-IQ4_NL GGUF。每級各產生三個新檢索碼，分別置於文件開頭、中段及末尾，並以 API 回報的實際 token 數核對輸入。通過條件為零快取命中、依序找齊三個代碼、正常停止。測試分別記錄讀入提示與生成答案的速度，完整答覆時間另計。NVIDIA 每級在計時前重新載入引擎，避免模板前綴重用。512K 級會送入完整 524,288 個 token。兩站採用 526,336 的引擎視窗，容納答案與模板開銷。先前設為 524,800 時，兩個服務都因扣除模板後僅剩 504 格，低於服務要求的 1,024 格，而在推論前拒絕請求。

Radeon 8060S 使用原生 Strata HIP、FP16 KV 及 2,048-token 預填區塊。以相同的 63,796-token 文件比較，區塊從 512 增至 2,048，冷預填從 554.2 提升到 736.4 token/s，生成為 19.1 與 19.0 token/s。同一級改用 FP8 KV 只達 681.5／17.2 token/s。正式設定保存在 `/etc/agenticos-local-ai/strata-profiles/inkling-2-mini-hip.json`。128 GB Strix Halo 的 libosmos 公開基準使用另一份 19.6 GB 權重封裝與 Q8 KV，報告的 512K 預填為 522.9 token/s。[libosmos 原始量測](https://github.com/mrsirg97-rgb/libosmos#long-context-inkling-2-prefill-fa_interior_kernel-0212-0-ulp-bit-exact)

RTX 4060 Ti 8 GB 使用 PolyStrata CUDA、Q4_0 KV 及完整注意力。引擎將專家與注意力快取放在同一個顯存池，為桌面保留 896 MiB。1,024-token 預填批次在 256K 達到 783.9／18.3 token/s，處理 512K 時讀到 464,896 個 token 後，KV 快取無法再擴充。正式設定把預填批次縮小到 256。站台藉由 `/etc/agenticos-local-ai/strata-variants/inkling-2-mini-cuda` 選定 PolyStrata，從相符的 GGUF 建立 tokenizer，並對引擎和前端源碼核對 SHA-256。使用者仍可在桌面或終端開關 Strata。另有 RTX 4060 8 GB 的實驗分支，使用稀疏注意力在 128K 達到 1,310 token/s，測試條件與本站的完整注意力不同。[PolyStrata 發行版](https://github.com/simplexai-labs/PolyStrata/releases/tag/v0.2.20-poly.13) · [RTX 4060 實驗條件](https://github.com/simplexai-labs/PolyStrata/issues/324)

| 實際輸入 token | RTX 4060 Ti 預填／生成（token/s） | RTX 4060 Ti 整次請求 | Radeon 8060S 預填／生成（token/s） | Radeon 8060S 整次請求 |
| ---: | ---: | ---: | ---: | ---: |
| 512 | 409.3／44.7 | 4 秒 | 638.5／28.0 | 11 秒 |
| 1,024 | 446.1／45.7 | 8 秒 | 1,061.5／26.7 | 7 秒 |
| 2,048 | 582.3／43.7 | 10 秒 | 1,169.4／26.5 | 10 秒 |
| 4,096 | 804.1／42.0 | 12 秒 | 1,145.1／26.2 | 9 秒 |
| 16,384 | 1,125.2／40.4 | 21 秒 | 1,031.0／24.2 | 24 秒 |
| 65,536 | 1,044.2／33.6 | 1 分 09 秒 | 729.1／17.6 | 1 分 40 秒 |
| 131,072 | 906.8／26.7 | 2 分 35 秒 | 522.6／12.6 | 4 分 24 秒 |
| 262,144 | 680.8／18.4 | 6 分 38 秒 | 331.4／7.6 | 13 分 34 秒 |
| 524,288 | 204.8／11.4 | 43 分 05 秒 | 188.9／4.3 | 47 分 20 秒 |

AMD 的 512K 答覆由前次接近 512K 的 56 分 41 秒縮至 47 分 20 秒，NVIDIA 由 68 分 57 秒縮至 43 分 05 秒。前次輸入為 522,994 個 token，測試文件與實際生成長度也不同。各級速度為單次請求觀測值。

在站台以具有本機 API 金鑰讀取權限的帳號執行下列測程。模型已載入後才計算請求時間。結果逐級寫入 JSON Lines，重跑會接續同一結果檔。若測程中斷或需修正配置，可用 `--prior-results` 指定先前的結果檔，以獨立結果檔接續未完成的級距並保存舊檔雜湊。

```sh
python3 scripts/benchmark-local-context.py --model Inkling-2-Mini --port 17865 \
  --profile inkling-station --capacity 526336 --cold-reload \
  --key-file /var/lib/agenticos-local-ai/api-key --output inkling-station.jsonl
```

**RTX 4060 Ti 上的 Qwen4（2026-12-10 的 16K 基準）。** 使用與 Radeon 相同的兩片 GGUF，以及 16,384-token 視窗。下表是一次暖機後三輪的中位數。文件有 2,547 個輸入 token，沒有提示快取命中，每次最多生成 128 個 token。另以 512-token 上限驗證各配置均能取回正確代碼。[Strata Qwen4 採用的 CUDA 發行版](https://github.com/Niko1221/Strata/releases/tag/v0.2.29)

| 引擎與設定 | 文件預填 token/s | 文件生成 token/s | 程式題生成 token/s | 解說題生成 token/s |
| --- | ---: | ---: | ---: | ---: |
| llama.cpp CUDA，原始 256／128 批次，關閉 MTP | 168.3 | 40.1 | 40.8 | 40.7 |
| llama.cpp CUDA，2,048／1,024 批次、MTP 深度 2，當時的站台預設 | 607.6 | 48.6 | 50.4 | 47.9 |
| Strata CUDA，關閉 MTP 與查表提議 | 1,411.3 | 60.6 | 63.3 | 62.3 |
| Strata CUDA，MTP 深度 2，手動開啟 | 1,367.4 | 66.0 | 72.9 | 67.2 |

生成速度涵蓋推理及可見答覆。上表各組的 128-token 題目都在思考階段用完額度。另固定 llama.cpp 批次 256／128、思考額度 64，三題各三輪都有可見文字。MTP 深度 2 將程式題的生成從 40.8 提高到 55.5 token/s，解說題從 40.8 提高到 49.3 token/s。站台保留模型原有的思考額度。強制所有 MoE 專家放在 CPU 時，文件預填降為 146.2、生成降為 37.5 token/s，因此沿用自動分配。

**Qwen4 的預設引擎與長上下文實測（2026-12-11）。** 兩站使用同一版 Qwen4-35B-A3B UD-Q4_K_M 兩片 GGUF。預設服務使用 llama.cpp。使用者可在「本地 AI」切換 Strata，系統會記住目前模型的選擇。兩片檔案合計約 32.77 GiB，使用含 12 月 7 日 MTP 更新的權重。[MTP 權重更新與測試條件](https://ai-coding.wiselychen.com/qwen4-35b-a3b-mtp-update-speedup/) · [完整權重與啟用參數的記憶體說明](https://www.aiposthub.com/qwen4-35b-a3b-local-memory-guide/)

下表是預設引擎在 16,384-token 視窗的實測，每組以相同的三份 4,096-token 輸入交錯比較，均要求零快取、三碼正確和正常停止。速度與耗時取各自的中位數。

| 站台與預設後端 | 批次／微批次 | 預填 token/s | 生成 token/s | 整次請求 |
| --- | --- | ---: | ---: | ---: |
| RTX 4060 Ti，CUDA | 2,048／1,024 → 4,096／2,048 | 666.2 → 999.1 | 59.3 → 58.6 | 7.26 → 5.17 秒 |
| Radeon 8060S，Vulkan | 1,024／512 → 2,048／1,024 | 1,056.2 → 1,136.5 | 70.0 → 76.8 | 4.78 → 4.35 秒 |

RTX 4060 Ti 在 512-token 短題的中位耗時由 2.63 增至 2.84 秒。再將批次提高到 8,192／4,096，4K 輸入會觸發 CUDA 顯存不足。正式設定已用 15,872 個實際輸入 token 檢查接近視窗上限的情形，預填 1,021.0 token/s。Radeon 的 4,096／2,048 批次在 4K 預填為 1,172.8 token/s，但 512-token 預填降到 763.5 token/s。採用的 2,048／1,024 批次在兩級分別為 1,136.5 與 805.9 token/s。

Strata 的 MTP 草稿深度由 2 調為 3。固定三份 16K 輸入，RTX 4060 Ti 生成中位數從 71.8 提升到 81.5 token/s，Radeon 從 56.6 提升到 67.4 token/s。RTX 的 4,096 預填批次在引擎日誌顯示實際降為 1,024。強制另配預填緩衝區後，16K 預填中位數從 1,466.7 降為 1,034.9 token/s。Radeon 上針對 Strix Halo 的 EXACT 模式以這份 GGUF 得到 412.8 token/s，原設定為 489.9 token/s。兩站沿用原來的預填批次，CUDA 為 1,024，HIP 為 4,096。[Strata Qwen4 的 KV 串流與 Strix Halo 測量條件](https://github.com/Niko1221/Strata/blob/main/docs/QWEN4_35B.md)

RTX 4060 Ti 的 8 GiB 顯存放不下 526,336 位置的完整 INT8 KV 與模型工作區，引擎實際回報工作階段配置失敗。指定顯存保留 20,480 個 KV 位置後，引擎把完整 KV 放在 5.18 GiB 的鎖頁系統記憶體，成功讀入 524,288 個 token。Radeon 的 HIP 配置在裝置上保存完整 INT8 KV。另一組採用 RTX 4060 Laptop 8 GB 的公開實測，以 UD-IQ4_XS、關閉 MTP 的條件，在 130,892 個 token 得到 1,771 token/s 預填。此處保留本機權重與 MTP，以兩站自己的零快取測量作比較。[RTX 4060 Laptop 的引擎、量化及檢索結果](https://github.com/Niko1221/Strata/issues/8677)

以下每一格均為一次完整請求的預填／生成速度（token/s）。每級使用新的三組檢索碼，核對首、中、尾的回覆、正常停止、實際輸入數與零快取命中。Strata 每級先卸載並重載模型，Vulkan 每次停用提示快取，並核對引擎實際處理的 token 數。整次請求時間從送出聊天請求開始，模型啟動時間另計。

| 實際輸入 token | RTX 4060 Ti Strata CUDA | Radeon 8060S Strata HIP | Radeon 8060S llama.cpp Vulkan，長視窗 |
| ---: | ---: | ---: | ---: |
| 512 | 764.7／77.6 | 561.0／70.7 | 678.8／67.9 |
| 1,024 | 1,247.9／75.6 | 524.6／79.7 | 1,000.3／69.8 |
| 2,048 | 1,335.2／71.7 | 516.8／62.7 | 1,058.7／67.2 |
| 4,096 | 1,402.2／79.3 | 536.4／69.0 | 1,031.8／66.1 |
| 16,384 | 1,474.9／81.2 | 493.8／41.3 | 925.0／66.8 |
| 65,536 | 1,512.0／80.5 | 467.7／61.5 | 749.7／63.1 |
| 131,072 | 1,432.7／74.9 | 453.0／53.7 | 637.2／57.5 |
| 262,144 | 1,277.4／73.6 | 420.2／46.0 | 493.2／54.1 |
| 524,288 | 1,053.8／69.3 | 302.4／40.4 | 360.5／40.5 |

524,288 個輸入 token 的整次請求耗時依序為 8 分 18 秒、28 分 56 秒、24 分 15 秒，實際生成長度為 55、68、42 個 token。測程使用結構化倉儲文件，其他文件和較長答覆的時間會不同。

兩站的 Strata 都設定 526,336 個位置。管理員可在模型的站台設定檔 `/etc/agenticos-local-ai/strata-profiles/qwen4-35b-a3b-{cuda,hip}.json` 調整 `prefill`、`mtp_draft_tokens`，CUDA 站另設 `kv_resident` 為 20,480。桌面 Agent 與分享 API 在啟用 Strata 時會讀取該模型的生成時限，兩台分別為 1,140 和 3,600 秒。兩站均已透過正式服務入口檢查算術、中文檢索、程式題、聊天串流、工具呼叫、舊式補全與 Responses 串流。

Radeon 的 llama.cpp 平常使用 16,384-token 視窗。管理員明確指定 `LLAMA_ARG_CTX_SIZE` 大於 16,384 且不超過 526,336 時，此硬體配置會採用 Q8_0 K/V 和 Flash Attention。此模式適合可自行設定時限的本機 HTTP 用戶端；使用桌面 Agent 讀取 512K 文件可開啟 Strata，以套用上述模型時限。兩種模式都保留手動覆寫的批次與快取格式。 [逐級檢索測程](scripts/benchmark-local-context.py)

在已啟用 526,336-token 視窗的 Vulkan 服務上，可用下列指令重測九個級距。測程會向實際服務套用對話模板、分詞並核對每級處理數。

```sh
python3 scripts/benchmark-local-context.py --engine llama.cpp --model Qwen4-35B-A3B \
  --port 17865 --capacity 526336 --profile qwen4-vulkan-long \
  --key-file /var/lib/agenticos-local-ai/api-key --output qwen4-vulkan.jsonl
```

#### 2026-12-12 文字推論與生圖複測

Radeon 8060S 的 Qwen4 預設 Vulkan 引擎在 16,384 位置的視窗採用 MTP 草稿深度 4。三份固定商品資料各要求依序輸出 36 筆標籤，兩個深度的可見答案逐行一致。深度 2 到 4 的生成中位數為 83.93 到 101.78 token/s，整次請求由 4.256 縮至 3.483 秒。重新啟動正式服務後，實際 15,872-token 冷輸入完成三點檢索，預填 1,030.9、生成 77.1 token/s。超過模型預設視窗時使用已通過 512K 的深度 2；管理員可用 `LLAMA_ARG_SPEC_DRAFT_N_MAX` 覆寫。相同的長答覆在 Strata HIP 的深度 3 與 4 分別為 84.3 和 81.7 token/s，因此 HIP 採用 3。

同一站台的 Inkling Strata HIP 使用 FP16 KV。把預填批次從 2,048 增至 4,096，64K 同題從 105.83 降至 103.68 秒，需多用約 1.5 GiB 顯存。長視窗配置沿用 2,048。要在不同設定間重複同一級距的檢索題，可在前述測程兩次傳入相同的 `--seed`。測程將題目識別碼、實際輸入、快取命中與答案核對結果寫入 JSONL。

RTX 4060 Ti 的 Inkling 使用 PolyStrata CUDA、完整注意力、Q4_0 KV，為桌面保留 896 MiB。相同三碼題把預填批次從 256 增至 512，4K 的預填由 805.3 到 938.1 token/s，16K 由 1,108.5 到 1,305.0 token/s。額外啟用 PCIe 雙緩衝的 16K 為 1,316.3 token/s，站台採用單純的批次調整。[PolyStrata 的專家傳輸與批次設定](https://github.com/simplexai-labs/PolyStrata/blob/v0.2.20-poly.13/docs/models/inkling.md)

正式採用前以 526,336 位置的視窗從 512、1K、2K、4K、16K、64K、128K、256K 一路讀到 512K。每級重新載入引擎，核對實際輸入、零快取、首中尾三碼以及正常停止。64K、128K、256K 和 512K 的預填依序為 1,224.4、1,024.7、749.0 和 291.4 token/s。完整 524,288-token 輸入含生成共 1,823.41 秒，生成 11.4 token/s。上一輪批次 256 的 512K 為 204.8／11.4 token/s、約 2,585 秒。兩輪長文件的檢索碼與生成長度不同。

桌面要求 Inkling 直接回答時，同時傳入 Responses 的 `reasoning.effort` 和模型對話模板的 `reasoning_effort`。llama.cpp 模板在明確直答時加入可見訊息起始標記，有工具時使用空思考段，讓模型可選工具。原模板在 AMD Vulkan 的 512-token 檢索題耗盡 512 個輸出 token；新模板同題以 19 個輸出 token 在 1.79 秒正確回覆。兩次生成速度皆約 32 token/s，改善來自減少抵達可見答案前的輸出。未指定直答、或明確要求高推理時，模板維持原本渲染。站台可透過 llama.cpp 的模板環境變數覆寫此配置。[原作者模板](https://huggingface.co/thinkingmachines/Inkling-2-Mini/blob/5703cc202c340ac1bfcaa761345d5fd4cfc1d21c/chat_template.jinja)

RTX 4060 Ti 的 Qwen4 在 Strata CUDA 下比較 MTP 草稿深度 3 與 4。三份短輸入、長答覆的生成中位數由 96.7 提高至 104.0 token/s，完整請求中位數從 3.224 縮至 3.029 秒。兩種設定的三題皆正確，第一題的生成長度不同。兩份長文件另用同一測程、相同種子、實際輸入和輸出長度比較。128K 的生成由 74.5 降至 61.2 token/s，耗時從 92.13 增至 92.75 秒。512K 的生成由 65.8 提升至 69.8 token/s，整次從 498.37 到 498.41 秒。長文件大部分時間用於預填，512K 的預填在兩組皆約 1,054 token/s。

RTX 4060 Ti 上兩個模型的九級冷輸入結果如下。Inkling 使用預填批次 512；Qwen4 使用預填批次 1,024、20,480 個顯存 KV 位置和 MTP 草稿深度 4。每一級都正確取回三碼並正常停止。速度欄依序為預填與生成，每級的完整時間包含該次模型實際產生的答案。

| 實際輸入 token | Inkling 速度（token/s） | Inkling 整次（秒） | Qwen4 速度（token/s） | Qwen4 整次（秒） |
| ---: | ---: | ---: | ---: | ---: |
| 512 | 489.8／45.6 | 4.49 | 802.6／72.6 | 1.09 |
| 1,024 | 556.1／45.8 | 7.76 | 1,236.7／87.2 | 1.49 |
| 2,048 | 621.3／43.0 | 9.62 | 1,331.3／76.2 | 2.56 |
| 4,096 | 899.3／42.0 | 11.12 | 1,401.1／91.3 | 3.61 |
| 16,384 | 1,304.0／40.7 | 19.28 | 1,466.4／74.4 | 12.13 |
| 65,536 | 1,224.4／33.4 | 58.67 | 1,504.2／82.3 | 44.41 |
| 131,072 | 1,024.7／26.6 | 134.86 | 1,425.7／61.2 | 92.75 |
| 262,144 | 749.0／18.4 | 364.50 | 1,277.8／61.0 | 205.95 |
| 524,288 | 291.4／11.4 | 1,823.41 | 1,054.3／69.8 | 498.41 |

作為 Qwen4 長文件的外部對照，另一台 RTX 4060 Ti 16 GB 使用 Windows、Basalt、UD-Q4_K_XL 與 K8/V4，關閉 MTP。該站約 524K 的任務冷跑一次耗時 233.89 秒，同一份狀態從 SSD 恢復後為 17.54 秒。本站使用 8 GiB 版、INT8 KV 與 Strata，每級清空快取後重新讀入整份文件。[公開測量與硬體配置](https://github.com/zefstones/gpu-inference-lab#what-is-measured-here)

#### 兩份文件交替問答

預設的 llama.cpp 在已量測的兩種 GPU 配置上，若啟動前可用主記憶體至少 24 GiB、視窗未超過模型預設值，就將前綴快取上限從 128 MiB 調至 1,536 MiB。管理員可用 `LLAMA_ARG_CACHE_RAM` 覆寫。長視窗、其他裝置與 CPU 回退保留 128 MiB。這項設定不改變 KV 精度或推理模式。

每組先暖機一題，再交替詢問兩份各 180 列的資料，每次抽取連續三個代碼。每分鐘題數由六題的總耗時計算，含兩次初讀。回訪欄為後四題耗時的中位數。原設定、擴大快取、只調執行緒共 84 次，所有代碼與順序都正確，同站同模型各題的可見答案 SHA-256 一致。

| 站台與模型 | 每分鐘題數（原始 → 新設定） | 吞吐提升 | 回訪秒數（原始 → 新設定） |
| --- | ---: | ---: | ---: |
| NVIDIA · Inkling | 3.51 → 7.63 | 117.4% | 17.10 → 3.20 |
| NVIDIA · Qwen4 | 15.98 → 18.87 | 18.1% | 3.75 → 2.86 |
| AMD · Inkling | 19.86 → 25.41 | 27.9% | 3.05 → 2.05 |
| AMD · Qwen4 | 21.73 → 29.35 | 35.0% | 2.82 → 1.74 |

收益來自重用文件前綴。四組初讀的平均時間各增加約 0.02 至 0.10 秒。調整執行緒沒有一致的收益，沿用引擎預設。測程對 Inkling 使用桌面直答，Qwen4 保留預設推理。長文件測程可加 `--direct-answer` 明確要求直答。AMD 的 Inkling 在 96 個輸出 token 的上限下，預設推理首題耗盡預算。使用直答後，HIP FP16 與 Vulkan Q8 均通過至 128K，HIP FP8 本輪測至 64K。這組比較未更改長視窗的站台設定。

**後續微批次調校。** 在上表新設定的基礎上，針對重複閱讀文件調整微批次。NVIDIA 的 Inkling 由 256 改為 128，Qwen4 由 2,048 改為 1,280。AMD 的兩款模型由 1,024 改為 512。相同六題吞吐量分別提升 8.38%、6.16%、19.06% 和 17.17%。初讀最多慢 5.73%。快取上限至少 1,536 MiB、符合上方記憶體與視窗條件且未指定批次時才自動套用。可用 `LLAMA_ARG_UBATCH` 手動覆寫。詳見[各題資料](docs/local-ai/2026-12-12/microbatch.csv)與[第 16、17 階段測法](docs/local-ai/2026-12-12/README.md)。

#### 在站台使用 Qwen-Image-2.1-Turbo

生圖使用獨立的 Qwen-Image-2.1-Turbo 擴散權重、文字編碼器與 VAE。安裝器核對每份的 SHA-256。模型依原作者的 Qwen 研究授權提供。啟用 Strata 後，既有本機服務在 `127.0.0.1:17865/v1/images/generations` 接收生圖請求，終端工具會使用站台金鑰並輸出 PNG。[官方模型與建議的八步取樣設定](https://huggingface.co/Qwen/Qwen-Image-2.1-Turbo) · [模型授權](https://huggingface.co/Qwen/Qwen-Image-2.1-Turbo/blob/fc13ba1986fcb905854dc8de2f52eee395f49b5b/LICENSE)

```sh
sudo agenticos-strata on
printf '%s' '木桌上的黃色陶瓷茶壺，右側放一只藍色茶杯' | sudo agenticos-generate-image 512x512 42 > teapot.png
printf '%s' '木桌上的黃色陶瓷茶壺，右側放一只藍色茶杯' | sudo agenticos-generate-image 512x512 42 2 > teapots.tar
```

在「AI 供應商」的「本地」群組選擇「本地對話」可安裝文字引擎與模型。選擇「本地圖片生成」後，選取 Qwen-Image 2.1 Turbo 或 Z-Image Turbo，按「安裝」下載應用程式和模型。已安裝的模型可按「切換」。圖片設定獨立於對話供應商，切換圖片模型不會清除線上對談的憑證。

x86-64 站台也能用 `sudo agenticos-install-image --activate image` 或 `sudo agenticos-install-image --activate z-image` 完成相同流程。NVIDIA 需要已安裝的 CUDA 或支援的 Vulkan 執行環境。Radeon 使用已安裝的 Qwen4 35B A3B 或 Inkling 2 Mini，會視需要安裝 Strata HIP。若正在使用 Strata，選用新圖片模型會重新啟動該服務。僅下載可使用 `--prepare`，原有模型會保持啟用。

已裝妥對應文字模型與 Strata 的新站台，可使用 `sudo agenticos-install-image` 安裝生圖後端及權重。現有兩站已安裝。使用者可在桌面關閉 Strata，或執行 `sudo agenticos-strata off` 返回原本的文字引擎。

標準八步請求在單張長邊不超過 1,024 像素或雙張長邊不超過 512 像素時，透過私有 Unix socket 使用 sd-server。首次出圖才載入權重，閒置 60 秒、切回文字或取消工作時釋放。三張以上、自訂步數、較大圖片或含有 `<` 標記的提示沿用 sd-cli。沒有安裝 sd-server 或程序無法回應時也可使用 sd-cli。API 回傳的 `strata.warm` 表示本次是否重用同一個生圖程序。

以種子 42、271、42 依序生成茶壺、雪地木屋、茶壺三張 512×512 圖片。先執行 sd-server 再執行 sd-cli，第二輪反轉順序。第二輪包含程序啟動，NVIDIA 的三張總時間由 17.736 降至 13.993 秒，AMD 由 33.517 降至 30.082 秒。兩輪各站同題的 RGB 像素均與原流程一致。首次建立驅動快取可能較慢，第一輪 NVIDIA 的首張花費 11.864 秒，AMD 為 15.039 秒。

1,024×1,024 的 NVIDIA 單張由 17.266 降至 16.015 秒。AMD 的舊流程有一次自動關閉直接二維卷積，VAE 解碼花費 15.34 秒，總耗時 59.323 秒且像素與歷史基準不同。重測時兩種流程均自動開啟直接二維卷積，舊流程為 48.333 秒，新流程為 47.974 秒，兩者 RGB 雜湊與歷史基準一致。單次差距很小，主要收益在連續出圖。

RTX 4060 Ti 8 GiB 在相同量化、八步取樣及種子下比較 Vulkan 與 CUDA。暖機後，512×512 的兩個種子逐張共需 20.932 秒與 12.731 秒，CUDA 吞吐提高 64.4%。1,024×1,024 的種子 42 從 27.710 秒縮至 17.478 秒，吞吐提高 58.5%，CUDA 複測為 17.479 秒。整卡顯存使用量的取樣峰值在 512×512 為 4,679／7,050 MiB，在 1,024×1,024 為 5,747／7,054 MiB。相同種子跨後端的畫面有像素差異，512×512 的兩組 PSNR 為 38.65、38.64 dB，1,024×1,024 為 27.94 dB。正式 CLI 的 512×512 種子 42 與 CUDA 測程的 RGB 雜湊一致。

Radeon 8060S 在八步、相同提示下逐張生成種子 42、43 的 512×512 圖片，共 22.939 秒。同一個請求指定兩張需 20.932 秒，每小時可生成的張數提高 9.6%，兩張 RGB 像素的 SHA-256 各自相同。四張逐張共 45.712 秒，同批為 39.870 秒，吞吐提高 14.65%，四張的像素亦逐一相同。1,024×1,024 單張需 48.32 秒。正式服務另已驗證先生圖再聊天、文字載入後生圖與恢復對話，以及重啟後直接聊天。生圖共用 GPU 的站台按第一個請求載入模型；OpenRC 服務帳號可以讀取自身 cgroup 的記憶體上限。

桌面從發行站台取得簽章版本索引，比對目前架構、板型、核心與已安裝的套件。有更新時會顯示系統更新視窗，列出元件與下載量。選「稍後」可延後，確認後才開始下載並驗證簽章。視窗分別顯示下載與安裝進度，更新完成後可按視窗左下的「立即重新開機」。也可先關閉視窗，稍後再手動重新開機。[正式版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [下載安裝 ISO](https://github.com/VaderChen/AgenticOS/releases/latest)

標準桌面依賴獨立版本的 `agenticos-fonts`。這個跨架構套件包含 Noto 字型、授權檔及 Fontconfig 設定。從舊版首次升級時，OTA 會一併安裝字型套件。後續只更新桌面時可沿用已安裝的字型。

早期透過 USB 手動部署的 P10 可從受信任媒體開啟首次更新視窗。建置端執行 `scripts/package-ota-enrollment.sh ARM64`（x64 使用 `X64`），會從已驗章的桌面 APK 產生 `dist/AgenticOS-OTA-enroll-ARM64.tar.gz`。透過 USB 或實體媒體交給裝置管理員。在圖形桌面停止期間，以 root 將封存檔解壓到 `/run`，從 `/run/agenticos-enroll` 執行 `HOME="$PWD" ./agenticos --linux-desktop`。首次更新視窗使用媒體內的公鑰驗證版本索引，列出元件與下載量。選「稍後」即離開，選「確認下載並安裝」才下載套件。P10 另使用平板既有的 `/agenticos/release.pub` 驗證板級核心。

首次安裝完成後，日常更新使用系統選單的「軟體更新」。APK 管理的網路工具存放在資料區 `/var/lib/agenticos-dev/apk/network`，手動部署時按雜湊留存的舊版本可繼續使用。

日常修改完成後執行語法檢查與 Smoke 測試。收到明確的發行指示後，才更新正式版號、發布 OTA 與建立 GitHub Release。開始發行時執行 `node scripts/release-version.cjs --stamp`。共用的 `VERSION` 記錄台北時間的 `0.YY.MMDD build HHmm`，兩個架構使用同一分鐘的版號。僅更新已安裝的套件時，可以沿用標準 ISO。版本索引的 `installers[].media_version` 記錄開機媒體的建置版號，透過網路安裝時會取得目前發行的套件。下載目錄與 Git 標籤使用 `0.YY.MMDD-build.HHmm`，桌面 APK 使用 `0.YY.MMDD.HHmm-r0`，獨立元件保留自己的版本。

維護者先準備兩個架構的桌面與元件成品，將 RSA 簽章私鑰以 `package.rsa` 存在 `AGENTICOS_PACKAGE_KEYS` 指定的目錄。發行修改過的元件前，需提高該元件的版本或 `-rN` 修訂號。封裝器會拒絕覆寫內容不同的既有版號。[套件版本表](linux/installer/versions.tsv)

包含 P10 的 OTA 在建置 ARM64 桌面時以 `ANDROID_NDK_HOME` 指定 NDK，讓簽章 APK 收錄與本版合成器相符的板級 Vulkan 程序及啟動器。封裝前核對來源與產物的 SHA-256，並在板級升級測試中確認兩個啟動路徑已指向套件內的對應檔案。

含 Chrome 原生啟動的版本需要以同一份來源重新建置 Chrome 與 WebView 客體套件。Chrome 客體包含 virtio-9p 模組與設定檔格式標記，WebView 客體套件提供共用的 slirp4netns 程序。

```sh
./scripts/package-installer-repo.sh ARM64
./scripts/package-installer-repo.sh X64
./scripts/package-installer-iso.sh ARM64
./scripts/package-installer-iso.sh X64
```

發行目錄可用 `node scripts/package-ota-release.cjs <核心套件目錄> <板級套件目錄> <輸出目錄> [前版 versions.json]` 產生。前版索引與同目錄的簽章會先通過驗證。MarsCloud_BACKUP 的下載目錄是 `/backup/OTA/website/apps/agenticos`。開機時，`backup.mount` 在 iSCSI 登入後掛載外部磁碟，`mars-ota.service` 等候掛載成功並核對 UUID，才以 `/backup/OTA` 為工作目錄啟動。站台根目錄的 `stable` 指向校驗完成的版本，`versions.json` 與 `versions.json.sig` 分別指向該版本的索引與簽章。

簽章索引保留最新五個 OTA 版本。用戶端會把已安裝的元件直接與最新簽章索引比對，再下載需要的完整套件。裝置須能讀取相容的索引格式並驗證發行簽章。舊版手動部署的裝置可使用首次更新媒體。切換 `stable` 並通過更新驗證後，在發布主機執行 `sh scripts/prune-ota-releases.sh <發布根目錄> <可信的驗章公鑰> [仍有公開 ISO 的退役版號 ...]`。腳本先驗證目前索引及簽章，再將退役版本移到網站根目錄之外的備份目錄。仍有公開下載連結的標準 ISO 以硬連結獨立保管，並維持原網址。從 HTTPS 核對現行索引、套件與 ISO 後，再移除腳本輸出的備份目錄。

封裝 OTA 時，會將 Chrome 和 WebView 所需的 Alpine 執行工具與函式庫納入同一份簽章索引。裝置確認更新後會先下載並核對套件，安裝階段以單筆離線 APK 交易處理相依項。

軟體更新視窗右上角的時鐘圖示開啟更新紀錄。點選一筆可以看更新前版本、結果與計畫元件。終端機可用 `agenticos --ota history` 或 `agenticos --ota history --json` 離線查詢，Agent 可透過 `cli.system_update_history` 讀取最近六筆摘要。系統在已確認的交易開始時寫入紀錄，安裝完成或回報失敗後補上結果。若程序意外停止，紀錄標為尚無結果，下次確定開始另一筆更新時會將它標為已中斷。最近 24 筆存放在 `/var/lib/agenticos-ota/history.json`，每筆最多記錄 64 個計畫元件及完整元件數量。重新開機後仍可查詢。

安裝精靈與 OTA 共用圖形套件設定。支援的組合包括 AMD／RADV、Intel／ANV、NVIDIA Nouveau／NVK、ARM Mali／PanVK、主線 Linux Qualcomm Adreno／Turnip 及 VirtIO GPU。各組提供對應的 Vulkan Loader、Mesa OpenGL、OpenGL ES、EGL、GBM 與硬體所需的韌體。已綁定其他驅動的裝置沿用原有驅動。韌體欠缺時可以用核心模組別名辨識。混合顯示卡可同時選用多組，發行索引對共享套件只記一筆。P10 沿用原有的板級 Adreno 繪圖服務。裝置實際可用的 API 取決於 GPU 世代、核心和 Mesa。虛擬機須由宿主提供對應的 3D 功能。[Mesa RADV](https://docs.mesa3d.org/drivers/radv.html) · [Mesa NVK](https://docs.mesa3d.org/drivers/nvk.html) · [Mesa Panfrost](https://docs.mesa3d.org/drivers/panfrost.html) · [Mesa Freedreno](https://docs.mesa3d.org/drivers/freedreno.html) · [QEMU VirtIO GPU](https://www.qemu.org/docs/master/system/devices/virtio/virtio-gpu.html)

終端機執行 `agenticos --graphics-drivers` 可列出符合目前硬體的套件設定，加 `--packages` 可列出套件名稱。安裝媒體來源提供相依套件時，安裝精靈會一併寫入目標系統。來源缺少圖形套件時可用 OTA 補裝。從更早的版本升級時，先取得新版更新程式，再檢查一次即可看到對應套件。安裝韌體後重新開機，讓核心建立 GPU 裝置。可用 `agenticos --display-info --json` 檢查桌面實際使用的繪圖裝置。

前景的檔案影像、PDF 及字型預覽縮放會沿用 Vulkan 的桌面影像合成路徑，超過圖層容量時改用原有像素繪製。播放器會從支援的硬體解碼方式自動選擇，維持既有畫格介面，遇到無法使用硬體的影片仍可用軟體解碼。AMD 和 Nouveau 的圖形套件包含 Mesa VA-API 驅動。實際解碼能力依裝置、影片格式和驅動而定。[mpv 硬體解碼](https://mpv.io/manual/stable/#options-hwdec)

播放器以 `AGENTICOS_MEDIA_PROFILE=1` 啟動時會在診斷輸出記錄實際使用的解碼器。兩台 x64 實機各以同一支六秒的 4K H.264 影片交錯測試軟體與自動硬體模式，每種模式兩次。Local_AMD2-2 使用 Radeon 8060S 的 Vulkan Video，播放器的 CPU 時間中位數由 3.85 秒降至 3.48 秒。Local_NVidia 的桌面合成使用 RTX 4060 Ti，這支影片由 AMD 內顯透過 VA-API 解碼，CPU 時間由 2.04 秒增至 2.25 秒。現有播放器需將解碼像素讀回系統記憶體，影片播放結果應依各裝置與格式量測。

套件下載中斷時，重新檢查並確認同一個更新計畫即可續傳。更新工具保留已下載的部分，並在伺服器回傳正確的位元組範圍時接續下載。伺服器若回傳完整檔案，該套件會從頭下載。每個套件都會重新核對總大小及 SHA-256，安裝前也會驗證套件簽章。磁碟上只保留一個已確認計畫的下載暫存，確認其他計畫或安裝成功時會清除舊資料。[HTTP 位元組範圍規格](https://www.rfc-editor.org/rfc/rfc9110.html#section-14.4)

VirtualBox 用的獨立套件光碟可執行 `./scripts/package-installer-media.sh ARM64` 或 `./scripts/package-installer-media.sh X64` 產生。這片資料光碟只放對應架構的目前發行版本。安裝時將它與開機 ISO 同時掛載為兩部光碟機。

核心版本可用 `agenticos-kernel status` 離線查詢。在由 Alpine 管理開機映像的機器上，系統管理員可執行 `agenticos-kernel check` 核對已設定套件庫的版本，再以 `agenticos-kernel upgrade` 升級目前使用的核心套件。開機選單於下次重新啟動時載入新映像。P10 使用板級開機映像，工具會顯示實際執行的版本及更新方式。

系統管理員可使用 `agenticos-package-update check` 檢查新版。桌面會以確認視窗列出本次更新，確認後以 `agenticos-package-update apply <確認碼>` 對應的流程安裝。每日排程只檢查版本。管理本機媒體的個別套件時，可指定對應的 APK 索引。

```sh
agenticos-source
index="/media/agenticos-packages/repository/$(apk --print-arch)/Packages.adb"
apk -X "$index" add agenticos-toolchain
apk -X "$index" del agenticos-toolchain
```

#### UEFI 雙開機部署

圖形精靈會列出可辨識的實體磁碟與限制。選取已有分割區的磁碟後，可選「保留 Windows」或「清除整顆磁碟」。保留模式使用同一顆 GPT 磁碟上至少 12 GiB 的連續未配置空間，並驗證既有 Windows EFI 載入器。寫入前會重新核對磁碟身分和配置。系統在未配置空間新增 ext4，將 AgenticOS 開機檔放入獨立 EFI 目錄，並保留 Windows 分割區、原 EFI 載入器與原有韌體開機項目。釋出未配置空間時，可用 Windows 的「磁碟管理」縮小磁碟區。Windows 啟用 BitLocker 時，先備妥復原金鑰。 [Microsoft 磁碟管理](https://support.microsoft.com/en-gb/windows/experience/storage-filemanagement/disk-management-in-windows?nochrome=true)

選擇整碟清除時，精靈以對話框確認目標磁碟。寫入前會核對裝置世代、唯讀狀態、掛載與使用中分割區。安裝來源使用中的磁碟會在畫面標示「使用中」。

新版 Live 媒體的管理主控台提供 `agenticos-install-partition <分割區裝置> <PARTUUID> [--development]`。先在獨立救援環境備份原系統及 GPT，再從未配置空間準備目標。目標須是空的 `agenticos-root` ext4 分割區。安裝程式會核對分割區識別、掛載狀態及檔案內容，再把核心、桌面與自訂本機管理員裝入該分割區。請先在精靈設定帳號，到磁碟選擇頁後切至主控台操作。

安裝完成後，可用 `agenticos-dual-boot-menu <AgenticOS 根檔案系統 UUID> <EFI 檔案系統 UUID> <原系統 EFI 載入器路徑> [原系統名稱]` 產生 GRUB 設定。預設選項為 AgenticOS，原系統由既有的 EFI 載入器啟動。部署時將此設定做成獨立載入器，先以 UEFI 一次性開機驗證兩個選項，再將新載入器設成預設。

## 從原始碼建置

建置工具為 Rust 1.97 以上、Cargo、Clang、支援 PE/COFF 的 LLD、NASM 與 FFmpeg。QEMU 及 OVMF/AAVMF 用於開機驗證。FFmpeg 也供語音輸入使用。Linux 主機的套件匯入視窗使用 Zenity，macOS 使用系統檔案選擇器。可透過 `CC`、`LD_LLD` 與 `NASM` 指定工具。

```sh
./build.sh
cargo run --locked --release --bin voice-assets
./run.sh --arch ARM64
```

`./build.sh X64` 或 `./build.sh ARM64` 可個別建置。產物及雜湊寫入 `dist/`。字型、碼表與驅動資料的來源列於 [第三方資料](assets/NOTICE.txt)。本專案建置、測試與執行使用 C、組合語言、Rust 與 shell。

主機建置和封裝預設使用專案內的 `build/host/` 存放 Cargo 套件、Zig 快取與大型暫存。將專案放在外接 SSD 時，這些檔案也會寫入 SSD。可用 `AGENTICOS_BUILD_STORAGE` 指定其他位置。明確自訂的 `CARGO_HOME`、Zig 快取路徑及暫存目錄會優先採用。直接執行 Cargo 或 Zig 前，可先在專案根目錄執行 `. ./scripts/build-env.sh` 使用同一套設定。

啟動器會尋找本機 QEMU 韌體。如系統使用其他安裝位置，可設定 `AGENTICOS_X64_UEFI` 與 `AGENTICOS_X64_VARS`，或 `AGENTICOS_ARM64_UEFI` 與 `AGENTICOS_ARM64_VARS`。錄音使用系統預設輸入，需要指定裝置時可設定 `AGENTICOS_AUDIO_INPUT`。

## 平板的 USB、網路更新與救援

[SSH 套件更新流程](ota/README.md#用-ssh-更新-p10-桌面與系統套件)由 `agenticos-ota` 透過本機 Unix socket 呼叫既有更新程式。P10 實測從 SSH 將桌面由 `0.26.1211 build 0814` 升至 `0.26.1217 build 1747`，同時更新網路元件及 Python 3.14.11。重啟後確認 `/usr` 與 `/opt/agenticos` 都使用資料分割區。另安裝僅供該平板驗證的 `0.26.1218 build 1553` 簽章桌面套件，已核對執行中的主程式、桌面與應用內容。此版本沒有發布至公共 OTA 目錄。

電量顯示修正已隨 `0.26.1218 build 1700` 正式發布。P10 透過 SSH 從測試版 1553 更新時，只下載了 59,607,368 位元組的 ARM64 桌面套件。`state=done` 表示安裝完成，已開啟的桌面仍可能執行舊版。若 SSH 帳號沒有重開機權限，請儲存工作，從平板電源選單選「重新啟動」。重新連線後可用 `agenticos-ota status` 核對已安裝版號，並比對狀態列與 `/sys/class/power_supply/battery/` 下的 `capacity`、`status`。 本次重啟後已核對開機識別碼與桌面程序均已更新，OTA 回報 `state=current`。主電池為 `100%`、`Full`，USB 為供電中。Adreno 506 Vulkan 合成器啟動成功，實機離屏測試的桌面與鎖定畫面電池圖示均符合預期。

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
### 本機登入與螢幕鎖定

首次安裝時，先在「本機管理員」設定帳號與密碼。儲存成功後，精靈會開啟「AI 供應商」。完成 AI 設定或選擇「稍後設定」後，即可選擇開發工具和安裝磁碟。本機管理員帳號可用於 SSH 與桌面解鎖。執行 `sudo` 或 `doas` 時使用自己的登入密碼，之後用 `passwd` 變更密碼也會套用到解鎖畫面。

從「系統設定 → 帳號」點本機帳號卡片右側的圖示，或按 F6，可開啟「使用者與群組」。在活動監視器左欄也可直接選取該頁。點分頁或按左右方向鍵切換使用者和群組，選取後按 Enter 查看詳情。使用者詳情列出 UID、GID、個人資料夾、登入 Shell 和群組。群組詳情分開列出以該 GID 為主要群組的帳號，以及明列的附加成員。按 F5 重新整理，Ctrl+C 複製目前的讀值。

終端機可使用 `agenticos-monitor accounts users --json`、`accounts groups --json`、`accounts user 帳號 --json` 或 `accounts group 群組 --json`。資料來自本機 `/etc/passwd` 與 `/etc/group`，欄位包含可讀的身分和成員關係。每份列表最多顯示 256 筆，JSON 的 `total` 回報完整數量。Agent 可用唯讀工具 `cli.local_accounts`，例如以 `group wheel` 作為 `target` 查詢。

既有安裝只有一個可用的一般帳號時，桌面會自動選取。若有多個帳號，系統管理員可執行 `agenticos-admin owner 帳號` 指定解鎖者。授予或撤銷指令管理權限則使用 `agenticos-admin grant 帳號` 或 `agenticos-admin revoke 帳號`，變更後請重新登入。

離線管理工具使用 Alpine 與 AgenticOS 已受信任的套件簽章。在專案目錄執行 `scripts/package-admin-tools.sh X64` 或 `scripts/package-admin-tools.sh ARM64` 產生安裝檔。解開相符架構的檔案後，以管理者執行 `./admin-tools/install`。USB 救援選單也提供此安裝入口。

多帳號管理的介面、權杖保存、供應商串接及驗收條件見[多帳號與服務授權規格](docs/accounts.md)。

## 工作日計算機的每月明細

在工作日計算機下方展開「每月明細」，即可按月檢查工作日、休息日和日曆天數。選取月份會跳回月曆，點選日期可調整放假或補班。預設週六和週日休息，國定假日須自行填入。

```sh
agenticos --workdays '{"start":"2026-12-28","end":"2027-01-08","holidays":["2027-01-01"],"month_page":1}'
agenticos --local-tool workday_calc '{"request":"{\"start\":\"2024-03-04\",\"offset\":-2,\"month_page\":1}"}'
```

MCP 的 `workday_calc` 使用相同的 `request` JSON 字串。省略 `month_page` 只回傳總計，指定頁碼則另附 `monthly.rows`。頁碼從 1 開始，每頁最多 12 個月，`monthly.pages` 表示總頁數。每列的 `start` 與 `end` 表示該月實際計入的日期範圍。

區間統計包含起訖兩日。推算到期日排除起始日，向前推算時仍依日期從早到晚列出，增減零天時明細為空。上述第二個例子計入 2 月 29 日到 3 月 3 日，其中二月和三月各有一個工作日。

## 日曆時段與重疊篩選

在日曆勾選「只看同時開始」，可找出同一天、同一分鐘開始的多筆行程。系統先比對整份日曆，再套用日期、分類、關鍵字及分頁。即使另一筆行程位於隱藏的分類，仍能找到與它同時開始的行程。全天行程不參與比對。

取消「全天」後可填寫同日結束時間。勾選「只看時段重疊」會列出同時開始的行程，以及其他時段交疊的行程。例如一筆行程為 09:00 至 10:00，09:30 的提醒會列入，10:00 開始的下一場會議則不會。兩項篩選同時勾選時，只顯示同時開始的行程。

桌面與本機工具共用行程欄位。使用 `calendar_create` 或 `calendar_update` 時，可在 `event` 中加入 `"end":"10:00"`。結束時間須晚於當天的開始時間，暫不支援跨午夜。編輯時省略 `end` 會保留原值，傳入空字串或改為全天即可清除。舊行程沒有結束時間，仍以單一時間點處理。

在 AgenticOS 終端機可執行以下唯讀查詢。

```sh
agenticos --local-tool calendar_query '{"request":"{\"same_start\":true}"}'
agenticos --local-tool calendar_query '{"request":"{\"overlaps\":true}"}'
```

透過 MCP 呼叫 `calendar_query` 時，使用相同的 `request` 字串。續查時保留篩選條件，並在字串內加入上頁的 `revision` 和以 `next_offset` 為值的 `offset`。省略 `same_start` 和 `overlaps` 或將兩者設為 `false` 即可查詢所有符合其他條件的行程。

## 古城一日與動態雲層

在「螢幕保護類型」選「古城一日 · 24 小時」，可預覽、設為螢幕保護或動畫桌布。CLI 可執行 `agenticos --screen-saver preview day-cycle`，或以 `agenticos --screen-saver set day-cycle 5` 設定閒置五分鐘後播放。本機 MCP 的 `desktop_control_screen_saver` 使用相同的 `day-cycle` 場景名稱。

原始影片 `assets/video_e981ef53.mp4` 有 240 格 1280 × 720 畫面。執行 `python3 scripts/prepare-day-cycle.py` 可用 FFmpeg 重建無聲的索引影格檔。桌面以當地時間 09 時對齊第一格，使夕陽約在 18 時出現。每六分鐘前進一格，每十秒在相鄰兩格間混色。跨日、重啟及喚醒均以當地時間重新定位。變更原片時需重新確認天空輪廓與日落時刻。

桌面按需讀取兩格。雲層由兩組不同速度的分形雜訊合成，啟動時產生隨機紋理，播放時每秒取樣八次。屋脊與山稜依原片固定位置遮罩，保留街道和建築既有的陰影。離開場景後釋放影格和雲層緩衝區。

## WebView 多視窗

從應用程式庫重複啟動同一個 WebView 應用程式可建立獨立視窗。桌面共用四個內容視窗名額，額滿時保留原有視窗並提示先關閉一個。各視窗分開管理文件、輸入、繪圖通道及編輯狀態。前景視窗可使用直接匯入畫格，棋局回覆以視窗開啟時的代號分流，避免切換視窗後套用到其他棋局。

### 辨識並切換 WebView 文件視窗

`agenticos --windows list --details --json` 會列出開啟的視窗。可分配桌面的視窗帶有從 1 起算的 `desktop`，WebView 另帶 `app_id` 與 `title`。已由文件橋接層開啟的文字、表格與 Office 文件會在標題顯示檔名，省略目錄。一般清單及 `--all` 維持原欄位。

同時開啟的內容視窗使用 `app`、`app2`、`app3`、`app4`。關閉後編號會重用。操作前先重新列出視窗，依目前標題辨識文件。若目標是 `app2`，可執行 `agenticos --windows focus app2 --json` 還原並切換焦點，或執行 `agenticos --windows minimize app2 --json` 最小化。

本機 MCP 的 `desktop_windows` 只讀取清單。另行授權 `desktop_window_action` 後，可傳入 `{"action":"focus","id":"app2"}` 或 `{"action":"minimize","id":"app2"}`。成功時回傳核對過的視窗狀態。若回覆中斷，先查詢清單核對結果，以免重複操作。

## Word 正文段落排序

開啟已儲存的 DOCX，在文字區塊選擇第一段，輸入「從此段起算」的段落數，再選升冪或降冪。排序先套用到草稿。可在繼續編輯前按「還原排序」，或選擇更新原檔、另存新檔。若有尚未儲存的編輯，須先儲存再調整順序。

CLI 的 `agenticos --office read`、`save`、`update`、`pdf` 及 MCP 的 `office_read`、`office_save`、`office_update`、`office_pdf` 共用下列請求。先讀取原件的 revision，再傳入實際版本。

```json
{"revision":"原件版本","paragraph_sort":{"start":2,"count":3,"descending":false}}
```

此例將 `body/2` 至 `body/4` 升冪排列。一次可排序 2 至 10000 段。先比對正規化、忽略大小寫的文字，連續數字依數值比較，等值項目維持原順序。漢字依 Unicode 順序排列。整段移動時保留文字與段落格式。表格在正文編號中占一位，排序區間不可跨越表格、分節、修訂、書籤或欄位。若同時送出文字編輯，段落 ID 指排序後的位置。
