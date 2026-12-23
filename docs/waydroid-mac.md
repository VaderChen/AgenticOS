# 在 Apple Silicon 的 AgenticOS 桌面開啟 APK

## 使用方式

執行 `apple-app/Waydroid.command` 或 `apple-app/run.command --waydroid`。測試版保留獨立的 App、環境與資料，首次開啟需建立 AgenticOS 環境。預設允許 Android 連網，若要離線啟動可執行 `AGENTICOS_WAYDROID_NETWORK=0 apple-app/Waydroid.command`。單獨點開測試版的 .app 會缺少執行環境設定。

只有一個可用環境時，測試版會直接進入桌面。`apple-app/Waydroid.command --chooser` 可回到環境選單。雙擊桌面「Google Play」即可進入商店。商店啟動及關閉時同步可啟動的應用，期間優先監聽套件事件，系統不支援時改查變更序號。若更新尚未顯示，關閉商店視窗即可再次同步。

每個 `.android` 捷徑只含版本標記、套件識別和可選的 96 × 96 RGBA 圖示。捷徑不保存 APK、帳號或權杖。雙擊後由 Android 解析 MAIN／LAUNCHER，直接啟動已安裝程式。同一環境一次顯示一個 Android 視窗，從桌面開啟其他捷徑會共用現有的 QEMU 和虛擬顯示器。關閉視窗會同步資料並結束 QEMU。移走捷徑不會解除安裝，商店下次同步時可能重建。應用被解除安裝後不會主動刪除桌面上的舊捷徑。

在 AgenticOS 中下載 APK 或 XAPK 後，從檔案管理員開啟。也可以從 Mac 將套件複製到測試環境的桌面。測試環境位於 `build/waydroid-apps/user/Library/Application Support/AgenticOS/Environments/`，各環境目錄下的 `linux-root/home/agenticos/Desktop/` 對應該環境的桌面。建置程序不會把測試用 APK 打包進 Mac App。

- 桌面、檔案圖示與清單共用預覽。背景程序讀取 AndroidManifest.xml 的應用圖示資源，按密度選取 PNG、WebP 或 JPEG，XAPK 優先讀取 manifest.json 所列圖片。缺檔時改從主分包載入，未壓縮的分包直接尋址，需解壓縮的分包限制在 32 MiB 以內。預覽期間不執行 APK，也不啟動 QEMU。只有 XML 或缺少預覽時保留檔案圖示。
- 安裝成功後由 Android 套件管理員載入啟動活動的圖示，包含自適應圖層和分包。圖示會更新到視窗標題列、工作切換器和同一路徑的桌面預覽。檔案管理員保留完整檔名。預覽圖示由套件提供，無法證明來源可信。
- 標題列圖釘左邊的按鈕在 540 × 960 和 960 × 540 之間切換。Android 在原有虛擬顯示器上改變大小，外框跟著內容比例調整。應用可以自行鎖定方向或重建畫面。
- 使用滑鼠、滾輪與鍵盤操作，Esc 相當於 Android 返回。應用語系取自桌面。保留 Android 輸入服務，繁體中文組字和選字尚待驗證。
- 遠端鍵盤有時會把不同字元包在同一個 Mac 虛擬鍵碼中。一般文字與鍵碼不符時，Mac App 依事件中的文字及桌面鍵盤配置補送按下、放開和必要的 Shift。支援可列印 ASCII 和基本編輯鍵，保留實體快捷鍵。這條路徑不使用剪貼簿，不支援直接輸入中文。若一次傳來的字串含不支援的字元，會略過整串以免截斷。

## Google 帳號

執行 `apple-app/Google-Account.command` 會沿用測試版的持久環境。只有一個可用環境時會自動開啟帳號元件。首次使用時在 Android 帳號選擇器選「新增帳戶」並按「確定」，於 Google 的視窗完成登入。已連結的帳號會直接回到金庫。此開發映像尚未確認通過 Play 安全防護認證，建議使用測試帳號。

