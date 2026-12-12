# AgenticOS Apple App 原型

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

macOS 與 iPadOS 共用啟動選單、環境管理和 ARM64 Linux 使用者空間相容層，直接啟動發行套件內的 `agenticos-desktop` ELF。macOS 在安裝時驗證並解包 APK。iPadOS 使用建置時從已簽章 APK 解出的資料包，App 安裝時核對資料包及 ELF 的 SHA-256。

## 目前功能

- ARM64 桌面會在各個環境中記住程式視窗的位置、大小與貼齊狀態。活動監視器會透過 macOS 的 Mach 計數器顯示用量、匿名頁面、常駐及壓縮記憶體，並在主機提供資料時顯示交換空間。

- 從「安裝 AgenticOS ARM64」可安裝多套 AgenticOS ARM64 環境並個別啟動。每套有自己的 `linux-root`、AgenticFS 資料卷和對話紀錄，存於 App 的 Application Support `AgenticOS/Environments/<UUID>`。桌面的「電源 → 立即關機」會結束本次 Linux 工作階段並回到系統環境選單。刪除前會顯示所選環境的確認視窗。
- Linux 執行層用 Unicorn 執行 CPU 指令。專案實作 ELF 載入、Linux 系統呼叫轉接、隔離檔案路徑及 `fbdev`、`evdev` 裝置。macOS 與 iPadOS 都在 App 程序內執行 Linux 相容層，透過圖形工作程序 ABI 將桌面合成、對話光帶和三角形場景提交給 Metal。相容層和 Metal 共用畫素記憶體，AppKit 與 UIKit 各自轉送平台輸入。 [Unicorn API](https://github.com/unicorn-engine/unicorn/blob/master/include/unicorn/unicorn.h) · [在 iOS 嵌入 Python](https://docs.python.org/3.14/using/ios.html)
- 測試覆蓋原始桌面程式的視窗、對話光帶、主控台鍵鼠和資料卷。Linux 透過標準 rtnetlink 與 sysfs 列舉有線介面 `eth0`，IPv4／IPv6 的 TCP 與 UDP socket 由 Apple 系統處理。DNS 與可讀取的路由資訊取自 Apple 系統。iPad 的 Wi‑Fi 與實體網路連線由 iPadOS 管理。
- 桌面麥克風與工具列的「語音對話」使用裝置麥克風。iPadOS 26、macOS 26 以上會在首次使用時下載所選語言的裝置端語音模型，之後可離線辨識。工具列的「朗讀回覆」透過系統音訊輸出。ARM64 Linux 程式可使用 ALSA `hw:0,0` 的交錯 16 位元 PCM 播放與錄音，App 透過 Apple Audio Queue 使用系統選定的輸出與輸入。錄音須先在 Apple 系統設定授予 App 麥克風權限。
- ALSA 的 `MMAP_INTERLEAVED` 可讓 Linux 程式直接存取 Apple 音訊佇列使用的 PCM 環形緩衝區，省去在相容層複製樣本。應用程式可透過 `snd_pcm_mmap_begin`、`snd_pcm_mmap_commit` 管理讀寫範圍，原有的 ALSA 讀寫模式也可使用。[ALSA 直接存取](https://www.alsa-project.org/alsa-doc/alsa-lib/group___p_c_m___direct.html) · [PCM 測試程式](Guest/alsa-mmap-smoke.c)
- ARM64 Linux 程式可透過 `fork`、`posix_spawn` 及 `execve` 啟動客體內的 ELF 或有已安裝直譯器的腳本，透過管線交換資料，並用 `waitpid` 取得結束狀態。服務管理及完整 `agenticos --linux-desktop` 服務程序仍在開發中。
- iPadOS 的 ARM64 執行層透過 Darwin `vm_copy` 處理 `fork()`。父子程序的私有映射共享完整宿主頁，任一方寫入時分離。共用映射依原有 Linux 語意保留。不符合宿主頁對齊、權限或執行層要求的範圍仍逐段複製。設定 `AGENTICOS_PROFILE_FORK=1` 可在 `desktop.log` 查看 `snapshot_bytes`，再加上 `AGENTICOS_COPIED_FORK=1` 可對照逐段複製路徑。[Apple 記憶體配置說明](https://developer.apple.com/library/archive/documentation/Performance/Conceptual/ManagingMemory/Articles/MemoryAlloc.html)
- 桌面內建的「終端機」透過 App 提供的 Linux `/dev/ptmx` 啟動客體 shell，支援鍵盤輸入、回顯、管線、視窗尺寸變更與 Ctrl+C。App 會在缺少時安裝隨附的 ARM64 BusyBox 和 `/bin/sh`，並補上使用者目錄。終端機建立的檔案隨各環境保存。BusyBox 的原始碼、授權及 Alpine 套件來源隨 App 封裝。[BusyBox 授權](https://busybox.net/license.html)
- 「模型設定 → 本地 AI」可從 AgenticOS 模型目錄下載適合裝置記憶體的 GGUF。App 核對檔案大小與 SHA-256，並透過內建 llama.cpp 執行推論。支援 Metal 的 Apple 裝置會將模型運算交給 GPU。權重由同一部裝置的環境共用，對話紀錄由各環境分別儲存。支援此功能的模型可在同一對話中重用已算過、且仍與輸入相符的 token 前綴。切換對話會建立新的推論上下文，進入背景會釋放快取。
- 模型設定接受 OpenAI 相容的 `/v1/responses` API。一般連線使用 HTTPS，Mac 本機模型可用 `http://127.0.0.1`。API 金鑰只保留在目前程序的記憶體中。
- 模型可呼叫 `linux_uname`，由 Swift 執行層載入安裝內的靜態 ARM64 ELF。執行層提供該工具所需的 A64 指令與 Linux ABI `uname`、`write`、`exit`，並將結果回送模型。 [Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst) · [Linux 系統呼叫慣例](https://man7.org/linux/man-pages/man2/syscall.2.html)

## macOS 影音播放

建置前請安裝 FFmpeg，或將 Xcode 的 `AGENTICOS_FFMPEG` 設成適用於目標架構的靜態執行檔絕對路徑。建置步驟會複製 FFmpeg 及非系統相依庫到 App 內，重新簽章並測試能否執行。發行二進位檔前請確認所用 FFmpeg 組態和各相依庫的授權條件。

播放音樂時可在上方切換封面、頻譜柱狀圖、聲線及兩者合併的顯示方式。播放控制列位於視窗下方，保留最多 10 點間距。

播放 FLAC、MP3 等音檔時，播放器會在背景分段解碼成暫存的 PCM 音訊，完成後開始播放。切換曲目或關閉播放器時會清除暫存檔。若預估解碼後超過 1 GiB、暫存空間不足或無法預解碼，會直接讀取來源檔，播放期間請保持磁碟連線。

開啟 MKV 或 WebM 時，App 會把已授權的檔案交給 FFmpeg，優先保留原影像，必要時轉成 H.264 或改用雙聲道 AAC。轉換完成後才開始播放，長片需要較多時間與暫存空間。

Netflix 使用暫存 WebView。各 AgenticOS 安裝環境在自己的 `Streaming` 目錄中保存加密的 HTTPS 持久 Cookie 和本機金鑰。此目錄使用擁有者專屬權限，與 Linux 憑證金庫分開。能讀取整個目錄的使用者也能取得金鑰，請勿分享該目錄。播放器不記錄登入密碼。網站登出、Cookie 到期或伺服器撤銷授權後，需要重新登入。

## 建置與使用

在已建置的 macOS App 執行 `python3 Scripts/fork-memory-smoke.py <AgenticOS.app>`，可核對多層子程序的私有頁、共用頁、頁面權限及 4 KiB 頁尾。

準備 Xcode、Zig 以及 ARM64 發行套件的 APK 和公鑰。Xcode 首次建置時會取得鎖定版本的 llama.cpp XCFramework 並核對套件雜湊。若簽出後缺少原型所需的桌面資源，先在專案根目錄執行 `scripts/prepare-source-assets.sh`，再執行 `cargo run --locked --release --bin image-build -- --resources`。進入 `apple-app/` 後執行以下指令。

```sh
sh Scripts/prepare-arm64-userland.sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
  ARCHS=arm64 CODE_SIGN_IDENTITY=- build
open .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

準備腳本預設使用 `VERSION` 所指向的 OTA ARM64 發行目錄與 `build/host/installer/trust/package.rsa.pub`。可用 `AGENTICOS_ARM64_REPOSITORY` 和 `AGENTICOS_APK_TRUST` 指定目錄。腳本會在本機準備 Unicorn，以及使用 Meson、Ninja、OpenSSL 和 zstd 建置的 `apk-tools`。macOS App 會連結建置所用 Xcode 內的 Python3 framework，並在同一程序載入隨附的使用者空間執行層。若 Zig 位於自訂路徑，可在 Xcode 設定 `AGENTICOS_ZIG`。

在 macOS 啟動選單按「安裝」，選取 AgenticOS ARM64 的 `.iso`。標準開機 ISO 依 SHA-256 對應至已簽章的發行索引。多個發行版共用同一張開機 ISO 時，使用索引中對應的最新發行版。含已簽章桌面與字型 APK 的套件 ISO 可離線安裝。每次安裝建立獨立環境，從清單按「啟動」即可進入桌面。`F9` 可開啟 AgenticOS 主控台。最低部署版本為 iPadOS 17、macOS 14。

啟動選單和設定使用 App 內附的 WebView 介面。右上角的齒輪可開啟「設定」，在「介面」調整語言與配色。「自動」依裝置的語言偏好選擇，配色預設為「明亮」。設定會保留在這部裝置。「關於」顯示建置時從專案 `VERSION` 讀取的版本，格式為 `0.YY.MMDD build HHmm`。

## iPadOS 實機

從 `apple-app/` 執行 `sh Scripts/prepare-ipad-userland.sh`。腳本會準備鎖定版本的嵌入式 Python、只包含 AArch64 CPU 的 Unicorn 解譯器，以及已驗證的 ARM64 Linux 資料包。iPad 版引擎在連結時使用 ThinLTO，讓編譯器能跨原始檔最佳化解譯器與原生輔助函式。使用已登記且開啟開發者模式的 iPad，將下列指令中的 DEVICE_ID 與 TEAM_ID 替換為裝置及開發團隊識別碼。 準備新版套件時，腳本會在本機保留先前已驗證的桌面 ELF。App 依執行檔的 SHA-256 選用對應的原生加速資料，因此既有環境可以繼續使用原先的桌面版本。

```sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=iOS,id=DEVICE_ID' -derivedDataPath .build/ipad-arm64 \
  DEVELOPMENT_TEAM=TEAM_ID -allowProvisioningUpdates build
```

也可以在 Xcode 選取這台 iPad，按 Run 安裝並開啟 App。接著安裝一套 ARM64 環境並啟動。桌面預設全螢幕，五指同時放在桌面並向內抓握會顯示工具列。按工具列的「全螢幕」可再次隱藏工具列。若五指抓握被 iPadOS 用於返回主畫面，可到「設定 → 多工處理與手勢」關閉四指與五指 App 切換。視窗大小由 iPadOS 的多工設定管理。[Apple iPad 手勢設定](https://support.apple.com/guide/ipad/change-multitasking-gestures-settings-ipad-ipad2q9j404h2/ipados)

本地模型下載完成後會自動供目前桌面的對話使用。要切換模型，可在「模型設定」選擇已安裝模型，或儲存 Responses API 設定。模型安裝請從 App 工具列進入。Linux 發行套件內的 Alpine 安裝器依賴 APK 與 OpenRC，目前由 App 提供模型下載及推論。

iPad 首次使用語音時，先允許 AgenticOS 使用麥克風並等待語音資源下載。錄音期間會顯示即時轉錄。說話後連續停頓 3 秒會自動結束錄音，也可再次點擊麥克風立即結束。「語音對話」會將辨識文字送給目前選用的模型。全螢幕對話頁會先顯示問題，接著顯示並朗讀模型的回答。桌面文字輸入欄位的聽寫會把辨識文字填回欄位，供使用者編輯。[Apple 裝置端語音資源](https://developer.apple.com/documentation/speech/assetinventory)

「主控台」會送出 Linux `F9`，「鍵盤」讓使用者以 iPad 鍵盤輸入桌面文字。Xcode 的 `AgenticOSUITests/iPadDesktopUITests/testInstallTouchAndRestoreDesktop` 實機測試會寫入 `/ipad-resume.txt`，從客體電源選單關機，確認回到 OS 選單，再重開 App 並讀回檔案。

## ARM64 開機動畫

Apple App 與 Linux 桌面使用相同的開機素材時，桌面透過 fbdev 傳送畫格編號與素材摘要，Apple 端直接在 Metal 共享緩衝區繪製。桌面仍負責計時與翻頁。摘要包含色盤、畫格範圍、時序及壓縮資料的 SHA-256。舊版 App、不同素材、旋轉面板或無法使用共享緩衝區時，桌面會自行繪製。一般 Linux PC 不會發出此請求。

更新素材後先重新產生資源，再建置兩端。可在 Mac 從專案根目錄執行以下像素比對，涵蓋拒絕加速時的回退、完整播放與跳幀。

```sh
cargo run --quiet --release --locked --bin image-build -- --resources
cc -std=c11 -Wall -Wextra -Werror -O2 -DAGENTICOS_LINUX -iquote build \
  apple-app/Scripts/boot-frame-smoke.c kernel/boot-splash.c -o build/boot-frame-smoke
build/boot-frame-smoke
```

## ARM64 桌面圖層轉換

Apple 相容層在封裝時比對桌面 ELF 的混合圖層迴圈，執行時核對程式碼和記憶體範圍。符合條件時，Apple CPU 可批次處理同一列的一般色值與圖層索引，最後一個像素交回客體處理。遇到指令變更、記憶體重疊、存取範圍不足或啟用記憶體觀測時，沿用客體原有流程。

在已準備好相容層的 Apple Silicon Mac 上，可從 `apple-app` 目錄執行以下測試。將 `$desktop` 設為該版本解包後的 ARM64 `agenticos-desktop` 路徑。設定 `AGENTICOS_INTERPRETED_MIXED_LAYER=1` 可在啟動 App 時停用這項最佳化，供效能對照。

```sh
export LIBUNICORN_PATH="$PWD/.build/unicorn-tci-mac"
.build/linux-arm64-python/bin/python -B Scripts/mixed-layer-row-smoke.py "$desktop"
.build/linux-arm64-python/bin/python -B Scripts/layer-color-row-smoke.py "$desktop"
```

## 連續拖曳與換幀

支援宿主全螢幕協定時，桌面會觀察按住指標期間的輸入間隔。若連續兩段間隔接近螢幕更新週期、上一筆已提交，而且下一筆預計落在換幀附近，桌面會短暫等候輸入。額外等待不超過四分之一幀，最長 3 毫秒。到達原定換幀時間後，有新輸入就可以繪製。放開、取消或更新率改變都會清除預測。原生 Linux 沿用原來的換幀時間。

可執行 `tests/pointer_frame_smoke.c` 核對不同更新率的等待上限。實機測量時，請讓每次縮放輸入至少跨越一個邏輯像素，並分別記錄 Metal 呈現時間、視窗邊角位置和 WebView 快照送出次數。動態桌布即使在視窗沒有移動時也會更新。

## 視窗陰影混色

支援宿主全螢幕協定的桌面會將圓角附近的短陰影列合併為四塊透明度遮罩。快取只保留形狀與透明度。移動、縮放或切換底圖時，混色器使用當前背景，拖曳結束時也會重新核對原始遮罩。若混色器無法一次處理整塊，桌面會逐列繪製。未啟用宿主協定的 Linux 桌面沿用原本的陰影路徑。

左右直邊每批最多處理 128 列。上下陰影中央寬度介於 32 至 4096 像素且能分開繪製圓角時，各以一塊遮罩提交。快取依每列實際透明度更新，涵蓋拖曳開始、放開及硬體遮罩切換。超出範圍或無法批次混色時，沿用逐列繪製。測試時要分別記錄桌面呈現率與視窗實際移動的位置數，因為動態桌布也會產生畫格。

更新時須一併重建 ARM64 桌面及其加速資訊。可在專案根目錄使用 `tests/theme_shadow_smoke.c` 比對逐點、逐列和整塊繪製。量測拖曳時，請對照 `desktop.log` 中的 `video_blend_row`、`video_blend_bitmap`、實際呈現時間與 App CPU 用量。

## 桌面小工具的線段混色

在 Apple App 內拖曳視窗時，桌面會重畫被遮住或重新露出的小工具。支援此功能的 ARM64 桌面會把縮放握把的三條斜線合成一張遮罩，並逐段快取網路流量圖的覆蓋率。折線端點仍依原順序混色，換主題時重新取得色彩。遇到過大的線段或無法批次混色的區域，桌面會逐點繪製。一般 Linux PC 沿用逐點繪製。

從 `apple-app` 執行 `sh Scripts/widget-line-smoke.sh` 可比對兩條繪圖路徑。更新此功能需重新封裝 ARM64 桌面，已安裝的舊桌面仍使用原本的繪圖程式。

## 內建動態桌布的 Metal 合成

Apple 面板更新動態桌布時，桌面會分開記錄 GPU 圖層更新和 CPU 畫布變動。若只有桌布換幀，仍會重新合成桌布區域，但可略過未變動的畫布掃描。上次完整面板提交成功、來源與尺寸相同，且共享緩衝區仍保留該次輸入時，也能省去整張索引畫面的複製。游標、視窗或狀態列變更仍依畫布變動區域處理。

在 Mac 上從 `apple-app` 執行 `sh Scripts/panel-input-smoke.sh`，可檢查面板輸入重用、共享區覆寫、部分畫面提交、變更尺寸與錯誤回退。這項測試替換了 Linux 的傳輸介面，實際顯示仍需在裝置上驗證。

直接輸出至面板時，若桌面寬高各自不超過面板的 90%，且畫面沒有旋轉或光帶，Metal 可讓同一組 16 × 16 個像素共用桌布、磨砂及狀態列的取樣結果。這條路徑保留雙線性插值，浮點捨入可能造成一個色階的差異。裝置不支援此核心或不符合上述條件時沿用原有合成方式。

可在 `desktop.log` 對照 `metal_wallpaper_scaled` 的畫格數與 `metal_wallpaper` 的 `direct` 次數。`metal_composition` 內的 `gpu_ms` 除以 `frames` 是該次執行中每次合成平均占用 GPU 的毫秒數，包含其他類型的合成。這個數字無法單獨推算螢幕更新率。

桌面和 Apple 圖形服務都支援 `GFX_THEME_SHARE_BYTE` 時，內建動態桌布依顯示器的垂直同步時間排程。桌面只傳送尺寸、主題、色彩和動畫相位。Metal 將圖案畫入私有緩衝區，磨砂與桌面合成直接讀取同一份像素。開啟玻璃效果時，即使視窗遮住半個桌面，背景仍會更新。若圖形服務沒有宣告支援、共享圖層已讓給 WebView，或需要 CPU 讀取像素，桌面會沿用原本的繪製流程。

在 `desktop.log` 核對 `metal_wallpaper_shared`、`metal_wallpaper` 的上傳像素與直接合成次數。這些計數包含影片桌布。測試內建主題時應單獨啟用該主題。離屏畫格通知只能量測產出速率，確認螢幕 FPS 需在前景檢查 Metal 的 `presentedTime`。

### 核對 Metal 實際呈現率

結束桌面後，可在該環境的 `desktop.log` 查看 `ipad_frame_timing` 或 `mac_frame_timing`。一般執行時只在記憶體累計，無須開啟逐幀追蹤。相同畫格序號、時間為零、重複或倒序的呈現時間都不會增加樣本數。少於兩筆有效樣本時不輸出這一行，可先查 `frame_transfer` 的 `presented`。

`samples` 是有效時間戳數量，`span_ms` 是第一筆至最後一筆的時間。`fps` 以樣本數減一除以這段秒數，包含靜止與暫停期間，範圍限於同一個畫格佇列。`longest_ms` 是最長間隔，`p95_upper_ms` 以 0.1 毫秒為單位向上取整，超過 100 毫秒以 -1 表示。動態桌布也會產生新畫格。評估視窗拖曳時，還需要比對視窗位置與輸入事件。

## MP4 桌布的 Metal 轉換

macOS 和 iPadOS 共用三個輪替的輸出緩衝區。當 BGRA 每列位元組數符合裝置的 Metal 對齊要求，且三個緩衝區都能建立紋理時，Core Image 會直接寫入輸出緩衝區，省下一次逐幀複製。其他尺寸沿用中間紋理與複製流程，保持原本的畫面比例和像素排列。

在 Mac 的 `apple-app` 目錄執行 `sh Scripts/wallpaper-metal-smoke.sh`，可用實體 GPU 驗證五種尺寸的像素、方向及緩衝區輪替。這是離屏測試。桌面 FPS 需另在 App 進入前景後量測實際呈現時間。

## 內嵌 WebView 快照

macOS 和 iPadOS 在主執行緒向 WKWebView 取得快照，再由背景工作讀取像素、轉換色彩及比對靜止畫面。每個頁面同時只處理一張快照。尺寸改變或重新載入時，App 會忽略尚未完成的舊快照。

拖曳改變視窗大小時，App 會用尺寸變更序號識別過期快照。即使視窗又回到原來的尺寸，也會丟棄變更前尚未完成的畫格。每個頁面最多快取兩個點陣圖緩衝區，容量以 256 KiB 為單位成長。差分比對或傳輸仍在使用的緩衝區不會被覆寫。不同尺寸可以重用同一塊記憶體，傳送時只包含目前畫格的像素。

Apple Silicon 上，符合尺寸、預乘透明度與 sRGB 格式的快照經由 Accelerate 的 vImage 讀入可重用緩衝區，接著用 NEON 原地完成通道重排與白底合成。其他格式或讀取失敗時交由 Core Graphics 繪製。

若縮放前最近兩次快照相同，App 會在拖曳期間保留這個判斷。每個新尺寸的第一張快照仍按螢幕更新節拍取得，後續同尺寸的探測間隔至少為 80 毫秒。新的尺寸或輸入會取消等待。偵測到同尺寸的內容變動後，取圖會恢復螢幕更新節拍。

視窗改變尺寸時，WebView 必須傳送完整畫格才能重新建立差分基準。App 依 `WEB_MAX_PIXELS` 與封包表頭設定傳送緩衝區，目前上限約 3 MiB。若系統拒絕，App 會逐級降低要求並保留分段續傳功能。下一張畫格仍須等客體確認接收。

在 Apple Silicon Mac 的 `apple-app` 目錄執行 `sh Scripts/web-snapshot-smoke.sh`，可核對完整畫格與分段傳輸的內容、寫入次數、像素、靜止判斷及傳送期間的緩衝區保留。客體測試須用 `linux/webview/protocol.h` 的 `web_size` 驗證尺寸。目前每邊最多 2,048 像素，總像素最多 786,432。這個上限只適用於內嵌網頁畫格，桌面解析度另行設定。

## 本機選配的 Linux ARM64 Chrome

Apple 版的桌面可在開啟 Chrome 時啟動同一環境專用的 X11 顯示服務。只使用客體內部的 Unix 通訊端，不對外開放 X11 或 RFB 的 TCP 連接埠。桌面直接連到顯示服務。每個環境都有獨立的 `Browser/home/browser/Profile`，瀏覽器不會自動繼承桌面的外接磁碟授權。這條路徑和內嵌網頁使用的 WKWebView 分開運作。

瀏覽器執行檔和相依庫須自行提供，請僅使用有權使用且已核對來源的精簡 ARM64 根目錄。需包含 `opt/google/chrome`、`usr/bin` 下的 Xtigervnc、xkbcomp、dash、sh、glibc 載入器及相依庫、XKB 資料、字型和精簡的系統帳號設定。連結請使用根目錄內的相對路徑。請勿使用含個人帳號或敏感資料的根目錄。

在 `apple-app` 下執行以下命令，再建置實機版。封裝工具拒絕覆蓋現有檔案。

```sh
mkdir -p .build
python3 Scripts/package-browser-runtime.py "$BROWSER_ROOT" .build/BrowserRuntime.tar.gz
```

每個環境首次啟動 Chrome 時會解開對應版本，需預留額外儲存空間。Chrome 會在完整視窗中開啟 `Browser/home/browser/index.html`。沒有這個檔案時會開啟空白頁。兩種情況都保留分頁列和網址列。為了讓第一個網頁先取得渲染程序，啟動時會停用工具列 WebUI 預載與網址列建議的 WebUI 版本。同時停用帶有背景頁的內建擴充功能，依賴這些元件的功能可能無法使用。Chrome 主程序沿用引擎預設的 64 MiB 位元碼快取，配置失敗時逐次減半重試。顯示服務與一般子程序各使用 16 MiB。Chrome 的 zygote 衍生程序各使用 32 MiB，以減少重複排版與繪圖時重新轉譯指令的次數。

Chrome 使用既有的 Linux 使用者空間相容層和沙箱。大型唯讀程式區段可由同一次工作階段的子程序共用。桌面仍由 Metal 呈現，Chrome 自身的 GPU 繪圖目前停用。外部網站、下載及長時間瀏覽仍需另行驗證。

在 Mac 建置後可用以下命令測試。請將 `APP` 指向建置完成的 macOS App，並確定 Zig 已安裝。`--tabs` 會在獨立暫存環境執行 ARM64 Chrome，透過桌面使用的顯示連線驗證點擊、按鍵、開啟第二個分頁及切回第一頁後的畫面。省略此選項可只測試啟動、隔離及資料保留。

使用 `--tabs --rounds 6` 可連續執行六輪點擊與按鍵，再測試分頁切換。每筆 `AOS_COST` 以毫秒記錄兩次畫面標記之間的經過時間、宿主 CPU 時間，以及各程序在相容層內累計的 CPU 時間。macOS 另記錄整個測試程序至今的常駐記憶體峰值（MiB），首次顯示網頁時會列出各程序的位元碼快取容量（MiB）。這些容量是預留的空間，實際常駐量可能較小。宿主 CPU 數值已包含各程序的成本，請勿相加。比較時請分開看首次操作及後五輪的中位數、最大值。Mac 測試端點每次讀取畫面後等待 250 毫秒才繼續輪詢，等待時間計入結果。此測試透過本機頁面顏色變化判定回應，無法量測實體螢幕的更新率或外部網站的網路延遲。

```sh
runtime="$APP/Contents/Resources/Arm64Userland"
LIBUNICORN_PATH="$runtime/unicorn/lib" PYTHONPATH="$runtime" \
  python3 -B Scripts/browser-session-smoke.py .build/BrowserRuntime.tar.gz --tabs
```

## 顯示與效能診斷

Apple 晶片和 Linux ARM64 使用相同的指令集。目前 Apple 版透過 Unicorn TCI 把客體指令區塊轉成位元碼並直譯執行。已接到 Apple 原生函式或 Metal 的工作才走對應的加速路徑。例如，桌面由 Metal 呈現，並不表示 Chrome 內部的排版、JavaScript 和繪圖能直接交給 GPU。

產生指令區塊時，若範圍從頁首起算且只涵蓋一至兩頁，Apple 版依虛擬頁號查找位址轉譯快取（TLB）主表，再核對標籤。其他範圍仍沿用完整搜尋。兩條路徑都會檢查備用表。執行 `python3 -B Scripts/tlb-pages-smoke.py` 前應設定和上方 Chrome 測試相同的 `LIBUNICORN_PATH` 與 `PYTHONPATH`，並使用已套用補丁的新建置。測試會讓客體重寫指令，核對跨頁、頁尾與相同索引的快取一致性。

「設定 → 環境 → 解析度」預設為「自動」。macOS 和 iPadOS 會依桌面可用區域的實體像素設定 framebuffer，並在視窗尺寸變更後請支援的 AgenticOS 桌面重新配置 framebuffer、版面和輸入座標。較舊的桌面沿用啟動時的解析度。選取 4K、1440p、1080p 或 720p 後，下一次啟動的 Linux 桌面會維持所選的固定解析度，App 依視窗等比例縮放畫面。ARM64 與 X64 PC 使用 Linux framebuffer 回報的面板模式。iPad 的開機動畫及 Metal 輸出使用視窗所在螢幕的 `nativeScale`。

iPad 全螢幕會從中心等比例放大以填滿可用畫面。長寬比不同時，五指向內抓握即可顯示工具列並查看完整桌面。macOS 的「自動」模式也會在等待新解析度時沿用等比例填滿，調整完成後使用新的 Linux 畫面尺寸。

Mac 和 iPad App 都會將目前螢幕的更新率轉交給 `fbdev`，並由 Metal 呈現畫格。對仍以固定 30 Hz 排程的發行版，相容層會比對套件 ELF 和已驗證的排程指令，再依螢幕更新率排定對話光帶下一幀。符合寫入函式特徵的 ELF 也會使用 Apple CPU 的原生光帶像素寫入。兩項最佳化皆從已簽署的 App 提供，已安裝的 Linux ELF 保留原始內容。

光帶的亮線在 Apple Metal 與 PC Vulkan 路徑按面板像素取樣，以次像素混色減輕斜線與曲線的鋸齒。Apple CPU 在 Linux 端的遮罩緩衝區容量足夠時重建光帶遮罩，並保留 Linux 的視窗遮蔽。`native_orb_mask` 記錄遮罩重建耗時，`ipad_native_orb_blit` 的 `ribbon_frames` 記錄逐像素呈現的畫格數。 Apple App 的 Metal 著色器讓同一邏輯欄的像素共用光帶相位與色彩，每個面板像素仍以兩個子像素樣本混色。

需要重繪整個桌面時，符合發行版指令與記憶體範圍檢查的光帶遮罩填色由 Apple CPU 整列寫入。`native_bulk_memory operation=glow_fill` 記錄處理次數與位元組數。可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_GLOW_FILL=1` 只關閉這段加速，對照相同解析度及動畫時間的更新節奏。編譯器產生的跨列向量填色迴圈也能由 Apple CPU 批次執行。`vector_rows_0` 等計數器記錄各區段的呼叫次數與處理位元組數，可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` 一併關閉矩形與向量填色加速。

發行套件內的 `memcpy` 與 `memset` 通過指令特徵比對後，符合記憶體權限及區域範圍的大塊操作由 Apple CPU 執行。`desktop.log` 的 `native_bulk_memory` 記錄呼叫與位元組數。桌面等待觸控或鍵盤時會在輸入可用後喚醒，並遵守 Linux 的等待期限。Linux 直接寫入 Metal 的共享記憶體。每次 fbdev 翻頁時，GPU 比對像素並更新可用的顯示緩衝區，重複的畫面不會送交呈現。Metal 快照無法使用時，CPU 會接手。啟用桌面效能診斷後，`ipad_frame_snapshot` 記錄 GPU 快照次數、處理總耗時與提交及完成處理的 CPU 時間，`ipad_frame_transfer` 的 `bytes` 只計算 CPU 複製的位元組。 Linux 圖形工作程序的共享映射直接使用 Metal 緩衝區。客體可重複送件，直到最後一段映射解除。 `ipad_metal_transfer` 記錄配置數、共用次數及暫時綁定次數。

在已核對發行檔的 ARM64 桌面上，翻頁執行緒等待 Metal 完成快照期間，桌面的其他執行緒可以繼續工作。GPU 完成後透過可重複使用的通知描述符喚醒翻頁執行緒，並發布對應畫格。`ipad_frame_snapshot` 的 `async_calls` 記錄非同步快照數。設定 `AGENTICOS_SYNC_FRAME_SNAPSHOT=1` 可對照同步路徑。[Metal 的 CPU 與 GPU 同步](https://developer.apple.com/documentation/metal/synchronizing-cpu-and-gpu-work)

Apple 相容層在查詢客體根目錄內的路徑時，使用 Darwin 的 `O_NOFOLLOW_ANY` 檢查父目錄，再透過目錄描述符檢查最後一層。遇到符號連結、上層目錄參照或無法完成檢查時，沿用完整路徑解析和根目錄範圍驗證。每次查詢都重新檢查，外接磁碟仍由授權的目錄描述符處理。可從 `apple-app` 執行 `LIBUNICORN_PATH="$PWD/.build/unicorn-tci-mac" .build/linux-arm64-python/bin/python -B Scripts/guest-path-smoke.py` 核對連結替換、隔離及描述符釋放。

一般檔案的私有 `mmap` 會由 Darwin 直接讀入客體使用的匿名記憶體，供動態載入器映射共享函式庫。關閉檔案描述符後映射仍然有效，`fork()` 後保留父子程序的寫入隔離。相容層會對通過雜湊驗證的內建字型沿用原有載入流程。設定 `AGENTICOS_PROFILE_FILE_MAPPING=1` 可在 `desktop.log` 查看映射次數及讀取位元組數。加上 `AGENTICOS_COPIED_FILE_MAPPING=1` 可對照原有的緩衝區複製路徑。[映射測試](Guest/private-mmap-smoke.c)

符合發行版指令與記憶體範圍檢查的矩形填色，由 Apple CPU 批次寫入像素列。Linux 先完成裁切與反鋸齒資料更新。`native_bulk_memory operation=rectangle_fill` 記錄實際處理的填色範圍。可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` 執行相同的拖曳測試，比較關閉矩形與向量填色加速後的結果。

反鋸齒的單像素、四象限混色和狀態列填色通過發行版指令比對後，交給 Apple CPU 處理。Linux 負責裁切、圖層取色及邊緣索引的配置。`native_bulk_memory` 會記錄 `coverage_pixel`、`coverage_quadrants` 和 `status_fill` 的執行次數。使用 `TEST_RUNNER_AGENTICOS_INTERPRETED_DESKTOP_BLEND=1` 可關閉這三個路徑，用相同的拖曳測試比對。

ARM64 上的 NEON 會平行計算四個象限的覆蓋率與各色彩通道，保留原始的整數捨入。可將 App 內的 `LinuxUserland/OrbBlitter.json` 傳給[四象限測試](Scripts/coverage-quadrants-smoke.py)，逐像素核對發行版的 ARM64 指令結果。

字型繪製沿用 Linux 桌面的裁切和色序。通過指令與記憶體檢查的字型列，由 Apple CPU 的 NEON 指令一次混合八個像素。需要讀取底層圖層時，整列沿用桌面的取色流程。用 `TEST_RUNNER_AGENTICOS_INTERPRETED_GLYPH_ROW=1` 重跑拖曳測試，即可與原始路徑比較。`desktop.log` 的 `operation=glyph_row`、`operation=bold_glyph_row` 記錄實際處理的列數和涵蓋的位元組數。粗體筆畫重疊時，Apple CPU 依客體順序混色兩次，並保留每一步的捨入。需要更新邊緣圖磚或查詢影像圖層時由客體處理。

遇到首次出現的字形，通過發行版指令及記憶體檢查的輪廓由 Apple CPU 點陣化，Linux 繼續負責字型解析與快取。`desktop.log` 的 `operation=font_raster` 記錄執行次數。將 `AGENTICOS_INTERPRETED_FONT_RASTER` 設為 `1` 可用原有路徑比對。

對 App 隨附的 TrueType 字型，相容層會核對客體的字形索引、輪廓及複合字形的子輪廓，再將輪廓解析和點陣化一起交給 Apple CPU。`operation=font_bitmap` 記錄處理次數。使用 `AGENTICOS_INTERPRETED_FONT_BITMAP=1` 可比較只加速點陣化的結果。

圖示筆畫可由 Apple CPU 更新 Linux 的 8 × 8 覆蓋遮罩。圓角和圖示共用的反鋸齒索引可由 Apple CPU 查找，圖磚配置和更新仍由 Linux 處理。`desktop.log` 的 `operation=icon_stroke` 和 `operation=edge_slot` 記錄使用次數。兩項可分別用 `AGENTICOS_INTERPRETED_ICON_STROKE=1` 和 `AGENTICOS_INTERPRETED_EDGE_SLOT=1` 切回原有路徑。

已通過指令比對的主像素與四象限可以在同一次 Apple CPU 呼叫中混色。已有圖磚和紀錄容量足夠時使用此路徑，需要配置時按 Linux 的既有流程處理。`desktop.log` 的 `operation=coverage_tail` 記錄成功次數。使用 `AGENTICOS_INTERPRETED_COVERAGE_TAIL=1` 可單獨關閉合併路徑。

清除已配置的反鋸齒邊緣資料時，Apple CPU 可批次處理通過記憶體權限與範圍檢查的區塊。可在 `desktop.log` 查看 `operation=edge_clear`，並用 `TEST_RUNNER_AGENTICOS_INTERPRETED_EDGE_CLEAR=1` 比對解譯路徑。

初次切換傳統桌面或變更解析度時，Linux 會配置畫面歷史資料，並建立每列像素所引用的圖層索引。若 ARM64 套件包含 `layerRowEntry`，且函式指令、向量常數與可讀範圍通過檢查，Apple CPU 就能直接執行同一份索引計算。舊版套件或無法驗證的列沿用原有執行路徑。`desktop.log` 的 `native_layer_row` 會列出成功次數與回呼內耗時，這個數字不含進出相容層的成本。

指令與記憶體配置通過比對時，未使用外部圖層的桌面可在 Apple CPU 上執行畫面變更比對。尺寸、格式或圖層改變時，由 Linux 管理畫格記憶體。`native_damage` 記錄原生比對次數和處理時間。`testDesktopWindowDragging` 在實機拖動桌面視窗並擷取畫面，可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_DAMAGE=1` 切換至解譯路徑做對照。拖曳樣本的畫格間隔包含 Linux 重繪、變更比對及觸控事件處理，可搭配 `present_ms` 和 `ipad_drawable_presented` 分辨每幀處理時間和實際上螢幕時間。 設定 `TEST_RUNNER_AGENTICOS_DRAG_REPETITIONS=10` 可在同一次實機測試連續來回拖曳十次。

`testConversationFramePacing` 會切到對話模式並擷取光帶畫面。關機後可從該環境的 `desktop.log` 讀取 `ipad_drawable_presented` 的實際上螢幕時間與 Metal 合成統計。`TEST_RUNNER_AGENTICOS_PACING_SECONDS=65` 可延長動畫量測至 65 秒。可用 `TEST_RUNNER_AGENTICOS_SOFTWARE_GRAPHICS=1` 重跑軟體合成基準。Linux 的既有圖形診斷仍用 `renderer=vulkan` 標示工作程序，實際後端由 `Apple Metal` 裝置名稱和 `ipad_metal_composition` 確認。

iPad 的 Metal 工作程序可將 Linux 送來的 2 至 4 個重繪區域放進同一個命令緩衝區。批次採用 Linux 的既有共享配置，可重用重疊的來源像素，各區域仍有獨立的輸出。超出批次條件時由 Linux 按原本的區域逐一重試。`desktop.log` 的 `ipad_metal_batch` 記錄批次與區域數，設 `AGENTICOS_METAL_SINGLE_TILE=1` 可比較逐區域提交。[批次像素測試](Guest/metal-batch-smoke.c)

iPad 的 64 位元 TCI 解譯器以連續暫存器將參數傳給原生輔助函式，並保留呼叫後仍要使用的暫存器值。若連續載入常數後緊接著呼叫輔助函式或寫入記憶體，解譯器會合併處理這些指令。若呼叫的所有參數在轉譯時已知，解譯器會將它們對齊存入位元碼，供 Apple CPU 直接讀取。解譯器也直接扣除區塊的指令數，並在時間片用盡時精確續跑。Linux 系統呼叫會一次讀取呼叫編號與六個參數，繪圖回呼也重複使用各自的暫存器緩衝區。開發時可用安裝了 Unicorn Python 綁定的 macOS Python 執行測試，將 `LIBUNICORN_PATH` 指向相同原始碼建置的 macOS ARM64 TCI 函式庫目錄。測試會比對 SIMD 查表、減法回呼、跨時間片的運算結果，以及記憶體例外後的續跑位置。[原生函式呼叫測試](Scripts/tci-call-smoke.py)

ARM64 解譯器直接寫入符合 Linux 權限的普通資料頁。每次快速寫入都會核對現行區域與權限。跨頁、唯讀、可執行映射、快照與受監看的寫入則交由完整的記憶體處理流程。[資料頁測試](Scripts/tci-ram-smoke.py)

iPadOS 的 ARM64 執行層可以直接用 Apple 系統時鐘處理桌面常用的 `clock_gettime` 與 `gettimeofday`。可直接寫入的客體資料頁由原生程式填入。跨映射或需要額外處理的請求沿用相容層，唯讀輸出會依 Linux ABI 回報 `EFAULT`。設 `AGENTICOS_PROFILE_CLOCK=1` 可在 `desktop.log` 查看 `linux_native_clock` 的呼叫數。加上 `AGENTICOS_PYTHON_CLOCK=1` 可與 Python 路徑比較。[Linux 時鐘介面](https://man7.org/linux/man-pages/man2/clock_gettime.2.html) · [時鐘測試程式](Guest/clock-smoke.c)

iPad 繪圖回呼直接讀取目前的 ARM64 一般暫存器。原生記憶體操作每次核對 SCTLR_EL1 的位址轉譯與對齊設定，切換設定或還原執行狀態會立即生效。

64 位元解譯器可用一個內部操作執行條件選擇、帶符號及無符號位元欄位擷取，以及反相後的 AND 或 OR。這些整數運算由 Apple CPU 執行。 在 Apple ARM64 上，發行版解譯器透過唯讀跳躍表選取指令處理函式，並直接測試 32 與 64 位元暫存器是否為零。[ARM64 運算測試](Scripts/tci-alu-smoke.py)

對於會更新條件旗標的 ARM64 立即數與位移暫存器加減法，解譯器以單一內部操作更新結果與 NZCV。相鄰的 CPU 狀態存取也可合併執行，保留單步、分支與時間片的原始指令位置。

一般記憶體同一頁內對齊的 ARM64 成對讀寫可由 Apple CPU 一次處理。裝置記憶體、跨頁存取與快照沿用原有處理流程。 相鄰的成對指令若沿同一頁連續遞增或遞減，可共用一次記憶體檢查，每組最多八對。 [成對讀寫測試](Scripts/tci-pair-smoke.py)

Apple ARM64 版在轉譯時記錄每個指令區塊引用的全域暫存器。分析哪些值仍需保留時，直接定址的區塊只同步這份清單。間接定址可能在後續分析中引入其他暫存器，仍會掃描完整清單。這項調整影響首次轉譯及快取失效後的重建成本。

[暫存器測試](Scripts/tci-globals-smoke.py) 每輪比較 8,192 個短區塊與 2,048 個長區塊，分別計時首次執行及兩次快取重用。每次執行後都以獨立計算的結果核對 X0 到 X30。執行前請按下方離散記憶體映射測試設定 `PYTHONPATH` 與 `LIBUNICORN_PATH`，再執行 `python3 -B Scripts/tci-globals-smoke.py`。輸出的時間單位為 CPU 奈秒。

每個 Apple TCI 解譯器預設預留 64 MiB 的位元碼空間。位址空間不足時會縮小預設配置，若仍然失敗則回傳記憶體不足，App 可繼續執行。 [多執行個體測試](Scripts/tci-buffer-smoke.py)

### 事件查詢效能測試

以 `python3 Scripts/event-poll-smoke.py` 檢查事件通知、跨頁存取、權限變動和訊號遮罩。若要比較兩版 App 的查詢成本，先在 `apple-app` 編譯一次測試程式，再用相同的 ELF 交錯測試兩版。測試使用暫存客體目錄，不會開啟既有環境。

```sh
zig cc -target aarch64-linux-musl -O2 -static Scripts/pselect-bench.c -o .build/pselect-bench.elf
python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app .build/pselect-bench.elf
```

`PSELECT_BENCH` 的 `ns_per_call` 是建立 192 段映射後，連續 4,000 次查詢已就緒描述符的平均經過時間。這項測試不包含網頁渲染或螢幕呈現。

### 離散記憶體映射測試

Apple 版執行層會先檢查記憶體區段是否各自獨立。符合條件時批次排序，遇到重疊、巢狀或需要裁切的區段時，依原有優先順序處理。Linux 程式在同一段保留空間內呼叫 `mprotect` 時，相容層只切分該保留區。跨區要求仍會核對整個範圍和權限。

Apple ARM64 相容層在程序結束時，先將所有子區段移出位址空間，再一次更新映射表，最後依原本的順序釋放各區段。程序執行期間的單次解除映射仍立即生效。`memory-regions-smoke.py` 會以 0、1、128、512、1,024 個區段各測五次，列出關閉引擎的 CPU 奈秒數，並核對另一個引擎仍可讀取共用頁面。這段時間不含建立映射、瀏覽器繪圖或分頁切換。

在 `apple-app` 執行以下指令時，請將 `app` 設為要測量的 Mac App 路徑。比較不同版本時，分別指定各自的動態函式庫，避免載入同一個本機引擎。

```sh
app=/path/to/AgenticOS.app
export PYTHONPATH="$app/Contents/Resources/Arm64Userland"
export LIBUNICORN_PATH="$PYTHONPATH/unicorn/lib"
python3 Scripts/memory-regions-smoke.py
python3 Scripts/file-views-smoke.py
zig cc -target aarch64-linux-musl -O2 -static Scripts/region-map-bench.c -o .build/region-map-bench.elf
python3 Scripts/mesa-smoke.py "$app" .build/region-map-bench.elf
```

測試用 ARM64 指令驗證讀寫、唯讀保護、映射空洞及重新配置後的初始值。`AOS_MAP` 的 `ns` 是在已保留的空間內啟用並首次存取 1,024 頁的總經過時間。三輪共用同一程序，每輪結束後解除映射。比較時應保留各輪數據和中位數，並另外量測應用程式的互動延遲。

### ARM64 動態函式庫的記憶體操作

相容層會在私有、可讀且可執行的 `libc.so.6` 映射中搜尋已核對的 AArch64 複製與填值函式。入口特徵只用於搜尋，完整指令的 SHA-256 必須相符才會註冊。子程序繼承映射時會重新比對指令。原生引擎在每次呼叫前再檢查程式碼、範圍和權限。小於 256 位元組、跨映射、重疊複製或不支援的函式仍由原路徑處理。

在 `apple-app` 使用前節的 Mac App 和 `LIBUNICORN_PATH`，將 `libc` 設為待驗證的 ARM64 glibc 檔案路徑，再執行下列測試。此測試要求兩種函式都符合已核對的實作。

```sh
PYTHONPATH="$app/Contents/Resources/Arm64Userland" python3 -B Scripts/libc-bulk-smoke.py "$libc"
```

測試會比對原始指令及加速結果，涵蓋未對齊、區段邊界、重疊、指令變更及唯讀頁。可設定 `AGENTICOS_INTERPRETED_MEMORY=1` 停用批次記憶體加速，以便診斷。

### ARM64 子程序的系統呼叫過濾

Apple 相容層只快取由架構與系統呼叫編號即可確定的 seccomp 結果。執行緒切換到不同的過濾鏈時會清空快取。涉及參數或指令位址的規則仍逐次判定。每個程序最多快取 512 個編號。

使用含有相同相容層的 Mac App，沿用上節的 `app` 和 `LIBUNICORN_PATH`，在 `apple-app` 執行下列測試。

```sh
PYTHONPATH="$app/Contents/Resources/Arm64Userland" python3 -B Scripts/seccomp-smoke.py
zig cc -target aarch64-linux-musl -O2 -static -Wall -Wextra -Werror Scripts/seccomp-clock-bench.c -o .build/seccomp-clock-bench.elf
python3 -B Scripts/mesa-smoke.py "$app" .build/seccomp-clock-bench.elf
```

`AOS_RULE` 依序列出模式、輪次、呼叫次數和總經過奈秒。模式 0 測固定規則，模式 1 新增依時鐘參數拒絕的規則，驗證先前的允許結果不會沿用。測試只涵蓋子程序的系統呼叫，Chrome 互動延遲需另外量測。

## Linux 圖形 API 與 Metal

ARM64 glibc 程式可透過標準 Linux Vulkan loader 載入 Mesa Venus。App 在同一程序解碼 Vulkan 指令，由 MoltenVK 送到 Metal。EGL 可建立離屏 pbuffer，桌面 OpenGL 由 Mesa Zink 轉為 Vulkan。客體與 GPU 的可見緩衝區透過共享記憶體交換。既有桌面合成器仍使用自己的 Metal 管線。

Venus 的 GPU 完成通知會透過原生管線喚醒 Linux 排程器。等待 GPU 的客體執行緒可以用 `poll` 休眠，期間其他客體執行緒可繼續執行。完成順序按各 GPU 佇列分開追蹤。`AGENTICOS_PROFILE_VENUS_FENCES=1` 會在 `desktop.log` 記錄提交數、完成數及等待回收的峰值。可用 `AGENTICOS_SYNC_VENUS_FENCES=1` 比對逐筆等待。編譯下方 Mesa 煙霧測試時加上 `-DAGENTICOS_VENUS_FENCE_SMOKE -rdynamic`，可在同一 Linux Vulkan 工作階段送出八筆 GPU 完成標記，驗證等任一筆、等全部以及逾時。[Mesa Venus](https://docs.mesa3d.org/drivers/venus.html)

準備腳本需要 CMake、Ninja、Zig、`pkg-config` 及可建立虛擬環境的 Python 3。已有執行層的開發環境可在 `apple-app` 執行 `sh Scripts/prepare-mesa-metal.sh macosx` 或 `sh Scripts/prepare-mesa-metal.sh iphoneos`。腳本核對鎖定的相依套件及 Mesa 原始碼雜湊，再交叉編譯並打包 Linux ARM64 Venus 驅動。Linux 環境首次使用新版時會把函式庫解開到該環境。

使用 ARM64 Linux glibc 工具鏈及 EGL、GL、Vulkan 開發套件編譯 `Guest/mesa-smoke.c`，連結 `-lEGL -lGL -lvulkan`。在 Mac 使用 `python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app /path/to/mesa-smoke` 測試。iPad 實機測試先將 ELF 複製到 App 容器的 `tmp/agenticos-mesa-smoke.elf`，再以 `TEST_RUNNER_AGENTICOS_MESA_SMOKE=1` 執行 `testDesktopWindowDragging`。檢查 `desktop.log` 的 GPU 名稱、讀回結果及 `mesa_smoke status=0`。

若要測試 OpenGL ES，編譯同一檔案時加上 `-DAGENTICOS_MESA_GLES_SMOKE=2` 或 `=3`，改連結 `-lEGL -lGLESv2 -lvulkan`。測試會列出兩個版本符合 RGBA8 離屏需求的 EGL 設定數。所選版本沒有相符設定時會回傳 3。成功時應同時看到 Apple GPU 名稱、`OpenGL ES GPU readback 16/16` 和 `GLSL ES GPU readback 16/16`。Chrome 的 ANGLE 還須另外驗證瀏覽器繪圖環境和網頁內容。

EGL pbuffer、OpenGL 與 Vulkan 的離屏繪圖均已驗證。ARM64 Vulkan 程式可用標準 `VK_KHR_display` 列舉 AgenticOS 面板，再透過 `VK_KHR_swapchain` 全螢幕呈現。Mesa 等待 Vulkan 佇列完成後，將 GPU 複製到 Venus 共享緩衝區的畫格交給既有 fbdev 呈現路徑。使用 ARM64 glibc 工具鏈編譯 [Vulkan 顯示測試](Guest/vulkan-display-smoke.c) 並連結 `-lvulkan`，可將四色畫格呈現到面板。X11、Wayland 與 musl 版 Mesa 的呈現仍待整合。Zink 在這組後端回報缺少邏輯運算、自訂邊框色及深度裁切控制，使用這些功能的程式可能有繪圖差異。

Vulkan 客體也可透過專案的 `AGENTICOS_FBIO_PRESENT` ioctl 顯示全螢幕畫面。程式先把 XRGB8888 像素寫入已映射的 Venus 緩衝區並等待 Vulkan 佇列完成，再提交指標、解析度與列距。macOS 與 iPadOS 的 Metal 快照均直接讀取同一份共享記憶體並更新顯示緩衝區。呼叫返回後可重用來源緩衝區。介面宣告在 [agenticos-fb-present.h](Guest/agenticos-fb-present.h)，可用 [四色情境測試](Guest/vulkan-present-smoke.c) 驗證實體解析度、非緊密列距與非零偏移。iPad 的 `desktop.log` 會記錄 `ipad_venus_frames`，設定 `AGENTICOS_PROFILE_DESKTOP=1` 可查看實際呈現的序號。[Metal 共享緩衝區](https://developer.apple.com/documentation/metal/mtldevice/makebuffer%28bytesnocopy%3Alength%3Aoptions%3Adeallocator%3A%29)

使用 ARM64 glibc 工具鏈編譯 `Guest/vulkan-present-smoke.c` 並連結 `-lvulkan`。在客體執行測試程式時加上 `--paced`，會按 60 Hz 提交 120 張畫格。iPad 可從 `ipad_drawable_presented` 的時間戳計算實際更新率。

iPad 的 Vulkan FIFO 交換鏈會按螢幕更新週期排程，最多同時保留兩張待呈現畫格。Metal 確認實際上屏後，相容層喚醒等候緩衝區的 Linux 執行緒。`vulkan-display-smoke --burst` 會連續提交 120 張含相鄰重複內容的畫格。啟用 `AGENTICOS_PROFILE_DESKTOP=1` 後，可從 `desktop.log` 的 `ipad_drawable_presented` 量測上屏間隔。[Vulkan FIFO 呈現規格](https://github.com/KhronosGroup/Vulkan-Docs/blob/main/chapters/VK_KHR_surface/wsi.adoc)

## macOS Smoke 測試

Linux 桌面測試會在隔離的測試目錄中驗證並安裝兩套 ARM64 AgenticOS APK，核對原始桌面 ELF 的 SHA-256。測試用 AppKit 鍵盤輸入指令並點擊 Linux 主控台的執行按鈕，在兩套環境的同一路徑寫入不同資料。關閉 App 後分別再啟動兩套環境，確認內容保留並能返回啟動選單。JSON 結果和畫面存放於 `.build/native-smoke/`。

```sh
python3 Scripts/native-desktop-smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

共用對話流程另有 smoke 測試。它讓模型自動呼叫 Linux 工具，取得客體輸出並回答，再重開 App 核對訊息內容、順序和 ID。

```sh
python3 Scripts/smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app \
  --base-url http://127.0.0.1:8080/v1 --model qwen3-local
```

測試需使用支援 Responses API 及工具呼叫的服務。若服務需要驗證，可將金鑰設為 `AGENTICOS_SMOKE_KEY` 環境變數。本機驗證使用 llama.cpp 和 Qwen3 0.6B，模型服務獨立於 App。[llama.cpp 伺服器文件](https://github.com/ggml-org/llama.cpp/tree/master/tools/server) · [Qwen3 0.6B](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF)

## macOS 介面測試

這個測試透過視窗填寫模型設定、輸入訊息、送出，並檢查重新開啟視窗後的工具輸出與回覆。使用測試專用的 App 識別碼和資料夾。測試需使用無金鑰的本機 Responses API。

```sh
TEST_RUNNER_AGENTICOS_UI_TEST_BASE_URL=http://127.0.0.1:8080/v1 \
TEST_RUNNER_AGENTICOS_UI_TEST_MODEL=qwen3-local \
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-ui \
  -parallel-testing-enabled NO ARCHS=arm64 CODE_SIGN_IDENTITY=- \
  AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.uitesthost test
```
