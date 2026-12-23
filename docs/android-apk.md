# Android APK 執行器（實驗功能）

目前桌面採用 Waydroid 執行 APK 和 XAPK。Apple Silicon 的安裝、啟動、圖示、視窗旋轉和實測範圍見 [Mac 測試版](waydroid-mac.md)。正式版 ISO 尚未包含這套執行環境。套件預覽只讀取中繼資料和圖示。

## 舊版執行方式與實驗記錄

以下資料保留供比對。舊版採用[直接執行](android-direct.md)，需在編譯時指定 `--features android-reference`，並自行準備對應的舊版助手。下列舊版指令、後端選項及測試結果適用於該架構。

```sh
agenticos --android --status
agenticos --android --check "/home/agenticos/Downloads/Example.apk"
agenticos --android "/home/agenticos/Downloads/Example.apk"
```

`--status` 顯示目前的執行器。加上 `--json` 可查主機架構、ARM32 偵測和原生助手。`--check` 讀取 Android 二進位清單、分割套件、DEX 數及原生庫架構。檢查不驗證簽章、來源或功能相容性。只開啟信任的檔案，程式使用目前桌面帳號的權限，未提供 Android 系統的應用程式隔離機制。

使用原版 Google 地圖時，請參考[桌面啟動指令](android-direct.md#在桌面啟動原版-google-地圖)。將經過驗簽的 Play 服務以 `--with-code-apk` 載入，Play 商店只供查詢。單獨開啟 APK 不會自動執行其他套件。已測試離線首頁和搜尋欄輸入，目前尚無地圖圖磚或導航。

### 啟動畫面與結束提示

Android 視窗若停在第一個完整畫格滿 12 秒，桌面會檢查一次該畫格。全黑時顯示提示，可按 × 隱藏。新畫格送達會自動移除提示。提示屬於桌面，沒有寫入 APK 的像素緩衝區。應用程式結束時，視窗顯示這次接收的畫格數及經過秒數。測試時可在已知會停在黑色首幀的環境設定 `AOS_ANDROID_OBSERVE=55 AOS_ANDROID_NOTICE=1`，檢查提示出現、點擊隱藏後通道仍開啟。

### 查詢桌面畫面

`agenticos --android --status --json` 及 MCP 的 `android_status` 共用 `session` 摘要。只查詢目前桌面帳號的 Android 視窗，不啟動 APK，不包含路徑或像素。收到 `android_open` 的 `accepted` 後可查詢，避免重複啟動。

| state | 意義 |
| --- | --- |
| unavailable | 桌面離線、鎖定、舊版未支援或無法確認 |
| idle | 這次桌面工作階段尚未啟動 APK |
| starting | 正在等候完整畫格，包含調整尺寸後重新取樣 |
| streaming | 已收到完整畫格 |
| closed / exited | 桌面關閉視窗、執行器結束或傳輸通道結束 |
| failed / incompatible / crashed | 啟動失敗、相容性錯誤或執行器回報異常 |

桌面、CLI 與 MCP 共用 `end_reason`。視窗還在運作、舊版桌面沒有提供原因或無法判定時為 `null`。桌面不可用時僅有 `state`。新工作階段會清除上一次的原因。

| end_reason | 判讀方式 |
| --- | --- |
| window_closed | 桌面關閉作用中的 Android 視窗 |
| channel_closed | 顯示通道中斷，沒有收到程序結束通知 |
| process_exit | 子程序以成功狀態結束，沒有觀察到 ART 退出訊息 |
| system_exit | 偵測到 ART 的 System.exit 訊息，之後確認子程序已結束 |
| runtime_abort | 執行器回報致命錯誤或子程序異常結束 |
| incompatible | 終止前有類別、方法、欄位或動態連結錯誤 |

`system_exit` 僅供診斷，無法據此判斷退出動機或是否完成啟動。兩個顯示後端只傳送事件代碼，CLI 與 MCP 不回傳應用程式日誌。觀察模式可設 `AOS_ANDROID_EXPECT_END=system_exit` 驗證預期的提前退出。未指定時，提前退出仍會使啟動測試失敗。

`frames` 記錄這次啟動已接收的完整畫格數，`elapsed_ms` 包含初始化時間，通道結束後停止計時。`width` 和 `height` 是目前的畫面尺寸。`black_frame` 只在有完整畫格時為布林值，所有 RGB 像素皆為零時為 true。黑色過場也可能符合條件，不能單靠此欄位判定程式卡住。非黑畫面也可能只是錯誤訊息。桌面無法查詢時只回傳 state。

## 選裝 ART 執行器

同一桌面帳號的檔案總管、CLI 與 MCP 共用 `~/.config/agenticos/android-engine`。預設 `auto` 等同 `direct`。只有明確選定外部執行器才會使用它。既有的明確設定會保留，失敗時不切換引擎。若要固定使用內建路徑，請選 `direct`。

```sh
agenticos --android --status --json
agenticos --android --set-engine direct
# 下列為外部執行器的選裝設定
agenticos --android --set-engine adapter
agenticos --android --set-engine atl
agenticos --android --set-engine shiraz
agenticos --android --set-engine a4l
agenticos --android --set-engine auto
```

上方設定指令為各自獨立的範例。狀態中的 `preference` 是使用者偏好，`optional_engines` 下的 `entry_present`、`components_present` 和 `missing` 分別顯示入口檔、主要建置產物與缺件。檔案存在不代表 ART、共享庫或顯示環境可用。

- [Shiraz](https://github.com/spectre-oss/shiraz) 優先選用下方的共用基底。未安裝完整基底時使用 `/opt/shiraz` 的上游原始碼與已建置的 ART、Framework 和主機函式庫。由 Python 3 啟動 `python3 -m shiraz run`，保留上游預設的隔離設定。可先用 `agenticos --android --shiraz-inspect /path/to/example.apk` 呼叫上游分析器，無須先建置 ART。分析指令仍需要 Python 版原始碼。
- [a4l](https://github.com/android-4-linux/a4l) 優先使用預先打包的執行目錄。未安裝時，開發環境可呼叫 `/opt/a4l/tools/run-apk.sh`，需要已建置的 `/opt/a4l/build/src/shell/a4l` 和 `/opt/aosp` 內的主機 ART、D8、JDK 及 Android Framework 編譯產物。上游啟動腳本需要可寫的個別帳號建置目錄，請勿把共用程式碼目錄設為所有人可寫。外部 Wayland 工作階段要求 GPU 模式，私有顯示傳入空字串要求共享記憶體模式。上游會把非空的 `0` 也視為啟用 GPU。尚未驗證 GPU 路徑。
- 兩個上游執行環境都不隨系統映像提供。測試時只掛載上游原始碼，Shiraz 可讀取 AdaptiveIconDemo 的套件資訊，a4l 在缺少主機 ART 時以 77 結束。a4l 尚未跑出應用程式畫面。`tests/android_engines_smoke.sh` 在唯讀原始碼與無網路環境核對這組缺件情境。

### a4l 選裝執行目錄

建置機需要已編譯的 AOSP 與 a4l。依上游工具產生 layout 3，可省去目標機的完整 AOSP 建置樹。指定全新的輸出目錄，保留原有授權檔。以下指令在 a4l 專案內執行，`ACL_AOSP_ROOT` 指向建置好的 AOSP，`OUT` 使用絕對路徑，`ARCH` 為 `aarch64` 或 `x86_64`。

```sh
export ACL_AOSP_ROOT
runtime="$OUT/usr/local/lib/a4l-runtime"
tools/stage-runtime.sh --arch "$ARCH" --out "$runtime" --prefix /usr/local/lib/a4l-runtime
tools/stage-runtime.sh --check "$runtime"
tools/stage-a4l-libs.sh "$BUILD_DIR" "$OUT/usr/local/bin"
du -sh "$OUT/usr/local"
```

跨架構編譯可依上游要求提供 `--sysroot` 給最後的函式庫打包指令。WebView 與預編譯開機映像分別透過 `--webview`、`--boot-image` 加入。目標機須具備相容的系統函式庫。安裝時保持上述目錄結構。偵測到 `/usr/local/bin/a4l` 或執行目錄後，若版本、架構或主要檔案不符，選擇引擎會列出缺件並保留原設定。CLI 和 MCP 的 `optional_engines.a4l` 回報模式及 GLES JNI、Bionic、WebView 的檔案狀態。

外部 Wayland 使用獨立連線查詢合成器的 `wl_compositor`、`xdg_wm_base` 及支援 `create_immed` 的 DMA-BUF v2 以上。選定 a4l 後，`--android --status --json` 與 MCP `android_status` 的 `a4l_external_display` 顯示這些協定，不能據此判斷 Vulkan 驅動、格式或實際加速是否成功。若由父程序直接傳入 `WAYLAND_SOCKET`，保留該連線交由上游判斷。私有桌面的共享記憶體路徑僅供相容的示例使用，上游的 Android Bitmap 需要 DMA-BUF，可能無法顯示。

`tests/android_a4l_plan.cpp` 連結上游 `src/runtime/runtime_dir.cpp`，由 `tests/android_a4l_smoke.sh` 在隔離的測試目錄中驗證路徑、缺件及協定。檔案樣本只用於驗證啟動流程，無法執行 Android 應用。

### Shiraz 共用基底

使用 [0.372.1 發行檔](https://github.com/spectre-oss/shiraz/releases/tag/v0.372.1) 與相符的原始碼。先核對 AppImage 的 SHA-256，ARM64 的 Browser Base 為 `9310e4019ba0d60993ca6cf68010e9399ebbcaf01cc0ff15f03d70022759aaf8`。在隔離的 Linux 建置環境以一般帳號執行以下命令，將解出的 `squashfs-root/usr` 安裝為唯讀的 `/usr/local/lib/shiraz-runtime/usr`，將工具安裝至 `/usr/local/libexec/agenticos-shiraz`。兩者需符合主機架構。

```sh
python3 linux/android/build-shiraz.py "$SHIRAZ_SRC" arm64 agenticos-shiraz
./Shiraz-Browser-Base-0.372.1-aarch64.AppImage --appimage-extract
```

建置工具核對上游 Go 檔案雜湊，從 GPL-3.0-only 來源建立獨立的選裝執行檔。x86_64 使用 `amd64` 建置參數和對應的 x86_64 基底。執行時保留上游 Landlock 預設值，先驗證及解開個別 APK 資料，再以符號連結共用程式庫與 ART。因上游以實體執行檔定位應用程式目錄，每個工作目錄另複製一份 `shiraz-app`。ARM64 實測解開約 376 MiB，工具約 3.6 MiB，另計 APK、應用資料及快取。

ARM64 離線測試以 `tests/android_shiraz_smoke.sh` 經 MCP 開啟 AdaptiveIconDemo，核對 Shiraz 日誌、960 × 540 私有 Wayland 畫面、送出點擊與按鍵、關閉及暫存清理。此範例在 Shiraz 顯示藍圓，ATL 另有紅色底圖。x86_64 僅驗證編譯。Netflix 測試檔的 minSdk 為 28，超過此版封裝器接受的 27，選擇此引擎時會在送往桌面前回報。沒有修改 APK 或降低其最低版本要求。

## 選用 apklayer

Linux 已安裝 [apklayer](https://github.com/erfanoabdi/apklayer) 並依[上游說明](https://github.com/erfanoabdi/apklayer/blob/main/docs/INSTALL.md) 完成執行環境設定後，可從 Wayland 工作階段明確選用這個後端。

```sh
apklayer setup --check
apklayer gpus
agenticos --android --apklayer "/home/agenticos/Downloads/Example.apk"
```

這會呼叫上游的 `apklayer run`，可能將 APK 安裝到該帳號的執行環境。未提供 Wayland 時停止，不自動換引擎重試。檔案總管和 MCP 的 `android_open` 仍使用原有桌面通道。讀到 `apklayer_path` 或 `wayland_environment` 只能確認命令位置或環境變數，無法確認顯示裝置、執行環境與程式相容性。

## 顯示與輸入

- 在 Linux 安裝 wayland-server、wayland-scanner、wayland-protocols、xkbcommon 的開發套件與 pkg-config，執行 `linux/android/build.sh ./agenticos-android-display`。選裝至 `/usr/local/libexec/agenticos-android-display` 後，桌面優先使用這個私有 Wayland 程序。執行時需要 xkeyboard-config 資料。同一 APK 最多保留 8 個頂層視窗。新視窗收到第一幀後才切換顯示與鍵鼠焦點，關閉後恢復上一個視窗。每個視窗支援 960 × 540 以內的共享記憶體畫面與鍵鼠，不提供子視窗、拖放或剪貼簿同步。目前使用軟體繪圖，沒有 DMA-BUF 匯入。
- ARM64 實測停用 Xvnc，透過 MCP 啟動 ATL 的 AdaptiveIconDemo，已核對紅底藍圓、內容區、鍵鼠事件及關窗回收。橋接程式為 67,680 位元組，Alpine 的 Wayland 客戶端、伺服端、游標與 EGL 介面合計 349,448 位元組。尚需 libffi、libxkbcommon 與鍵盤資料等，既有相依套件可以共用。此數字不含 GTK 與 ART。
- 沒有選裝私有 Wayland 時，ATL 使用 `/usr/bin/Xvnc` 建立獨立的 960 × 540 顯示區，按視窗大小等比例縮放，轉送滑鼠、捲輪與鍵盤事件。一次開啟一個 Android 視窗。
- Xvnc 工作程序使用私有目錄、獨立的 X 授權檔及 Unix socket，停用 X11 和 RFB 的 TCP 監聽以及剪貼簿同步。關閉 Android 視窗會結束執行器與顯示程序。
- 自訂的 `/usr/local/libexec/agenticos-android` 由 `--set-engine adapter` 明確選用。
- ATL、Shiraz 等外部方案需另裝各自的執行器與顯示介面。使用 ART 的外部方案首次啟動可能要建立快取。內建直接執行不使用這些元件。

## 驗證

內建執行器的測試見[直接執行驗證](android-direct.md#驗證)。以下為選裝 ATL 的獨立測試。

在隔離的 Linux 測試環境中，以一般帳號執行 `tests/android_apk_smoke.sh`，依序傳入 agenticos 和上游 AdaptiveIconDemo APK 的路徑，驗證檢查模式、錯誤檔案及外部顯示介面。

原生桌面測試使用 `tests/window_switcher_smoke.c`，將 `AOS_ANDROID_UI_SMOKE` 設為範例 APK 絕對路徑，並將桌面字型目錄作為第一個參數。測試從 CLI 經桌面通道啟動應用程式，核對範例的紅底藍圓、跨視窗焦點、輸入事件傳送與關窗回收。設定 `AOS_ANDROID_CAPTURE` 可保存 PPM 畫面。

## 本機 MCP 與 Agent

`--check 檔案.apk --json` 和 `android_apk_info` 共用結果。`manifest` 可包含套件名稱、版本名稱、版本代碼、最低與目標 SDK。超過 4 MiB 或無法解析時回傳 null，未提供或需查資源表的欄位會省略。這些值由 APK 自行宣告。`libraries_by_abi` 列出各架構的原生函式庫檔案數。 `selected_native_abi` 為主機可選的單一 ABI，沒有可用原生庫時為 null。`split_apks` 列出 XAPK 的分割套件。

Linux 版的內建 Agent、`--local-tool` 和 `--mcp` 共用下列工具。檢查與啟動均以一般桌面帳號執行。

| 工具 | 參數 | 回傳內容 |
| --- | --- | --- |
| `android_status` | 無 | 桌面執行器與 apklayer 路徑、主機 ABI、Wayland 環境變數與 Xvnc 安裝狀態 |
| `android_apk_info` | `path` 絕對路徑 | 套件資訊、DEX 數量、各 ABI 函式庫數與環境偵測，不執行 APK |
| `android_open` | `path` 絕對路徑 | 送交已解鎖的 Android 桌面視窗。受理時 `accepted` 為 true，`ready` 為 null，仍須核對應用程式是否完成啟動 |

若只需要盤點環境和檔案，啟動唯讀 MCP 服務時可限制工具。

```sh
agenticos --mcp --allow android_status,android_apk_info
printf '%s\n' '{"path":"/home/agenticos/Downloads/Example.apk"}' | agenticos --local-tool android_apk_info
```

`native_abi_matches` 檢查主機對應目錄存在且其 ELF 位元數、位元序與機器類型全部相符。`elf_issues_by_abi` 彙整各目錄的異常數，`elf_issue_examples` 最多列出八個例子。沒有原生函式庫時為 null。即使相符，仍可能缺少 Android API。CLI 檢查不驗證憑證，`signature_verified` 為 false 代表未驗證。

`tests/android_mcp_smoke.sh` 使用隔離環境中的 `/sample.apk` 驗證唯讀清單、損毀檔案與桌面離線處理。原生視窗測試可另以 `AOS_ANDROID_MCP_SMOKE` 指定此腳本，改由 MCP 啟動。測試其他已知來源的 APK 可設定 `AOS_ANDROID_OBSERVE=1`，停用範例圖案斷言與自動輸入，預設觀察 30 秒。設定為 2 至 180 的整數可指定觀察秒數，包含冷啟動時間。應比對截圖及執行狀態，單靠顯示通道開啟不能確認啟動成功。

### ARM64 實測紀錄

2026 年 12 月 15 日使用 Alpine 的 ATL 0_git20261019-r1 與 TigerVNC 1.16.2，在隔離且不連網的容器測試。

- AdaptiveIconDemo 由 MCP 啟動，已核對紅底藍圓與完整畫面、焦點切換及關窗回收。
- Netflix 9.0.0 build 4 62189（com.netflix.mediaclient）有 8 個 DEX、64 個原生函式庫，包含 ARM64。ZIP 完整性與獨立的 apksigner v3 驗證通過。未加入相容層時在 NetflixApplication.onCreate 發生 NoSuchMethodError，當前 ATL 的 DisplayManager 缺少 getDisplays(String)。尚未進入登入畫面，未測試播放。
- 桌面會在偵測到 ART 致命中止並有連結錯誤時顯示相容性提示。一般執行期警告不會觸發中止。此提示無法補足執行器缺少的 API。

## ATL 單顯示器相容層

`scripts/android/build-display.sh` 產生獨立的測試用 `api-impl.jar`，不修改 APK。腳本先核對基底 DEX 的 SHA-256，僅接受這次驗證的 Alpine ATL 0_git20261019-r1 版本。輸出路徑必須尚不存在。

1. 使用 JDK 17、Android SDK 35、Build Tools 36.0.0、Python 3、unzip、dexlib2 2.5.2 及 Guava。把 JDK 的 bin 加入 PATH，設定 JAVA_HOME、ANDROID_HOME 和含 dexlib2、Guava 及其依賴的 DEXLIB_CP。
2. 執行 `tests/android_display_smoke.sh` 核對顯示器、路由、音量事件與測試環境屬性。
3. 執行 `scripts/android/build-display.sh /path/to/api-impl.jar /path/to/output.jar`。只在隔離的測試環境把輸出檔唯讀掛載至 `/usr/lib/java/dex/android_translation_layer/api-impl.jar`，以全新的 ART 快取啟動。

依 [DisplayManager](https://developer.android.com/reference/android/hardware/display/DisplayManager#getDisplays(java.lang.String)) 的分類規則，未指定分類時回傳主顯示器，沒有外接簡報螢幕時回傳空陣列。[MediaRouter](https://developer.android.com/reference/android/media/MediaRouter) 提供單一本機輸出、應用程式自訂路由、選取與移除事件及應用程式的音量回呼。此實作不提供外部投影、無線裝置探索或主機音量控制。[ActivityManager](https://developer.android.com/reference/android/app/ActivityManager#isRunningInTestHarness()) 的測試環境查詢讀取 ATL 系統屬性。建置目錄中的編譯用宣告不會取代 ATL 的 SystemProperties。

音訊相容層只在 APK 行程內調整 AudioTrack 的 PCM16 資料。每種串流分開記錄靜音與音量，解除靜音會恢復該串流的設定值。等增益時直接交給原生後端，縮放時使用執行緒專用暫存區，避免修改呼叫端的原始陣列。執行 `sh tests/android_audio_smoke.sh` 可用記憶體接收器測試單聲道、立體聲與六聲道，不需要音訊硬體。其他音訊後端及實機播放尚未驗證。

### 選用的 ART 時區索引

ATL 使用 Android 格式的時區索引。在有完整 TZif 資料和 Python 3.9 以上版本的建置機執行下列指令。輸出路徑必須尚不存在。

```sh
python3 scripts/android/build-tzdata.py build/tzdata --source /usr/share/zoneinfo
python3 tests/android_tzdata_smoke.py build/tzdata
```

Alpine 測試映像把產物唯讀安裝到 `/usr/share/zoneinfo/tzdata`。若原版 ATL 安裝於 `/usr/bin/android-translation-layer`，可把 `scripts/android/atl-with-tzdata.sh` 安裝至 `/usr/local/bin/android-translation-layer`，先確認沒有既有自訂啟動器。腳本沿用 ANDROID_DATA，預設在帳號快取目錄下的 art/misc/zoneinfo/current 建立時區連結，不覆寫既有時區檔。保留原本的 ANDROID_ROOT，避免影響 dex2oat 與開機映像查詢。

以 2026f 來源建置的索引包含 598 個時區名稱，共 455,806 位元組。離線驗證包含索引順序、資料邊界、台北與紐約的冬夏時間及 UTC。時區檔未納入預設映像。搭配測試版 Bionic 的 ARM64 連網測試已執行 dex2oat，沒有時區缺檔警告。Netflix 進入 onResume 後僅收到一個畫格，約 37.5 秒時以 System.exit(0) 結束。無法據此判斷退出原因。

### 選用的 ART Lambda 測試庫

同一建置環境可執行 `sh scripts/android/build-lambda.sh /path/to/core-oj-hostdex.jar /path/to/output.jar`，輸入需符合腳本指定的 SHA-256。輸出僅在測試容器唯讀掛載至 `/usr/lib/java/dex/art/core-oj-hostdex.jar`。這版 ART 的標準 metafactory 回傳空值。測試實作使用動態代理與 MethodHandle，並針對該核心既有的零橋接比較器呼叫提供具型別的入口。未實作 Lambda 序列化、其他橋接或介面預設方法委派。執行 `sh tests/android_lambda_smoke.sh` 以獨立命名空間核對日期查詢、比較器與捕獲參數。

### 相容性測試進度

單顯示器相容層也補入 Settings.System 的字串查詢，沿用 ATL 字型比例及整數設定。NetworkRequest.Builder 支援新增、移除與清空篩選條件，建置後的請求保留獨立快照。ConnectivityManager 依目前網路識別碼查詢 NetworkInfo，DetailedState 從既有狀態轉換，不會把離線狀態改為已連線。

相容層補入帶 Handler 的網路回呼、廣播接收旗標、儲存區查詢與排程工作資訊。原始 Netflix 9.0.0 build 4 62189 在 ARM64 測試環境已進入 Activity.onResume。停用網路時，原生桌面可顯示 Netflix 的離線提示 13018。啟用容器網路後觀察 65 秒仍為黑畫面，原生函式庫 libef5f.so 找不到 __system_property_find_nth。

在 Alpine 的 bionic_translation 0_git20260927（6253dec7f24a57a94039a088cb436d880e92e3be）原始碼上，可執行 `sh scripts/android/build-bionic.sh 原始碼目錄 輸出目錄/libc_bio.so.0`。建置使用暫存副本，需安裝 Alpine APKBUILD 所列編譯依賴。在已安裝同版執行期函式庫與編譯器的 ARM64 Alpine 測試容器可加上環境變數 `AOS_BIONIC_MUSL=1`，只編譯 libc_bio。產物僅供隔離測試，屬性列舉沿用上游已支援的 ro.build.version.sdk。以 `cc tests/android_properties_smoke.c -o /tmp/property-smoke && /tmp/property-smoke` 檢查列舉、讀取與回呼。

將精簡建置的 libc_bio.so.0 以唯讀方式掛載至測試容器的 /usr/lib 後，連網與離線兩次均未再出現先前的連結錯誤，但都在觀察結束前出現 `System.exit called, status: 0` 並關閉。兩次皆有 DateTimeFormatter 初始化警告，離線另有 AudioManager.setStreamMute 缺失。退出原因尚未確認。未進入登入畫面，未驗證播放，未取代預設執行環境。

後續以同一份 APK 分階段測試。只加入音訊修正後，離線紀錄已無 setStreamMute 的 NoSuchMethodError。再加上 ART Lambda 測試庫後，離線與連網均已進入 onResume，紀錄不再出現 DateTimeFormatter 初始化或 setStreamMute 錯誤。搭配測試版 Bionic 仍出現 System.exit(0)，未進入登入頁。換回原版 Bionic 並保留音訊與日期修正後，連網觀察 65 秒仍是黑畫面，libef5f.so 連結失敗。這些紀錄無法判定退出原因。

此 APK 的 arm64-v8a、armeabi-v7a、x86、x86_64 各含相同檔名的 16 個原生庫。ELF 標頭顯示 x86_64 目錄有 7 個實為 32 位元 x86，Shiraz 因而拒絕解析。arm64-v8a 目錄的 16 個均符合。實測環境已搭配 bionic_translation 0_git20260927-r0。跨指令集的 [libndk_translation](https://github.com/ilhan-athn7/android_proprietary_native_bridge) 可用於主機與原生庫架構不同的情境。目前另提供前述 apklayer CLI 入口。

啟用 `AOS_ANDROID_DIAG=/mcp` 的 ARM64 隔離測試會將桌面摘要與 MCP 的 android_status 比對。AdaptiveIconDemo 收到一幀非黑畫面，點擊、按鍵與關閉測試通過。Netflix 使用原版 Bionic 連網時，約 64 秒只收到一幀 960 × 540 全黑畫面。桌面截圖中實際顯示的 796 × 448 區域也全黑。測試版 Bionic 離線時，約 28.6 秒收到兩幀後通道結束，MCP 回報 exited。兩組環境的網路條件不同，不據此推論退出原因。

### Netflix 啟動後退出的診斷

測試 APK 的 SHA-256 為 `71802cd3479f9f0ea0e5640051a2de7056c69d3a73b299a88c70e31170e0ce7c`。ARM64 隔離容器使用測試版 Bionic、音訊、Lambda 與時區相容層。僅在測試用 ART 的 `Runtime.exit` 入口加印呼叫堆疊，保留退出行為，APK 唯讀掛載。下列三次皆進入 `onResume`。

| 環境 | 經過時間 | 桌面接收畫格 | 退出呼叫來源 |
| --- | ---: | ---: | --- |
| 離線 | 36.631 秒 | 2 | Handler 回呼 |
| 連網 | 42.015 秒 | 1 | NetflixApp.s 背景排程 |
| 離線且 ATL 自行啟動工作階段 D-Bus | 35.030 秒 | 2 | Handler 回呼 |

三次均由應用程式呼叫 `android.os.Process.killProcess`，ATL 將終止自身的要求轉為 `System.exit(0)`。連網測試也在標準輸出確認目標為自身。ATL 獨立啟動工作階段匯流排後，離線紀錄已無 GLib 的 D-Bus 連線錯誤，退出仍發生。觸發原因未定，未見登入畫面，未驗證播放。後續判斷啟動成功需核對實際畫面，退出碼 0 和收到首幀都不足以證明成功。

### 重現方式

- `python3 tests/android_manifest_smoke.py 暫存目錄` 產生四份無程式碼的測試檔。依序對 utf8、utf16、invalid、zero 的 APK 執行 `--android --check 路徑 --json`，四行輸出交給 `python3 tests/android_manifest_smoke.py --verify`。
- 在無網路的暫存 Linux 容器中安裝 apklayer 和 Weston，使用一般帳號與空白家目錄，執行 `sh tests/android_apklayer_smoke.sh /opt/agenticos/agenticos /samples/netflix.apk com.netflix.mediaclient /bundle.tar.zst`。最後一個參數為已核對雜湊的官方執行環境封裝。若成功取得截圖，仍需檢視畫面。

### apklayer 隔離測試紀錄

2026 年 12 月 15 日，使用 Ubuntu 24.04 ARM64、Weston 無螢幕後端、apklayer 0.5.19 與官方執行環境 0.5.17，以一般帳號、停用網路測試。Binder、Java 25 和執行環境初始化成功。以下兩個問題須分開處理。

- 容器沒有 `/dev/dri`，`apklayer gpus` 無裝置，Android 系統服務未就緒。需在有可用顯示節點的環境再確認。
- CLI 已送達 `apklayer run`。原始 Netflix APK 的 53,211 個 DEX 類別中，53,209 個通過轉換驗證。`org/intellij/markdown/parser/markerblocks/MarkerBlock` 與其內部列舉 `ClosingAction` 同時出現修飾旗標衝突，安裝中止。直接讀取 `classes5.dex` 確認外層類別定義為 `0x0601`、列舉定義為 `0x4401`，而列舉的 `dalvik.annotation.InnerClass.accessFlags` 為 `0x4419`，與驗證錯誤的十進位 17433 相符。應在轉換器產生內部類別資訊時核對類別定義與註解，保留結構驗證。未修改 APK，未進入登入或播放。

### 共用轉換器修正與驗證

[apklayer v0.5.19 的 DexConverter](https://github.com/erfanoabdi/apklayer/blob/v0.5.19/runtime/dex2jvm/io/github/kksimp/dex2jvm/DexConverter.java) 會在外層與內部類別各寫一份 InnerClasses。專案補丁讓兩處共用同一個規則。只有註解同時設定 final 和 abstract 時，才從 DEX 類別定義取回這兩個位元。其餘旗標保持原值，定義本身的衝突仍由原版驗證器拒絕。

使用 JDK 25 或更新版本、patch 與上游 v0.5.19 原始碼。以下指令使用 [v0.5.19 發行版](https://github.com/erfanoabdi/apklayer/releases/tag/v0.5.19) Ubuntu 24.04 ARM64 套件中的轉換器。腳本核對原始碼和 JAR 的 SHA-256，拒絕不相符的版本與已存在的輸出檔。

```sh
scripts/android/build-dex2jvm.sh ./apklayer-0.5.19 \
  /usr/lib/apklayer/runtime/dex2jvm/dex2jvm.jar ./agenticos-dex2jvm.jar
tests/android_dex2jvm_smoke.sh ./agenticos-dex2jvm.jar
tests/android_apklayer_verify.sh ./agenticos-dex2jvm.jar /samples/example.apk /bundle.tar.zst
```

最後一項在無網路的拋棄式容器以一般帳號執行，使用已安裝的 apklayer 與已核對來源的官方執行環境。它只執行轉換、DenyInstrument 和 VerifyInstall，不需要啟動圖形服務。整合測試則把輸出檔唯讀掛載至容器的 `/usr/lib/apklayer/runtime/dex2jvm/dex2jvm.jar`，再執行前述視窗測試。CLI 不會自行替換已安裝的轉換器。

本次測試中，262,144 組旗標比對通過，AdaptiveIconDemo 通過 7 個類別的驗證。使用相同的 Netflix APK，原版驗證器確認 53,211 個類別全數通過，沒有重複定義，另有 331 個 Java 資源及 8 個服務提供者。後續 Android 系統服務仍未就緒，未完成安裝、登入或播放。僅在隔離容器測試，未發佈或更新站台。

### ARM64 虛擬顯示與容量

在 Apple Silicon 測試主機上，使用 QEMU HVF、專案 ARM64 核心、VKMS 虛擬顯示、Weston 與 Mesa 軟體繪圖。虛擬機不配置網卡，寫入發生在一次性快照。這項測試不能代表實機 GPU 加速或線上播放。僅使用可信的原始檔與測試映像。

在只有已驗證的 Ubuntu 24.04 ARM64 apklayer 0.5.19 套件的暫存目錄建立 Docker 映像。下方的變數為絕對路徑，`BOOT` 須含匹配的 `vmlinuz-lts`、`initramfs-lts` 和 `modloop-lts`，核心須提供 VKMS。建置暫時需要 9 GiB 原始磁碟及壓縮檔空間。輸出磁碟包含提供的 APK，只留在本機測試目錄，不納入發行。

```sh
docker build --platform linux/arm64 -f tests/android-vm/Dockerfile -t agenticos-apklayer-test:arm64 "$DEB_DIR"
tests/android-vm/build.sh agenticos-apklayer-test:arm64 "$CLI" "$CONVERTER" "$BUNDLE" "$APK" "$WORK/test.qcow2"
tests/android-vm/run.sh "$BOOT" "$WORK/test.qcow2" "$PACKAGE" "$WORK/result"
```

啟動腳本使用新的結果目錄，保留序列埠日誌與延後擷取的 PNG。成功碼代表視窗仍可擷取，畫面仍需目視核對。若中途關閉，請查閱 `console.log`。以 `python3 tests/android-vm/report.py "$WORK/result"` 可重新讀取容量增量。測試磁碟在啟動前已包含原始 APK 和安裝封裝，初始化和安裝增量不重複計入這兩份原始檔。

兩次獨立測試均完成 10 個系統應用的安裝。ARM64 首次初始化增加約 2.22 GB，另有 Ubuntu 測試映像新增的 906 MB 相依套件與主程式，合計約 3.12 GB。Netflix 目錄增加 240,812 KiB，約 247 MB。完整執行環境未納入 ISO。AdaptiveIconDemo 取得三張延後取樣，畫面為白底藍色圓角方塊，與 ATL 的紅底藍圓不同。Netflix 完成安裝並建立視窗，之後在 attachBaseContext 階段中斷，未進入登入與播放。