登入與授權是兩個步驟。Android AccountManager 負責選取帳號。在金庫按「授權並儲存權杖」後，Google Play 服務的 [AuthorizationClient](https://developer.android.com/identity/authorization) 才會為選取的帳號申請 `userinfo.email` 權限。帳號元件只在收到符合範圍的存取權杖後加密保存，未要求離線存取。權杖可能到期，且無法用於讀取 Gmail、雲端硬碟或地圖資料。

Google Cloud 專案要登記 Android OAuth 用戶端，套件名稱為 `os.agentic.accounts`，簽章要與實際安裝的 APK 相符。可用下列命令取得[簽署憑證的公開指紋](https://developers.google.com/android/guides/client-auth)。每份獨立產生的開發金鑰都要重新核對，請勿上傳私鑰或密碼。

```sh
"$ANDROID_HOME/build-tools/36.0.0/apksigner" verify --print-certs build/waydroid-apps/runtime/Google.apk | grep 'SHA-1 digest'
```

若出現「Google 授權錯誤 10」，先核對 OAuth 用戶端與上述簽章資料。若顯示 Play 服務無法使用，先檢查服務的狀態碼。只有看到「已取得授權，但無法確認 Android 金庫寫入成功」才需要檢查本機加密或儲存。回報時只提供不含帳號的狀態碼，請勿附上登入截圖或權杖。

帳號元件以 Android Keystore 的金鑰加密帳號和取得的權杖，將密文保存在該環境的 Android 應用程式私有空間。這個測試環境未確認有硬體金鑰保護。AgenticOS 的「系統帳號」與「憑證金庫」只接收連結狀態，未匯出 Android 系統登入憑證。移除本機連結只清除元件的本機記錄，Android 帳號和 Google 端的授權要分別管理。重建時請保管好 `runtime/private` 中的開發簽署金鑰，避免更新時簽章不同。

## 執行環境

macOS App 的 AgenticOS 桌面使用 Vulkan 與 Apple Metal 合成。開啟 Android 程式或套件時才以 HVF 啟動 ARM64 Linux 核心，精簡版預設配置 3 個虛擬 CPU，啟用 virtio-balloon 空閒頁回報。搭配新版 Android 16 動態控制程式時，預設記憶體上限為 1,920 MiB，舊版精簡環境維持 2,048 MiB。系統在 Linux 命名空間內執行 Waydroid。Android 端使用 ART，支援以 ANGLE Metal 執行 GLES 2、GLES 3.0 與 HWUI 視窗繪圖，並以 VideoToolbox 解碼 AVC 和 HEVC。虛擬顯示器共用 Mac 的 FrameSync 比對程式，以 ARM64 NEON 逐列處理 RGBA，透過 virtio-serial 傳送首末變動列之間的像素。宿主利用 NEON 交換紅藍通道，方向改變時重新傳送完整畫格。原生函式庫無法載入時沿用完整畫格。一次顯示一個 APK 視窗，關窗後同步資料並關閉 QEMU。冷啟動可能要數十秒。

AgenticOS 在各環境的 `/usr/share/fonts/android` 安裝經過清單校驗的 208 項字型及別名，桌面可使用 Roboto 和 Noto CJK。Waydroid 透過唯讀 9p 和綁定掛載使用這個目錄。若權限或摘要不符，沿用 Android 映像內的字型。原始映像保留備援，容量仍包含這些檔案。

`build/waydroid-apps/runtime/profiles/<環境路徑摘要>/data.qcow2` 保存各環境的 Android 資料。同一環境中的應用共用這份資料。僅採用 ARM64 原生套件及不含原生函式庫的相容套件，未做指令轉譯。舊執行器原始碼和 `android-reference` 功能選項保留供參考。

## Android 內部硬體加速

Mac 版和獨立 QEMU 使用相同的 ARM64 Linux 核心與 Android 13 元件。主機啟動器用匿名 socketpair 連接 virtio-serial 和各個硬體程序。系統與 vendor 分區仍是唯讀，啟動時在暫存掛載點加入驅動。硬體程序只記錄程序編號、格式、尺寸、渲染器和統計，不保存畫面、聲音或登入資料。

- **繪圖**。從 NDK 的 GLES 2 與 GLES 3.0 標頭產生客體函式及主機命令表。支援 GLSL ES 3.00、頂點陣列、緩衝區映射、實例繪製及同步物件。著色器與繪製交給 ANGLE Metal，交換時將 RGBA 讀回 Android，經原有的 ANGLE 與 SwiftShader 提交視窗。SurfaceFlinger 最終合成仍有軟體處理及像素複製。
- **系統介面**。Android 使用 SkiaGL，HWUI 的 RenderThread 可使用六條獨立通道，另有一條應用程式 GLES 通道。驗證程式同時比對 SystemUI 的 PID、Metal 渲染器及其首次交換畫格。
- **範圍**。支援不共用資源的 GLES 2 及 3.0 繪圖環境。其他版本、通道已滿或由一般離屏表面啟動時沿用客體驅動。尚未涵蓋所有擴充、二進位著色器及跨環境共用。單筆上限 16 MiB。執行途中遇到不支援的指令或通訊錯誤，可能要重建繪圖環境。
- **影片**。Android MediaCodec 透過 Codec2 將未加密的 AVC 或 HEVC 存取單元交給 VideoToolbox。要求硬體解碼並讀取實際使用狀態。主機回傳 NV12，客體用 NEON 拆為 YV12。補齊舊 gralloc 的單列 BLOB 與 YV12 鎖定配置。Codec2 元件清單及參數查詢沿用原有的 `c2.android.*.decoder` 名稱，不能只看名稱斷定是否使用硬體。
- **限制**。同一時間提供一條影片通道，配置時無法取得通道則交回原元件。單一封包上限 8 MiB，圖像為 8 位元 4:2:0，最大 4096 × 2160 像素。以四張畫格的佇列按顯示時間排序，已測含 B 幀的片段。尚未驗證更深的重排、HDR、DRM 或長時間同步。音訊經獨立通道輸出 16 位元 PCM 至 macOS AudioQueue，只提供播放。APK 支援程度需以實際渲染器、影格和截圖確認。
- **備援**。未提供硬體啟動器時使用原版 Android 繪圖及影片解碼器，仍會載入 BLOB 與 YV12 配置修正。獨立測試可用 `AGENTICOS_WAYDROID_HW=""` 明確停用硬體程序。已有通道但影片格式不支援時，解碼可能回報錯誤，不保證能在播放途中切換。

### 建置與測試

主機需要 Apple Silicon、Xcode 命令列工具以及含 Metal 後端的 ARM64 ANGLE。此機就地載入本機 Electron 的 `libEGL.dylib`、`libGLESv2.dylib`。路徑記在 `runtime/angle-dir`，兩個函式庫均未打包進 ISO。更新或移除提供者時須重新確認該路徑。建置腳本會下載 Android 13 公開標頭至建置目錄，並以該版 Waydroid 的系統函式庫連結。升級 Android 時需重新核對 ABI。

```sh
export AGENTICOS_ANGLE_DIR="/Applications/Visual Studio Code.app/Contents/Frameworks/Electron Framework.framework/Versions/A/Libraries"
export AGENTICOS_WAYDROID_HW="$PWD/build/waydroid-hw/release/bin"
export PATH="$PWD/build/waydroid-tools:$ANDROID_HOME/build-tools/36.0.0:$PATH"
```

依[純 ARM64 映像建置步驟](waydroid-slim.md)產生同版的客體與主機元件，再執行下節的 `prepare-mac.sh --compact`。獨立 QEMU 未另設路徑時會使用本機 `build/waydroid-apps/runtime` 內的啟動器。以下測試另需 ffmpeg、JDK 17 及 Android SDK 36，請使用新的輸出目錄。

```sh
out="$PWD/build/waydroid-check"
mkdir "$out"
testdir=tests/android-vm/waydroid/hardware
"$testdir/build.sh" "$out"
tests/android-vm/waydroid/run.sh --compact build/waydroid-slim/Waydroid-ARM64.iso \
  --apps "$out/qemu" "$out/Probe.apk"
python3 apple-app/Scripts/waydroid-smoke.py --hardware "$out/mac" "$out/Probe.apk"
python3 "$testdir/verify.py" "$out/qemu" "$out/mac"
AGENTICOS_WAYDROID_HW="" tests/android-vm/waydroid/run.sh --compact build/waydroid-slim/Waydroid-ARM64.iso \
  --apps "$out/soft" "$out/Probe.apk"
python3 "$testdir/verify.py" --software "$out/soft"
```

驗證程式比對兩端紀錄、八次紋理更新、畫面顏色、AVC 和 HEVC 各 12 幀，以及 QEMU 正常退出。測試影片由 ffmpeg 本機產生，解析度 320 × 180，含 B 幀，不含音軌。Mac 版另核對直式、橫式和切回直式的三張截圖。

### YouTube 播放量測

從已由 Google Play 安裝的正式版取得同一版本、相同簽章的 APK 及分包，在獨立空白環境測試。使用 `tests/android-vm/waydroid/hardware/playback.py 原始initrd 測試initrd` 建立暫存開機檔，僅放入全新測試目錄。此檔會自動開啟測試影片，不可放進日常使用的執行環境或發行 ISO。獨立 QEMU 用 `run.sh --compact 測試目錄 --online --apps 輸出目錄 套件.xapk`，隔離的 Mac 測試目錄用 `waydroid-smoke.py --online --playback 輸出目錄 套件.xapk`。

用 `python3 tests/android-vm/waydroid/hardware/analyze.py QEMU輸出目錄 Mac輸出目錄` 檢查 14 次媒體工作階段取樣、VideoToolbox 硬體狀態、音訊計數及正常關機。依同一個 SurfaceFlinger 圖層的呈現時間去重，納入取樣區間頭尾的等待時間。Mac 額外量測視窗有變動而送出的畫格。兩者都可能包含播放器控制項，不等同面板刷新率或影片解碼的掉幀計數。

## 重建測試版

帳號元件使用 Gradle 8.13、Android Gradle Plugin 8.13.2 與 Google Play services Auth 22.0.0。預設從 PATH 呼叫 `gradle`，也可設定 `GRADLE_BIN` 指向 Gradle 8.13 的執行檔。初次建置需能連線至 Google Maven 和 Maven Central。Gradle 只建置未簽署的 APK，簽署步驟由本機的 Android SDK 執行。

準備[純 ARM64 執行映像](waydroid-slim.md)及 Android NDK 27.2.12479018（可設定 ANDROID_NDK_HOME）。Mac 需具備現有桌面工具鏈、Xcode、Zig、cargo-zigbuild、QEMU、e2fsprogs、JDK 17、Android SDK 36 和 Build Tools 36.0.0。設定 JAVA_HOME、ANDROID_HOME 和 PATH，使 debugfs、mke2fs、d8、qemu-system-aarch64 和 qemu-img 可直接呼叫。準備映像前先關閉測試版。以下命令在專案根目錄執行，路徑採用本機測試資料。

```sh
export CARGO_HOME="${CARGO_HOME:-$HOME/.cargo}"
cargo build --release --locked --bin agenticos
scripts/build-linux-desktop.sh ARM64
linux/waydroid/prepare-mac.sh --compact build/waydroid-slim/Waydroid-ARM64.iso \
  build/waydroid-apps/runtime
```

若只有原版 Linux 磁碟與系統分區，可先用下列方式建立封裝用的來源目錄。重建已有的精簡版視窗元件可用 `linux/waydroid/prepare-mac.sh --refresh-window build/waydroid-apps/runtime`，保留原本的帳號簽章和資料。兩個入口都可用 `AGENTICOS_WAYDROID_MEMORY_MB`（2048 至 16384）和 `AGENTICOS_WAYDROID_CPUS`（1 至 8）調整資源。

```sh
linux/waydroid/prepare-mac.sh dist/AgenticOS-ARM64-standard.iso \
  build/android-1215/vm/netflix.qcow2 build/waydroid-slim/arm64_only \
  build/waydroid-source
```

先按 Mac App 既有流程備好 ARM64 Userland、Mesa Metal 和本機 apk-tools，再建立 Debug 副本。封裝工具要求輸出目錄不存在，重建時請先將舊測試 App 移至其他名稱。打包過程會驗證來源套件，用臨時開發金鑰簽署測試版桌面，並更新副本內的圖形加速資料。正式 App、ISO 和 OTA 保持原狀。

```sh
(
  cd apple-app
  xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
    -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
    -clonedSourcePackagesDirPath "$PWD/.build/apple-source-packages" \
    ARCHS=arm64 CODE_SIGN_IDENTITY=- build
)
apple-app/Scripts/waydroid-debug.sh \
  apple-app/.build/mac-arm64/Build/Products/Debug/AgenticOS.app \
  build/waydroid-apps/AgenticOS.app \
  dist/linux-ARM64/agenticos-desktop dist/linux-ARM64/agenticos
```

## 驗證

- 執行 `tests/android-vm/waydroid/account-smoke.sh build/waydroid-apps/runtime/Google.apk`，檢查 APK 簽章、權限、狀態元件和可接受的授權範圍。實際核發權杖仍須由使用者確認 Google 授權。只有金庫顯示「存取權杖已用 Android 金鑰保存」時才代表元件回報儲存成功。
- 執行 `apple-app/Scripts/desktop-keyboard-smoke.sh` 驗證遠端輸入、Shift 還原與快捷鍵。在隔離的 `waydroid-a` 測試中，可對空白測試欄位送出 `remote-keyboard` 指令。預期結果是 `aZ9+@b._-!`，包含多字元事件和一次退格。請勿在真實登入頁執行測試。
- `cargo test --release --locked --bin agenticos android::` 檢查資源索引、圖示封包、局部畫面更新與連續切換方向。
- `python3 -m unittest discover -s tests/android-vm/waydroid -p 'test*.py'` 檢查套件和報表判斷。
- 批次驗證可執行 `tests/android-vm/waydroid/run.sh --apps ARM64.iso Weston.qcow2 映像目錄 新輸出目錄 套件.apk 套件.xapk`。預設離線，需要網路時將 `--online` 放在 `--apps` 前。報表將安裝、前景套件與錯誤分開記錄。首批 36 份檔案有 32 份安裝成功，含不同版本，安裝成功仍需另測功能。
- Mac App 在 1280 × 720 桌面上開啟 Google 地圖，跳過登入、拒絕定位，切到橫式後搜尋 `taipei 101`，切回直式選取台北101購物中心，再轉橫式查看地圖與商家資料。依序檢查視窗記錄的 `surface`、`icon=96x96`、`AOS_FONTS=agenticos` 和關窗後的 `QEMU_EXIT 0`。
- 透過 `python3 apple-app/Scripts/waydroid-smoke.py 新輸出目錄 第一份.apk 第二份.xapk` 可在隔離環境重跑兩次開啟。工具預設離線，保留螢幕截圖、紀錄和測試環境。以兩份可直接安裝且提供啟動圖示的 ARM64 套件測試，第一份在橫式關窗，第二份應在直式開啟且可來回旋轉。若只指定一份，會來回旋轉再關窗。

## 精簡版驗證紀錄

在 Apple Silicon 上以 `tests/android-vm/waydroid/measure.py` 每約半秒取樣測試子程序，以下為單次離線觀測。兩個入口各自比較相同的棋鐘套件及操作。獨立 QEMU 包含套件安裝和前景檢查，Mac 版另有桌面建立、圖示、方向切換兩次和關窗。RSS 可能重複計入 HVF 記憶體映射，這些值不能視為實體記憶體用量。CPU 秒數為 QEMU 所有執行緒的累計時間。

| 入口和設定 | QEMU 峰值 RSS（KiB） | QEMU 累計 CPU 秒 | 整輪秒數 |
|---|---:|---:|---:|
| 獨立 QEMU，原版 4 核 6144 MiB | 5,975,632 | 104.43 | 48.13 |
| 獨立 QEMU，精簡 3 核 2560 MiB | 4,493,872 | 83.39 | 42.69 |
| Mac，原版 4 核 4096 MiB | 5,850,544 | 92.40 | 62.86 |
| Mac，精簡 3 核 2560 MiB | 4,497,888 | 107.68 | 62.08 |
| Mac，精簡 2 核 2560 MiB | 4,539,952 | 98.53 | 69.72 |
| 獨立 QEMU，硬體版 3 核 2048 MiB | 3,759,248 | 84.15 | 34.06 |
| Mac，硬體版 3 核 2048 MiB | 3,671,280 | 93.90 | 57.90 |

將每一採樣點的 QEMU、Mac 桌面、視窗工作程序及硬體程序的 RSS 相加再取峰值。相同棋鐘測試在獨立 QEMU 從 4,493,872 降至 3,779,232 KiB（15.9%），在 Mac 從 4,986,608 降至 4,196,752 KiB（15.8%）。棋鐘是記憶體回歸測試，硬體渲染與影片解碼另用上面的 APK 驗證。

獨立 QEMU 比較期間有背景編譯負載。較早的地圖測試中，獨立 QEMU 峰值 RSS 由 7,470,080 降至 4,611,936 KiB，CPU 時間由 107.99 增至 112.12 秒。這些測試支持降低記憶體需求，無法推論所有程式都能降低 CPU 用量。啟動 Android 仍需數十秒。棋鐘鎖定直向時，橫向視窗由 Android 保留黑邊。

在隔離環境以 `python3 apple-app/Scripts/waydroid-smoke.py --switch 新輸出目錄 build/android-direct/samples/com.chessclock.android_31.apk` 可驗證雙向旋轉，從棋鐘切至商店，再由桌面捷徑切回同一個 Android 顯示器。實測 77 個畫格中略過 36 個，像素傳輸 63,875,520 位元組，完整傳輸為 159,667,200 位元組。桌面直接開啟程式，未額外打開檔案視窗，關閉後記錄 `QEMU_EXIT 0`。

既有環境已從 Google Play 安裝地圖、YouTube、LINE、Facebook、PIXIO 和 Netflix。六款的安裝來源均由 Android 回報為 Play，另有商店及計算機共八個圖示。舊版下載檔與測試副本已移除。測試版原有桌面升級後，已從地圖捷徑啟動並切到計算機，兩者共用一台 QEMU。此輪離線，未驗證六款的所有登入、影片、授權和遊戲功能。測試記錄保存在本機 `build/waydroid-perf/`。只需檢查捷徑時可在已關閉視窗的環境執行下列指令。它會開啟已安裝的 Play，更新桌面捷徑並關機，不保存畫面。

```sh
python3 tests/android-vm/waydroid/installed.py build/waydroid-apps/runtime "$ENVIRONMENT" \
  --switch com.google.android.calculator --expect com.google.android.apps.maps
```

`ENVIRONMENT` 指已存在的測試環境目錄，需已安裝指定的程式。若要部署新版桌面，建置測試 App 時設定比現有版更高的 `AGENTICOS_WAYDROID_REVISION`，相同系統版本會在下次啟動時驗章並升級。

## 圖示實測

以 36 份先前的套件加上 Google 地圖測試。28 份能在開啟前從檔案產生 96 × 96 預覽，7 份使用 XML 圖示，另 2 份未讀到應用圖示宣告。後兩類先保留桌面預設圖示，待安裝後再向 Android 要求啟動圖示。記憶體快取隨桌面工作階段結束而清除。完整預覽結果在本機的 `build/waydroid-apps/icon-preview.tsv`。
