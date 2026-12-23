# Waydroid 精簡執行映像與測試

Apple Silicon 的 AgenticOS 桌面整合與重建步驟見 [Waydroid 視窗測試版](waydroid-mac.md)。

三種架構均已重建。純 ARM64 版已通過離線開機、Play 服務定位設定查詢、地圖連網、圖資顯示與地點搜尋。ARM64 雙架構版和 x86_64 版完成離線檔案檢查。原有 AgenticOS ISO 保持不變。

## ARM64 執行映像

`build/waydroid-slim/Waydroid-ARM64.iso` 是給 QEMU 與 Mac 測試版讀取的 ISO 9660 封裝，大小 909,170,688 位元組（867.1 MiB）。開機時由 QEMU 指定核心和 initrd，不能當成獨立的 EFI 安裝光碟。兩份 AgenticOS 標準 ISO 維持原樣。帳號資料、使用者程式、視窗橋接元件與金鑰均放在這份 ISO 之外。

| 元件 | 大小（位元組） | 用途 |
|---|---:|---|
| Image | 13,070,174 | ARM64 核心，由 QEMU 直接解開 gzip |
| initrd.gz | 2,952,782 | BusyBox、44 個核心模組、Android 繪圖與影片元件及啟動指令 |
| root.qcow2 | 14,438,912 | Weston、必要工具與共用函式庫 |
| system.qcow2 | 857,592,320 | 唯讀 Android 與 Google 服務 |
| vendor.qcow2 | 20,739,072 | ANGLE、pastel、共用硬體支援 |

本次 ISO 從 965,087,232 降至 909,170,688 位元組，減少 53.3 MiB（5.8%）。專用的 vendor 副本移除未使用的 Mesa EGL、Gallium、LLVM 和其他 Vulkan 驅動，保留 ANGLE 的 pastel 備援。工具對照 ext4 的空白區塊總數再清零，最後以 e2fsck 唯讀檢查。一般用途的原始分區和 x86_64 版不變。

Android 兩個分區從 2,123,767,808 精簡並壓縮到 878,331,392 位元組，縮小 58.6%。使用 zstd 壓縮 qcow2 叢集，經 `qemu-img check` 及逐扇區 `compare` 驗證。Weston 的來源磁碟原有 1,108,410,368 位元組，新根目錄依工具白名單和 ELF 相依性重建，未沿用來源的套件樣本或使用者目錄。啟動時只解壓需要讀取的磁碟區塊。

已有執行映像時可直接重跑。請先確認來自可信的本機建置，內部摘要用於檢查完整性。程式碼庫中的測試目錄需另備相容 APK。

```sh
export PATH="$PWD/build/waydroid-tools:$PATH"
shasum -a 256 -c build/waydroid-slim/Waydroid-ARM64.iso.sha256
python3 tests/android-vm/waydroid/measure.py build/clock.json \
  tests/android-vm/waydroid/run.sh --compact build/waydroid-slim/Waydroid-ARM64.iso \
  --apps build/clock-check build/android-direct/samples/com.chessclock.android_31.apk
```

從原始來源重建時，先依 [Mac 建置方式](waydroid-mac.md) 準備舊式的暫存目錄，並提供 7zz、llvm-readelf、bsdtar、cpio、e2fsprogs、支援 zstd 的 qemu-img。以下使用新的輸出目錄和檔案。系統與硬體映像會先核對 `SHA256SUMS`，ISO 完成後會再展開驗證。若只要封裝其他架構的分區，可使用 `pack-waydroid.py pair` 再用 `iso`，這類封裝不含核心與 Weston。

```sh
# 先按 Waydroid 視窗測試版文件設定 AGENTICOS_ANGLE_DIR，指向本機 ARM64 ANGLE。
linux/waydroid/hardware/build.sh build/waydroid-slim/arm64_only build/waydroid-hw/release "$AGENTICOS_ANGLE_DIR"
export AGENTICOS_WAYDROID_HW="$PWD/build/waydroid-hw/release/bin"
python3 linux/waydroid/compact.py build/waydroid-source build/waydroid-out \
  --android build/waydroid-slim/arm64_only --hardware "$AGENTICOS_WAYDROID_HW"
python3 scripts/android/pack-waydroid.py iso build/waydroid-out build/Waydroid-ARM64.iso
shasum -a 256 build/Waydroid-ARM64.iso >build/Waydroid-ARM64.iso.sha256
```

