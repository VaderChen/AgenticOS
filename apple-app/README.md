# AgenticOS Apple App 原型

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

macOS 與 iPadOS 共用啟動選單、環境管理和 ARM64 Linux 使用者空間相容層，直接啟動發行套件內的 `agenticos-desktop` ELF。macOS 在安裝時驗證並解包 APK。iPadOS 使用建置時從已簽章 APK 解出的資料包，App 安裝時核對資料包及 ELF 的 SHA-256。

## 目前功能

- 從「安裝 AgenticOS ARM64」可安裝多套 AgenticOS ARM64 環境並個別啟動。每套有自己的 `linux-root`、AgenticFS 資料卷和對話紀錄，存於 App 的 Application Support `AgenticOS/Environments/<UUID>`。桌面的「電源 → 立即關機」會結束本次 Linux 工作階段並回到系統環境選單。刪除前會顯示所選環境的確認視窗。
- Linux 執行層用 Unicorn 執行 CPU 指令。專案實作 ELF 載入、Linux 系統呼叫轉接、隔離檔案路徑及 `fbdev`、`evdev` 裝置。macOS 的 AppKit 顯示 framebuffer 並轉送鍵鼠。iPadOS 內嵌 Python 與 Unicorn 的 TCI 解譯器，透過圖形工作程序 ABI 將桌面合成、對話光帶和三角形場景提交給 Metal。相容層和 Metal 共用畫素記憶體。`fbdev` 提交後由 Metal 顯示畫面，UIKit 轉送觸控。 [Unicorn API](https://github.com/unicorn-engine/unicorn/blob/master/include/unicorn/unicorn.h) · [在 iOS 嵌入 Python](https://docs.python.org/3.14/using/ios.html)
- 測試覆蓋原始桌面程式的視窗、對話光帶、主控台鍵鼠和資料卷。Linux 透過標準 rtnetlink 與 sysfs 列舉有線介面 `eth0`，IPv4／IPv6 的 TCP 與 UDP socket 由 Apple 系統處理。DNS 與可讀取的路由資訊取自 Apple 系統。iPad 的 Wi‑Fi 與實體網路連線由 iPadOS 管理。
- 桌面麥克風與工具列的「語音對話」使用裝置麥克風。iPadOS 26、macOS 26 以上會在首次使用時下載所選語言的裝置端語音模型，之後可離線辨識。工具列的「朗讀回覆」透過系統音訊輸出。一般 Linux 音訊裝置、服務管理、子程序和完整 `agenticos --linux-desktop` 服務程序尚待支援。
- 「模型設定 → 本地 AI」可從 AgenticOS 模型目錄下載適合裝置記憶體的 GGUF。App 核對檔案大小與 SHA-256，並透過內建 llama.cpp 執行推論。支援 Metal 的 Apple 裝置會將模型運算交給 GPU。權重由同一部裝置的環境共用，對話紀錄由各環境分別儲存。
- 模型設定接受 OpenAI 相容的 `/v1/responses` API。一般連線使用 HTTPS，Mac 本機模型可用 `http://127.0.0.1`。API 金鑰只保留在目前程序的記憶體中。
- 模型可呼叫 `linux_uname`，由 Swift 執行層載入安裝內的靜態 ARM64 ELF。執行層提供該工具所需的 A64 指令與 Linux ABI `uname`、`write`、`exit`，並將結果回送模型。 [Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst) · [Linux 系統呼叫慣例](https://man7.org/linux/man-pages/man2/syscall.2.html)

## 建置與使用

準備 Xcode、Zig 以及 ARM64 發行套件的 APK 和公鑰。Xcode 首次建置時會取得鎖定版本的 llama.cpp XCFramework 並核對套件雜湊。若簽出後缺少原型所需的桌面資源，先在專案根目錄執行 `scripts/prepare-source-assets.sh`，再執行 `cargo run --locked --release --bin image-build -- --resources`。進入 `apple-app/` 後執行以下指令。

```sh
sh Scripts/prepare-arm64-userland.sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
  ARCHS=arm64 CODE_SIGN_IDENTITY=- build
open .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

準備腳本預設使用 `VERSION` 所指向的 OTA ARM64 發行目錄與 `build/host/installer/trust/package.rsa.pub`。可用 `AGENTICOS_ARM64_REPOSITORY` 和 `AGENTICOS_APK_TRUST` 指定目錄。腳本會在本機準備 Unicorn，以及使用 Meson、Ninja、OpenSSL 和 zstd 建置的 `apk-tools`。App 由 `/usr/bin/python3` 載入隨附的使用者空間執行層。若 Zig 位於自訂路徑，可在 Xcode 設定 `AGENTICOS_ZIG`。

安裝後從清單按「啟動」。進入 Linux 桌面後，`F9` 可開啟 AgenticOS 主控台。最低部署版本為 iPadOS 17、macOS 14。

## iPadOS 實機

從 `apple-app/` 執行 `sh Scripts/prepare-ipad-userland.sh`。腳本會準備鎖定版本的嵌入式 Python、只包含 AArch64 CPU 的 Unicorn 解譯器，以及已驗證的 ARM64 Linux 資料包。使用已登記且開啟開發者模式的 iPad，將下列指令中的 DEVICE_ID 與 TEAM_ID 替換為裝置及開發團隊識別碼。

```sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=iOS,id=DEVICE_ID' -derivedDataPath .build/ipad-arm64 \
  DEVELOPMENT_TEAM=TEAM_ID -allowProvisioningUpdates build
```

也可以在 Xcode 選取這台 iPad，按 Run 安裝並開啟 App。接著安裝一套 ARM64 環境並啟動。桌面預設全螢幕，五指同時放在桌面並向內抓握會顯示工具列。按工具列的「全螢幕」可再次隱藏工具列。若五指抓握被 iPadOS 用於返回主畫面，可到「設定 → 多工處理與手勢」關閉四指與五指 App 切換。視窗大小由 iPadOS 的多工設定管理。[Apple iPad 手勢設定](https://support.apple.com/guide/ipad/change-multitasking-gestures-settings-ipad-ipad2q9j404h2/ipados)

本地模型下載完成後會自動供目前桌面的對話使用。要切換模型，可在「模型設定」選擇已安裝模型，或儲存 Responses API 設定。模型安裝請從 App 工具列進入。Linux 發行套件內的 Alpine 安裝器依賴 APK 與 OpenRC，目前由 App 提供模型下載及推論。

iPad 首次使用語音時，先允許 AgenticOS 使用麥克風並等待語音資源下載。錄音期間會顯示即時轉錄。說話後連續停頓 3 秒會自動結束錄音，也可再次點擊麥克風立即結束。「語音對話」會將辨識文字送給目前選用的模型。全螢幕對話頁會先顯示問題，接著顯示並朗讀模型的回答。桌面文字輸入欄位的聽寫會把辨識文字填回欄位，供使用者編輯。[Apple 裝置端語音資源](https://developer.apple.com/documentation/speech/assetinventory)

「主控台」會送出 Linux `F9`，「鍵盤」讓使用者以 iPad 鍵盤輸入桌面文字。Xcode 的 `AgenticOSUITests/iPadDesktopUITests/testInstallTouchAndRestoreDesktop` 實機測試會寫入 `/ipad-resume.txt`，從客體電源選單關機，確認回到 OS 選單，再重開 App 並讀回檔案。

## 顯示與效能診斷

macOS 和 iPadOS 啟動 Linux 桌面時，會把目前顯示區域換算成實體像素，設定 framebuffer 並用同一尺寸轉換滑鼠與觸控座標。ARM64 與 X64 PC 使用 Linux framebuffer 回報的面板模式。三條路徑共用邏輯桌面的縮放規則，保留介面可操作的尺寸。執行中調整 App 視窗時，會按比例呈現目前畫面。Linux 在下次啟動讀取更新後的 framebuffer 模式。

iPad App 會以所在螢幕的更新率設定顯示節奏，將 `CADisplayLink` 回報的更新率轉交給 `fbdev`。對仍以固定 30 Hz 排程的發行版，相容層會比對套件 ELF 和已驗證的排程指令，再依螢幕更新率排定對話光帶下一幀。符合寫入函式特徵的 ELF 也會使用 Apple CPU 的原生光帶像素寫入。兩項最佳化皆從已簽署的 App 提供，已安裝的 Linux ELF 保留原始內容。

光帶的亮線在 iPad Metal 與 PC Vulkan 路徑按面板像素取樣，以次像素混色減輕斜線與曲線的鋸齒。Apple CPU 在 Linux 端的遮罩緩衝區容量足夠時重建光帶遮罩，並保留 Linux 的視窗遮蔽。`native_orb_mask` 記錄遮罩重建耗時，`ipad_native_orb_blit` 的 `ribbon_frames` 記錄逐像素呈現的畫格數。

需要重繪整個桌面時，符合發行版指令與記憶體範圍檢查的光帶遮罩填色由 Apple CPU 整列寫入。`native_bulk_memory operation=glow_fill` 記錄處理次數與位元組數。可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_GLOW_FILL=1` 只關閉這段加速，對照相同解析度及動畫時間的更新節奏。

發行套件內的 `memcpy` 與 `memset` 通過指令特徵比對後，符合記憶體權限及區域範圍的大塊操作由 Apple CPU 執行。`desktop.log` 的 `native_bulk_memory` 記錄呼叫與位元組數。桌面等待觸控或鍵盤時會在輸入可用後喚醒，並遵守 Linux 的等待期限。Metal 完成讀取後，相容層可直接更新最新的畫格緩衝區，只複製有變更的 512 位元組區塊。若 GPU 仍在讀取，就改用空閒緩衝區，`ipad_frame_transfer` 同時記錄實際複製量和整幀複製基準。

符合發行版指令與記憶體範圍檢查的矩形填色，由 Apple CPU 批次寫入像素列。Linux 先完成裁切與反鋸齒資料更新。`native_bulk_memory operation=rectangle_fill` 記錄實際處理的填色範圍。可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` 執行相同的拖曳測試，只關閉矩形填色加速。

反鋸齒的單像素、四象限混色和狀態列填色通過發行版指令比對後，交給 Apple CPU 處理。Linux 負責裁切、圖層取色及邊緣索引的配置。`native_bulk_memory` 會記錄 `coverage_pixel`、`coverage_quadrants` 和 `status_fill` 的執行次數。使用 `TEST_RUNNER_AGENTICOS_INTERPRETED_DESKTOP_BLEND=1` 可關閉這三個路徑，用相同的拖曳測試比對。

字型繪製沿用 Linux 桌面的裁切和色序。通過指令與記憶體檢查的字型列，由 Apple CPU 的 NEON 指令一次混合八個像素。需要讀取底層圖層時，整列沿用桌面的取色流程。用 `TEST_RUNNER_AGENTICOS_INTERPRETED_GLYPH_ROW=1` 重跑拖曳測試，即可與原始路徑比較。`desktop.log` 的 `operation=glyph_row` 記錄實際處理的列數和涵蓋的位元組數。

清除已配置的反鋸齒邊緣資料時，Apple CPU 可批次處理通過記憶體權限與範圍檢查的區塊。可在 `desktop.log` 查看 `operation=edge_clear`，並用 `TEST_RUNNER_AGENTICOS_INTERPRETED_EDGE_CLEAR=1` 比對解譯路徑。

指令與記憶體配置通過比對時，未使用外部圖層的桌面可在 Apple CPU 上執行畫面變更比對。尺寸、格式或圖層改變時，由 Linux 管理畫格記憶體。`native_damage` 記錄原生比對次數和處理時間。`testDesktopWindowDragging` 在實機拖動桌面視窗並擷取畫面，可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_DAMAGE=1` 切換至解譯路徑做對照。拖曳樣本的畫格間隔包含 Linux 重繪、變更比對及觸控事件處理，可搭配 `present_ms` 和 `ipad_drawable_presented` 分辨每幀處理時間和實際上螢幕時間。 設定 `TEST_RUNNER_AGENTICOS_DRAG_REPETITIONS=10` 可在同一次實機測試連續來回拖曳十次。

`testConversationFramePacing` 會切到對話模式並擷取光帶畫面。關機後可從該環境的 `desktop.log` 讀取 `ipad_drawable_presented` 的實際上螢幕時間與 Metal 合成統計。`TEST_RUNNER_AGENTICOS_PACING_SECONDS=65` 可延長動畫量測至 65 秒。可用 `TEST_RUNNER_AGENTICOS_SOFTWARE_GRAPHICS=1` 重跑軟體合成基準。Linux 的既有圖形診斷仍用 `renderer=vulkan` 標示工作程序，實際後端由 `Apple Metal` 裝置名稱和 `ipad_metal_composition` 確認。

iPad 的 64 位元 TCI 解譯器以連續暫存器將參數傳給原生輔助函式，並保留呼叫後仍要使用的暫存器值。若連續載入常數後緊接著呼叫輔助函式或寫入記憶體，解譯器會合併處理這些指令。Linux 系統呼叫會一次讀取呼叫編號與六個參數，繪圖回呼也重複使用各自的暫存器緩衝區。開發時可用安裝了 Unicorn Python 綁定的 macOS Python 執行測試，將 `LIBUNICORN_PATH` 指向相同原始碼建置的 macOS ARM64 TCI 函式庫目錄。測試會比對 SIMD 查表、減法回呼、跨時間片的運算結果，以及記憶體例外後的續跑位置。[原生函式呼叫測試](Scripts/tci-call-smoke.py)

## Linux 圖形 API 與 Metal

ARM64 glibc 程式可透過標準 Linux Vulkan loader 載入 Mesa Venus。App 在同一程序解碼 Vulkan 指令，由 MoltenVK 送到 Metal。EGL 可建立離屏 pbuffer，桌面 OpenGL 由 Mesa Zink 轉為 Vulkan。客體與 GPU 的可見緩衝區透過共享記憶體交換。既有桌面合成器仍使用自己的 Metal 管線。

Venus 的 GPU 完成通知會透過原生管線喚醒 Linux 排程器。等待 GPU 的客體執行緒可以用 `poll` 休眠，期間其他客體執行緒可繼續執行。完成順序按各 GPU 佇列分開追蹤。`AGENTICOS_PROFILE_VENUS_FENCES=1` 會在 `desktop.log` 記錄提交數、完成數及等待回收的峰值。可用 `AGENTICOS_SYNC_VENUS_FENCES=1` 比對逐筆等待。編譯下方 Mesa 煙霧測試時加上 `-DAGENTICOS_VENUS_FENCE_SMOKE -rdynamic`，可在同一 Linux Vulkan 工作階段送出八筆 GPU 完成標記，驗證等任一筆、等全部以及逾時。[Mesa Venus](https://docs.mesa3d.org/drivers/venus.html)

準備腳本需要 CMake、Ninja、Zig、`pkg-config` 及可建立虛擬環境的 Python 3。已有執行層的開發環境可在 `apple-app` 執行 `sh Scripts/prepare-mesa-metal.sh macosx` 或 `sh Scripts/prepare-mesa-metal.sh iphoneos`。腳本核對鎖定的相依套件及 Mesa 原始碼雜湊，再交叉編譯並打包 Linux ARM64 Venus 驅動。Linux 環境首次使用新版時會把函式庫解開到該環境。

使用 ARM64 Linux glibc 工具鏈及 EGL、GL、Vulkan 開發套件編譯 `Guest/mesa-smoke.c`，連結 `-lEGL -lGL -lvulkan`。在 Mac 使用 `python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app /path/to/mesa-smoke` 測試。iPad 實機測試先將 ELF 複製到 App 容器的 `tmp/agenticos-mesa-smoke.elf`，再以 `TEST_RUNNER_AGENTICOS_MESA_SMOKE=1` 執行 `testDesktopWindowDragging`。檢查 `desktop.log` 的 GPU 名稱、讀回結果及 `mesa_smoke status=0`。

EGL pbuffer、OpenGL 與 Vulkan 的離屏繪圖均已驗證。ARM64 Vulkan 程式可用標準 `VK_KHR_display` 列舉 AgenticOS 面板，再透過 `VK_KHR_swapchain` 全螢幕呈現。Mesa 等待 Vulkan 佇列完成後，將 GPU 複製到 Venus 共享緩衝區的畫格交給既有 fbdev 呈現路徑。使用 ARM64 glibc 工具鏈編譯 [Vulkan 顯示測試](Guest/vulkan-display-smoke.c) 並連結 `-lvulkan`，可將四色畫格呈現到面板。X11、Wayland 與 musl 版 Mesa 的呈現仍待整合。Zink 在這組後端回報缺少邏輯運算、自訂邊框色及深度裁切控制，使用這些功能的程式可能有繪圖差異。

Vulkan 客體也可透過專案的 `AGENTICOS_FBIO_PRESENT` ioctl 顯示全螢幕畫面。程式先把 XRGB8888 像素寫入已映射的 Venus 緩衝區並等待 Vulkan 佇列完成，再提交指標、解析度與列距。iPad 的 Metal 快照直接讀取同一份共享記憶體並更新顯示緩衝區。macOS 會更新 AppKit 使用的 fbdev 檔案。呼叫返回後可重用來源緩衝區。介面宣告在 [agenticos-fb-present.h](Guest/agenticos-fb-present.h)，可用 [四色情境測試](Guest/vulkan-present-smoke.c) 驗證實體解析度、非緊密列距與非零偏移。iPad 的 `desktop.log` 會記錄 `ipad_venus_frames`，設定 `AGENTICOS_PROFILE_DESKTOP=1` 可查看實際呈現的序號。[Metal 共享緩衝區](https://developer.apple.com/documentation/metal/mtldevice/makebuffer%28bytesnocopy%3Alength%3Aoptions%3Adeallocator%3A%29)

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