同目錄的 `Waydroid-arm64-images.iso`（1,153,208,320 位元組）與 `Waydroid-x86_64-images.iso`（1,098,790,912 位元組）只含對應的 system、vendor 和 SHA256SUMS，兩者均通過分區比對。僅純 ARM64 的 `Waydroid-ARM64.iso` 包含上述啟動環境。資源與桌面實測數據見 [Mac 驗證紀錄](waydroid-mac.md#精簡版驗證紀錄)。

## 未壓縮分區與實測容量

每份測試成品位於 `build/waydroid-slim/` 的對應目錄，內含同架構的 `system.img`、`vendor.img`、APK 處理記錄 `packages.tsv`、相機服務與設定異動 `camera.tsv` 及校驗檔 `SHA256SUMS`。本機測試產物未併入 AgenticOS 標準 ISO，也未上傳。散布前需另行確認 [Google Mobile Services 授權](https://www.android.com/intl/en_ca/gms/)。

採十進位 MB。容量計入 system 與 vendor 兩份映像，不含下載用 ZIP、使用者資料、應用更新或離線圖磚。

| 目錄 | 原始合計 | 精簡合計 | 省下 | 降幅 | 原始 APK 檔 | 移除 | 保留 |
|---|---:|---:|---:|---:|---:|---:|---:|
| arm64 | 3,329.52 | 2,609.23 | 720.30 | 21.63% | 179 | 73 | 106 |
| arm64_only | 2,841.60 | 2,123.77 | 717.83 | 25.26% | 178 | 73 | 105 |
| x86_64 | 3,144.92 | 2,549.72 | 595.20 | 18.93% | 175 | 69 | 106 |

和第一輪只精簡 APK 的結果相比，完整去除相機讓 ARM64 雙架構版再少 5,791,744 位元組，x86_64 再少 6,987,776 位元組。純 ARM64 原版已沒有外接相機驅動，仍有功能宣告和相機框架服務。重建時，純 ARM64 的 vendor 分區因 ext4 配置多用了 77,824 位元組。表內列的是實際成品長度。

三份官方來源都沒有內建 Google 地圖。早期基準使用獨立的地圖 APK（該副本已移除），套件 `com.google.android.apps.maps`，版本 26.50.01.1037654286，310,903,361 位元組。加上這份 APK，三版分別為 2.920、2.435、2.861 GB。APK 檔數包含 NetworkStack 的同名套件、資源覆蓋與巢狀模組。

## 相機移除範圍

- 應用層移除 Aperture、鏡頭捷徑、CameraExtensionsProxy、相簿及其專屬預先編譯檔。
- 系統層移除 `cameraserver`、專用服務程式庫、啟動腳本、重啟指令、專屬目錄設定、快門音效、權限指派與相機服務 VINTF 宣告。
- 硬體層移除相機提供者執行檔、外接相機設定、相機專用硬體實作、VINTF 提供者和功能宣告。在共用的 `handheld_core_hardware.xml` 內也移除相機功能。測試容器未傳入主機攝影裝置。
- 保留 Camera2 應用程式介面、媒體共用函式庫和 VNDK 介面，使應用仍可查詢是否有相機。地圖內即時取景、鏡頭搜尋及現場拍攝功能不可用。主機本身的相機功能沒有改動。

## 精簡規則與影響

[精簡清單](../scripts/android/waydroid-remove.tsv) 比對實際 APK 套件名稱。未列出的 APK 一律保留。除相機外，其餘群組僅處理應用專屬目錄和指定的資源覆蓋。沒有重簽保留的 APK、刪除 APEX、字型或語系。共用設定可能仍含已移除應用的名稱。從官方 ZIP 以 `--keep` 重建可保留整組功能。`--keep 相機與相簿` 會連同原廠相機服務一併保留。

| 可傳給 `--keep` 的群組 | ARM64 移除的 APK 大小 MB | x86_64 移除的 APK 大小 MB | 失去或需要回歸測試的功能 |
|---|---:|---:|---|
| 搜尋與助理 | 272.61 | 276.93 | Google 搜尋、預設助理、地圖內語音搜尋 |
| 通訊前端 | 213.07 | 157.73 | 簡訊、撥號、聯絡人介面與電信服務，影響商家撥號與分享目的地 |
| 裝置智慧功能 | 70.20 | 0.01 | 裝置端預測、字幕與語音辨識整合 |
| 桌布與裝飾 | 42.81 | 42.76 | 主題、圖示、螢幕保護與瀏海模擬 |
| 工具與影音 | 37.38 | 37.38 | 音樂、時鐘、行事曆與同步、計算機、錄音和彩蛋 |
| 相機與相簿 | 25.21 | 25.21 | 相機、鏡頭捷徑、相簿和地圖拍照上傳 |
| 本機備份 | 19.96 | 19.96 | Seedvault 及本機聯絡人備份 |
| 電池預測 | 6.79 | 0 | 電池用量預測 |
| 車載介面 | 3.93 | 3.93 | Android Auto 入口 |
| 列印 | 0.69 | 0.69 | 內建列印服務與推薦 |

相較 ARM64 雙架構版，原始 x86_64 少了 Google 撥號、Android System Intelligence、Private Compute Services、Turbo 四個 APK。兩版分別減少 692,637,672 和 564,590,402 位元組的 APK。映像縮減量另計應用目錄內的其他檔案、相機服務及重建分區的配置差異。

### 地圖和 Play 服務的相依關係

- 保留 GmsCore、內含的 AndroidPlatformServices、Google 服務框架、Play 商店、初始化與設定精靈、套件安裝程式、權限控制器、帳號、金鑰、憑證與下載元件。
- 純 ARM64 保留獨立的 AOSP WebView。其餘兩版保留 Google WebView 與 Trichrome，實際 AndroidManifest.xml 的 `uses-static-library` 指向 Trichrome。另保留 Jelly 瀏覽器供外部連結使用。
- 保留融合定位、網路、媒體與聯絡人資料提供者、鍵盤、系統設定、SystemUI、桌面、Waydroid 更新程式及 Google 語音合成。繁中鍵盤輸入與定位來源仍須在目標主機測試。
- 實際地圖 APK 的 [`queries`](https://developer.android.com/guide/topics/manifest/queries-element) 列出 GMS、Google 搜尋、訊息、語音合成和商店。這只表示套件可見性，無法證明各項功能都能在精簡後正常運作。
- 用 `aapt2 dump resources` 確認 GSA、Comms、ASI 資源覆蓋會指定預設助理、撥號、簡訊、聯絡人與智慧功能。這三個覆蓋跟隨對應群組一起移除或保留。共用的 GMS 設定和地理時區覆蓋保留。

## 系統邊界

[Waydroid](https://github.com/waydroid/waydroid) 用 LXC 在 Linux 上跑一套共用核心的 Android 13。多個 App 共用 Android 框架、ART、Binder 系統服務和使用者資料區。即使[只展示單一 App 視窗](https://github.com/waydroid/docs/blob/master/usage/waydroid-prop-options.md)，背景仍有 Android 系統。目前兩份 AgenticOS 標準 ISO 都沒有內建 Waydroid。映像獨立於 ISO，沿用原本的直接執行路徑時無須載入 Waydroid。

### 官方來源的下載與解壓容量

採十進位 GB。比對 Waydroid 官方 OTA 的 2026-09-27 GAPPS 系統與 2026-10-22 MAINLINE 硬體支援映像。下載量取兩份 ZIP 的檔案長度，解壓量取 ZIP 目錄中的原始檔案長度。不含套件管理工具、Android 使用者資料、應用更新或離線地圖。不同檔案系統實際配置的磁碟區塊會有差異。

| 目標 | 下載合計 | system.img | vendor.img | 解壓合計 |
|---|---:|---:|---:|---:|
| ARM64 與 ARM32 [系統](https://ota.waydro.id/system/lineage/waydroid_arm64/GAPPS.json) · [硬體](https://ota.waydro.id/vendor/waydroid_arm64/MAINLINE.json) | 1.474 | 2.908 | 0.422 | 3.330 |
| ARM64 純 64 位 [系統](https://ota.waydro.id/system/lineage/waydroid_arm64_only/GAPPS.json) · [硬體](https://ota.waydro.id/vendor/waydroid_arm64_only/MAINLINE.json) | 1.254 | 2.606 | 0.236 | 2.842 |
| x86_64 [系統](https://ota.waydro.id/system/lineage/waydroid_x86_64/GAPPS.json) · [硬體](https://ota.waydro.id/vendor/waydroid_x86_64/MAINLINE.json) | 1.381 | 2.583 | 0.562 | 3.145 |

[架構偵測](https://github.com/waydroid/waydroid/blob/main/tools/helpers/arch.py)會區分能執行 AArch32 的 ARM64 和僅能執行 AArch64 的主機。保留 ARM32 的前提是硬體與核心均支援。純 64 位方案少 487,923,712 位元組，但會失去 ARM32 相容性。x86_64 優先使用對應映像與同架構原生庫。現有地圖 APK 的四種 ABI 各有 18 個頂層原生程式庫，單獨測試的 Play 服務 APK 只有 ARM 原生庫，不適合直接拿到 x86_64 使用。Waydroid 的 GAPPS 方案使用映像內相符的服務，避免再裝一套手邊的 ARM 版服務。

### 容量花在哪裡

Waydroid 共用主機 Linux 核心，無須額外啟動完整的硬體虛擬機。[ART](https://source.android.com/docs/core/runtime) 是應用和部分系統服務使用的 Android 執行環境。ARM64 原版 `system.img` 內 `/system/apex/com.android.art/` 共 46,492,087 位元組，約佔 1.6%。另有分散於其他目錄的預先編譯檔案。此數值只代表 ART 的模組目錄。

依 7-Zip 列出的 5,448 個一般檔案長度統計。分組按表列順序歸類，每個檔案只計一次，不展開 APK 或 JAR 內的內容。

| ARM64 原始系統映像 | 十進位 MB |
|---|---:|
| APK，含資源覆蓋與巢狀模組，179 個檔案 | 1,604.97 |
| ART 模組目錄 | 46.49 |
| 其他原生共享程式庫 `.so` | 674.87 |
| 其他 `.art`、`.odex`、`.vdex`、`.oat` | 245.12 |
| 其他 JAR | 81.00 |
| 字型目錄 | 78.06 |
| 其餘 | 177.34 |

磁碟上的應用檔案佔原始系統映像約 55%。檔案總長度與 ext4 分配的區塊數略有差異。記憶體使用量需另測。

## 重建與驗證

需要 Python 3.9 以上、Android SDK Build Tools 的 `aapt2`、`7zz` 及 e2fsprogs 的 `debugfs`、`e2fsck`、`mke2fs`、`resize2fs`。本輪使用 Build Tools 36.0.0、7-Zip 26.03 和 e2fsprogs 1.47.4。從[官方封裝清單](../scripts/android/waydroid-images.tsv)取得同一架構的兩個 ZIP，保留原檔名置於 `build/waydroid-source/`。腳本不連網，不掛載映像，不需 root。建置期間會暫存來源與驗證副本，建議循序處理三種架構。

本機 macOS ARM64 編譯的四個 e2fsprogs 工具放在 `build/waydroid-tools/`，未全域安裝。可在專案根目錄以以下指令複驗現有成品。

```sh
export PATH="$PWD/build/waydroid-tools:$HOME/Library/Android/sdk/build-tools/36.0.0:$PATH"
python3 tests/waydroid_slim_smoke.py build/waydroid-slim
```

重新建置時從專案根目錄執行以下命令。輸出目錄必須尚未存在，以防覆蓋先前成品。

```sh
for arch in arm64 arm64_only x86_64
do
  python3 scripts/android/build-waydroid-slim.py \
    --arch "$arch" --archives build/waydroid-source \
    --output "build/waydroid-rebuilt/$arch" || exit 1
done
python3 tests/waydroid_slim_smoke.py build/waydroid-rebuilt
```

若要測試語音搜尋，先以相同來源恢復搜尋與智慧功能，輸出到獨立目錄。

```sh
python3 scripts/android/build-waydroid-slim.py --arch arm64 \
  --archives build/waydroid-source --output build/waydroid-voice/arm64 \
  --keep 搜尋與助理 --keep 裝置智慧功能
```

[重建工具](../scripts/android/build-waydroid-slim.py) 先核對 ZIP 的官方 SHA-256、分區與架構，再從唯讀來源擷取檔案。原 ARM64 分區有 6,688 個 inode，僅剩 58 個可用。重建時重新分配 inode，保留原始權限與屬性，最後以 `resize2fs -M` 縮容。新檔案系統會有自己的 UUID。每次重建以當次輸出的校驗檔為準。

### 已完成的檢查

- 三套映像均通過 `e2fsck -fn` 和 [六項 Smoke 測試](../tests/waydroid_slim_smoke.py)。核對分區、ABI、實際 APK 路徑、必要元件、WebView、相機提供者與開機設定，並涵蓋群組保留與拒絕誤刪。重建前後逐一比對保留檔案的 SHA-256、權限、UID、GID、時間、符號連結、SELinux 與 Linux capabilities。設定異動以預期移除相機後的文字為準。
- 本輪沿用上一輪已校驗的 arm64 和 x86_64 本機副本，先核對舊版 SHA-256，再重建兩個分區。純 ARM64 使用官方 ZIP 起建。正式工具可從官方 ZIP 一次完成。
- 從各成品取出 Play 服務、商店、Google 服務框架、WebView、語音合成及存在的 Trichrome。含獨立地圖，共 18 份 APK 以 `apksigner verify --min-sdk-version 33 --max-sdk-version 33` 驗證通過。
- 本機的 `build/waydroid-evidence/` 保留原始 Binder 測試及未精簡版對照紀錄。`sdk/` 是新增的定位設定測試，`recheck/` 則是從全新資料分區重跑的結果。各目錄內的 `console.log` 保留原始輸出，三張 PNG 另以目視核對。

### 純 ARM64 離線執行

使用 Apple Silicon 上的 QEMU HVF，配置 4 核心與 6,144 MiB 記憶體，關閉網卡。從 ARM64 ISO 取出 Linux 核心 6.18.60、initramfs 與模組，以既有 Ubuntu ARM64 測試磁碟的暫存快照提供 Weston。透過 Linux 命名空間與 BinderFS 啟動 Waydroid 的 Android 使用者空間。系統、硬體和 APK 來源唯讀。使用 `psi=1`、netlink 模組、ANGLE 與軟體 Vulkan，略過初始帳號設定。未在 AgenticOS 安裝 Waydroid 管理程式，也未測試主機桌面整合。

1. 開機與地圖操作後各查詢一次 `media.camera`。兩次都找不到服務，硬體功能、安裝套件和程序清單均未列出相機。
2. [測試 APK](../tests/android-vm/waydroid/client/src/main/java/org/example/client/Main.java) 呼叫 [GoogleApiAvailability](https://developers.google.com/android/reference/com/google/android/gms/common/GoogleApiAvailability) 取得成功代碼 0，並確認遠端 Binder 的介面為 `com.google.android.gms.common.internal.IGmsServiceBroker`。接著以被動定位請求呼叫 [SettingsClient.checkLocationSettings](https://developers.google.com/android/reference/com/google/android/gms/location/SettingsClient)，收到有效的設定物件。`binder.png` 與日誌均顯示 `settings=ok gps=false network=false`。這是定位設定查詢成功，測試機沒有可用的 GPS 或網路定位，程式沒有索取座標。
3. 原版地圖的 `MapsActivity` 冷啟動成功，`dumpsys activity services` 顯示地圖與 Play 服務的連線。`maps.png` 顯示繁中首頁、定位和路線按鈕及離線提示。`search.png` 顯示鍵盤和輸入的 Taipei。返回後前景視窗仍是地圖。
4. 早期首次開機時，精簡和未精簡映像都曾遇到 SystemUI 的 AppOps 清單空值。[LineageOS 的 AppOpsControllerImpl](https://github.com/LineageOS/android_frameworks_base/blob/lineage-20.0/packages/SystemUI/src/com/android/systemui/appops/AppOpsControllerImpl.java#L165) 會讀取目前的操作清單。測試腳本在套件服務就緒後為測試機的 `com.android.shell` 設定 `CAMERA ignore`，只限制測試 shell，未修改 Google 的權限。此設定下未再記錄 SystemUI 崩潰，操作前後的程序識別碼一致。這是測試機啟動設定，沒有修改原廠 SystemUI 程式碼。
5. 此環境需停用 ART JIT 並使用 `-Xint`。實驗移除 `-Xint` 時，`system_server` 的 `android.display` 執行緒在啟動時發生 SIGSEGV。未解決前不以本次結果推估正式裝置效能。

### 重跑測試

只檢查已有的證據時，不需啟動虛擬機。

```sh
python3 tests/android-vm/waydroid_report.py build/waydroid-evidence/sdk --sdk
python3 tests/android-vm/waydroid_report.py build/waydroid-evidence/recheck --sdk
```

以下為早期基準，需自行提供同版本的完整地圖 APK 並將路徑設為 `MAPS_APK`。目前桌面直接由 Google Play 安裝，日常測試不需要這份檔案。完整重跑使用 JDK 17、Gradle 8.13、Android SDK 36、Apple Silicon 的 QEMU、bsdtar、cpio、Python 3 與 e2fsprogs。首次建置測試 APK 需取得 Google Maven 及 Maven Central 依賴。既有的 ARM64 測試磁碟須在整顆磁碟上提供可掛載的 Linux 根檔案系統、ubuntu 使用者、Weston、util-linux 和 coreutils。下方指令在專案根目錄執行，最後一個參數須為新目錄。

```sh
export PATH="$PWD/build/waydroid-tools:$PATH"
gradle --no-daemon -p tests/android-vm/waydroid/client -Poutput="$PWD/build/waydroid-client" assembleDebug
tests/android-vm/waydroid/run.sh dist/AgenticOS-ARM64-standard.iso \
  build/android-1215/vm/netflix.qcow2 build/waydroid-slim/arm64_only \
  "$MAPS_APK" build/waydroid-client/outputs/apk/debug/waydroid-probe-debug.apk \
  build/waydroid-evidence/new-run
```

[啟動腳本](../tests/android-vm/waydroid/run.sh) 校對暫存分區內兩份 APK 的內容，建立一次性資料分區與快照。預設不接網卡，所有模式都不接攝影裝置。[監控程式](../tests/android-vm/waydroid/watch.py) 設定 160 秒上限，中斷或逾時會終止本次啟動的 QEMU 並等待退出。暫存檔隨測試清除，輸出目錄保留日誌與截圖。

### 連網核對圖資及地點搜尋

在 Apple Silicon 上使用 `--online` 啟動上述測試。QEMU 只為這一輪加入使用者模式的 IPv4 NAT 網卡，不轉送連入連接埠。測試機會連外，Google 地圖、Play 服務和其他 Android 背景服務都可能產生流量。查詢詞會傳送給 Google 並保留在本機測試紀錄中。不要輸入私人住址。這不會更改 AgenticOS ISO 或主機網路設定。

測試用核心需載入 `af_packet` 及 `virtio_net`。Android 透過 DHCP 取得 IP、DNS 和閘道，等到乙太網路列出 `VALIDATED` 後才安裝及啟動 APK。測試略過登入，關閉定位請求，核對精確與概略位置權限均未授予。沒有提供裝置座標或預載離線地圖。

```sh
export PATH="$PWD/build/waydroid-tools:$PATH"
tests/android-vm/waydroid/run.sh --online --query "Taipei 101" \
  dist/AgenticOS-ARM64-standard.iso build/android-1215/vm/netflix.qcow2 \
  build/waydroid-slim/arm64_only "$MAPS_APK" \
  build/waydroid-evidence/sdk/client.apk build/waydroid-online/new-run
```

省略 `--query` 時使用 `Taipei 101`。此處的自動鍵入使用 Android `input text`，可用 1 至 80 個英文字母、數字及空格，首字不可空白。座標操作以 540 × 960 視窗和本次測試的地圖版本為準。若 Google 改變初始提示或版面，需重新核對畫面。此限制只影響自動操作。

在專案根目錄執行下列指令可檢查既有證據，不必開機或連網。

```sh
python3 tests/android-vm/waydroid_report.py build/waydroid-online/maps-online --online
```

日誌檢查涵蓋網路、鍵盤、搜尋送出、前景視窗、權限、截圖完整性、相機服務及關機。圖資和搜尋內容另以實際截圖核對。首次啟動時的 `maps.png` 可能仍有開啟位置資訊的提示。測試會等待鍵盤顯示，才開始輸入。

2026 年 12 月 22 日在純 ARM64 測試機冷開機後，兩次搜尋 `Taipei 101` 均回傳臺北市信義區的地點。完整一輪的 [原始日誌](../build/waydroid-online/maps-online/console.log) 顯示前後網路均通過驗證，兩項定位權限都未授予，地圖操作後查不到相機服務。QEMU 正常關機。以下為本機保留的實測截圖，已目視核對並以本機文字辨識交叉比對。

| 畫面 | 可辨認內容 |
|---|---|
| [搜尋建議](../build/waydroid-online/maps-online/search.png) | Taipei 101、信義路五段、101 大樓 2 樓連通天橋 |
| [搜尋結果](../build/waydroid-online/maps-online/result.png) | 台北 101 購物中心、台北 101、臺北市信義區西村里，以及地圖上的位置標記 |
| [地點周邊](../build/waydroid-online/maps-online/streets.png) | 松勤街、捷運台北 101／世貿站、台北 101 觀景台、道路及建築輪廓 |

### 尚待驗證

上述地圖測試限於純 ARM64 的拋棄式測試機，未驗證Play Protect 認證、實際 GPS、路線或語音導航。繁中頁面已有截圖，中文輸入法仍待驗證。未實測實體 ARM32、x64 執行或啟用 JIT 後的地圖操作。啟動官方 GAPPS 時需留意 [Waydroid 的 Play Protect 說明](https://docs.waydro.id/faq/google-play-certification)。未替使用者註冊或變更帳號。
