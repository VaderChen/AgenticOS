# Android 16 ARM64 測試映像

這份映像在 Apple Silicon 的 QEMU HVF 內啟動精簡 Linux，於隔離的命名空間執行 Waydroid。命令列測試預設關閉網路，使用空白資料分區。Mac 測試版的互動模式預設連網。ISO 供啟動器讀取，需配套的主機程式與 ARM64 ANGLE。

## Mac 測試版與帳號

從工作區執行 `build/waydroid-3d16/mac/apple-app/Waydroid.command`。首次啟動會建立新的 Android 資料。此版本使用社群映像及跨建置的媒體元件，目前僅供開發測試。請保留舊版資料，勿跨版本掛載同一份資料磁碟。

同一個 AgenticOS 環境裡，Google Play 和 YouTube 共用一份 Android 使用者資料。Google Play 服務登入的帳號通常可供 YouTube 選用，可能還要選擇頻道或重新驗證。AgenticOS 憑證金庫的授權是獨立流程。日常基準測試只使用空白使用者資料。另一次隔離升級以完整 Android 13 資料副本啟動 Android 16，曾確認 Play 商店帳號相符，YouTube 可開啟 Premium 會員福利與原訂閱內容。未個別搬移金鑰或權杖。

## 來源與範圍

- Android 系統與 vendor 來自 [Dragon Waydroid 20260412](https://github.com/dragon-waydroid/dragon-waydroid-builds/releases/tag/20260412) 的 LineageOS 23.2 ARM64 社群建置。輸入 ZIP 的 SHA-256 固定在精簡工具，另檢查 API 36、裝置名稱、權限 APEX、Google 服務與 WebView。
- 這份來源的 mediaserver、音訊服務與 OMX 服務只有 ELF32。Apple Silicon 測試路徑使用 zygote64，沒有指令轉譯。音訊服務改用同版的 64 位元 HIDL 模組。播放測試使用 [LineageOS 23.2 官方 giulia 建置](https://download.lineageos.org/devices/giulia/builds) 的 64 位元媒體服務與六個函式庫。測試來源為 `lineage-23.2-20261222-nightly-giulia-signed.zip`，取出 system 分區並按 OTA 清單逐塊和整區校驗。system.img 的 SHA-256 是 `0793ae712c6e86f7fb463c15e3f2c24c66b6819f213e207dc9b399c6dbf18227`。只給 mediaserver 設定配套的資料來源及 Stagefright 函式庫路徑。
- 以 Android 16 QPR2 的 AOSP 標頭和此映像的 swcodec APEX 函式庫編譯 Codec2 元件。在 Android 掛載 APEX 後附加唯讀暫存層，保留原解碼器。虛擬機沒有 V4L2 視訊裝置，省略對應的編解碼宣告。AVC、HEVC 由主機 VideoToolbox 處理。硬體狀態要看主機的 `hw=1` 與解碼數，Android 仍回報原有的 Codec2 名稱。
- GLES 3.0 與使用 SkiaGL 的 HWUI 經 ANGLE Metal 繪製。保留 Mesa、minigbm 及 SurfaceFlinger 的客體提交路徑。畫面仍有回讀和軟體合成。實驗用 DRM 節點只在檢查為 virtio-gpu 的測試機內使用。
- 純 ARM64 測試映像移除 32 個預裝 APK，保留 99 個，另移除相機及 568 個 ELF32 共享庫。清單位於 `build/waydroid-android16` 的 `packages.tsv`、`camera.tsv` 和 `arm32.tsv`。一般 ARM64 雙架構與 x64 不套用此設定。

## Android 16 傳輸映像與執行用量

新版 Android ISO 位於 `build/waydroid-efficiency16/media/Waydroid-Android16-ARM64.iso`，其 SHA-256 為 `6106676046646e2936aeda52247d5469c531d7500cc2e54a276d6e0b0ffc7452`。本次未變更 AgenticOS 的系統 ISO。

| Android 16 ARM64 | 位元組 | MiB |
| --- | ---: | ---: |
| 原版 `waydroid-ram16` | 1,202,558,976 | 1,146.85 |
| 新版 `waydroid-efficiency16/media` | 798,922,752 | 761.91 |
| 減少 33.56% | 403,636,224 | 384.94 |

傳輸檔包含核心、整併後的 initrd、根磁碟、兩個 XZ 分區與 SHA-256 清單。system、vendor 先還原為原始扇區，以 ARM64 過濾器和 32 MiB 字典壓縮，核對還原內容。未為縮檔移除額外的應用或 Play 服務。啟動時會等待 AVC、HEVC 兩份系統庫都可讀，再掛上硬體解碼元件。

使用新版 `scripts/android/pack-waydroid.py extract` 可同時讀取兩種 ISO。首次解出新版時會重新產生 128 KiB 區塊的 Zstandard qcow2 並逐扇區比對，過程需要暫存空間。安裝後的分區大小沒有減少 33.56%。Mac App 直接使用已還原的目錄，重複跑獨立測試也可把該目錄傳給 `--compact`。打包需要支援 `--arm64` 的 xz，解包需要支援此過濾器的 liblzma。以下指令的輸出請使用新目錄。

```sh
base="$PWD/build/waydroid-efficiency16"
python3 scripts/android/pack-waydroid.py extract "$base/media/Waydroid-Android16-ARM64.iso" "$base/installed-disks"
```

### Mac App 驗收方式

Apple M4 Pro 的桌面維持 1920 × 1080，Android 視窗為 540 × 960。每輪各用同一份已初始化 Android 資料及桌面的離線副本，測試 `com.android.settings`。開窗後等待首幀與暖機，再依序量 22 秒閒置、24 秒八次上下滑動、20 秒靜置。驗證應用內容區、Metal、影音服務、桌面提交和正常關機。測試未登入帳號或播放 YouTube。

量測涵蓋桌面與其啟動的 QEMU、視窗工作程序、GLES、音訊、解碼及動態記憶體程序。CPU 以單核心為 100%，另記錄相同工作累計花費的 CPU 秒數。每筆記憶體先合計同時存在的程序，再取中位數。Apple HVF 的 `native` 配置使用 `hv_vm_allocate`，可減少同一區域在主機和客體映射的重複記帳。`phys_footprint` 與 RSS 分列，兩者都無法單獨換算為整機可用 RAM 的增加量。

Mac 測試版在使用共用畫格通道時預設兩顆虛擬 CPU，保留 2,048 MiB 上限、壓力回升和 zram。桌面在可保留不透明前景時只重畫視窗區域，圖層可用時送出變更範圍。Mac 的原生箭頭不再觸發重複合成，錄影、桌面分享及放大鏡仍沿用原有處理。長時間等待的圓環單獨減少更新次數，不調低桌面刷新率。

在 Mac App 嘗試 1,664 MiB 時，Android 雖然回報首幀，視窗內容仍呈黑色，只收到 11 張異動畫格。這組與開機失敗、測試中被取代的版本均排除。以 GLES 複製紋理的試驗也未採用。

### 桌面及 HVF 最佳化的 Mac App 三輪對照

這組先量測桌面、HVF 和 zram 調整，尚未套用下一節的服務精簡。以下是原版四顆虛擬 CPU 與新版兩顆虛擬 CPU 各三輪的中位數。原始記錄位於 `build/waydroid-efficiency16`，彙整在 `comparison.json`。百分比依未四捨五入的數值計算。

| 指標 | 原版 | 新版 | 變化 |
| --- | ---: | ---: | ---: |
| 含開機平均 CPU | 81.09% | 62.96% | 下降 22.35% |
| 含開機累計 CPU | 101.41 秒 | 76.04 秒 | 下降 25.02% |
| 啟動至 Android 首幀 | 37.20 秒 | 33.15 秒 | 下降 10.88% |
| 暖機後三階段平均 CPU | 19.95% | 16.68% | 下降 16.39% |
| 滑動前 CPU | 7.97% | 6.97% | 下降 12.48% |
| 滑動中 CPU | 45.29% | 36.19% | 下降 20.10% |
| 滑動後 CPU | 3.79% | 4.49% | 上升 18.62% |
| 整組實體記帳 | 4,304.93 MiB | 2,633.14 MiB | 下降 38.83% |
| 整組 RSS | 4,463.52 MiB | 4,432.34 MiB | 下降 0.70% |
| 整輪 Android 異動畫格 | 234 幀 | 218 幀 | 下降 6.84% |

含開機及滑動期間的 CPU 降幅都超過 20%。暖機後的混合負載未達此幅度，滑動後靜置的 CPU 略升。異動畫格數受動畫和排程影響，無法用它證明影片能維持 60 fps。

### Android 內部服務

本版只在 Android 16 的精簡環境掛上暫時的 init 設定。沒有使用 `pm disable-user`、清除資料或改寫 Android 的持久化屬性。Mac 啟動器和獨立的 `run.sh` 均可在啟動前指定 `AGENTICOS_WAYDROID_SERVICES=full`，恢復原有的服務自動啟動規則。系統仍會略過無法執行的 ELF32 服務。

| 項目 | 本次處理與判斷 |
| --- | --- |
| `vendor.cas-hal-1-2`、舊 OMX | 只略過只有單一服務且執行檔確認為 ELF32 的獨立設定檔。前者兩次都在重啟，後者原已略過。保留 MediaDrm、Codec2、音訊及 64 位元影音服務。 |
| `vendor.bluetooth-1-1` | 只將模擬器的 `.sim` 服務改為按需啟動。真實藍牙硬體的服務檔不變。 |
| `wpa_supplicant` | 未找到無線裝置時移除開機強制啟用的指令。保留乙太網路、NetworkStack、wificond 和區網探索。 |
| `adbd`、`adb_root` | 移除 Waydroid 開機後的強制啟動，除錯用的 root 輔助服務不跟隨主服務群自動啟動。應用控制走 virtio。 |
| `traced`、`traced_probes` | 省略 Perfetto 背景服務的預設啟動。需要系統追蹤或 ADB 時使用完整服務模式。 |

在相同副本開啟 Android 設定，約第 46 至 47 秒與第 101 秒擷取 `init.svc` 狀態、程序 CPU 計數、PSS 與 SwapPss。前後各一輪，兩個取樣點的原生服務皆由 52 個執行中降為 45 個，重啟中從 1 個降為 0 個。直接調整的六個常駐程序原先合計 PSS 為 8,339 和 8,304 KiB，兩次間 CPU 計數沒有增加。另有 `mdnsd` 未被喚起，未將它計入直接節省量。不能把前一節整組程序的降幅歸因於這六個服務。Android 的 SwapPss 是換出前的比例頁量，不能直接當成主機實體記憶體。

| 程序 | 原版第 47 秒 PSS | 原版第 101 秒 PSS | 精簡版兩次取樣 |
| --- | ---: | ---: | --- |
| Perfetto 的 `traced`、`traced_probes` | 6,641 KiB | 6,589 KiB | 未執行 |
| `adbd`、`adb_root` | 1,277 KiB | 1,214 KiB | 未執行 |
| `wpa_supplicant` | 332 KiB | 415 KiB | 未執行 |
| 藍牙模擬器 | 89 KiB | 86 KiB | 未執行 |

保留 Google Play、地圖、帳號與金鑰服務、系統介面、定位、輸入法、通知、通訊及列印。單次列舉的快取 App 可能已無活動中的服務，僅以安裝清單或佔用量不能判定它可以永久停用。此處為離線測試，未驗證連網登入、推播、投放或受保護影片播放。

服務測試的兩份報告位於 `build/waydroid-efficiency16/services1/services.json` 和 `services2/services.json`。重測時使用測試版的獨立副本，將下列暫存映像放到該副本的 `runtime/compact/initrd.gz`，開啟 Android 視窗並保持至少 80 秒。記錄只包含服務名稱、程序名稱及計數，不收集命令參數和環境。正式映像未內嵌這個取樣器。

```sh
tool=tests/android-vm/waydroid/hardware/service-snapshot.py
python3 "$tool" "$runtime/compact/initrd.gz" "$work/test-initrd.gz"
# 測試完成後，log 指向測試副本內該次的 window.log
python3 "$tool" --report "$log" "$work/services.json"
```

### 安裝後驗證

啟動器為 `build/waydroid-3d16/mac/apple-app/Waydroid.command`。此次在空白桌面安裝 Probe.apk，確認共用 208 個字型、540 × 960 → 960 × 540 → 540 × 960、GLES 3、SystemUI 的 Metal 加速、AVC 和 HEVC 硬解、截圖與關機。既有桌面副本內字型目錄權限為 0700，原版和新版的設定頁測量都沿用 Android 內建字型。未修改原帳號和桌面資料。

已安裝的精簡服務版再跑一輪相同的設定頁操作，未附加服務取樣器。下表與原版三輪的中位數比較，單次結果仍受開機、快取及背景工作影響。

| 已安裝版 | 原版中位數 | 複測 | 變化 |
| --- | ---: | ---: | ---: |
| 含開機平均 CPU | 81.09% | 58.73% | 下降 27.57% |
| 累計 CPU | 101.41 秒 | 70.90 秒 | 下降 30.09% |
| 首幀 | 37.20 秒 | 32.09 秒 | 下降 13.74% |
| 暖機後三階段平均 CPU | 19.95% | 17.22% | 下降 13.72% |
| 滑動前 CPU | 7.97% | 8.70% | 上升 9.18% |
| 滑動中 CPU | 45.29% | 34.04% | 下降 24.84% |
| 滑動後 CPU | 3.79% | 6.59% | 上升 74.04% |
| 整組實體記帳 | 4,304.93 MiB | 2,561.07 MiB | 下降 40.51% |
| 整組 RSS | 4,463.52 MiB | 4,375.42 MiB | 下降 1.97% |

這輪累計收到 231 張 Android 異動畫格，原版整輪中位數為 234。整輪 CPU 和滑動 CPU 達到降低 20% 的門檻，單獨待機及暖機後合計未達門檻。實體記帳降幅約 40.5%，RSS 降幅約 2%。不把這些結果外推為實體 RAM 節省四成或 1080p60 播放已通過。

### 獨立 QEMU 驗收

Mac App 驗收後，原版使用原有的執行目錄和三顆虛擬 CPU，新版從 Android 16 ISO 直接啟動測試流程並使用兩顆虛擬 CPU。兩次均為獨立空白資料、離線、1,664 MiB、同一份 Probe.apk，未使用登入資料。兩版均通過 Android 16 開機、SystemUI 的 Metal 送幀、GLES 3 紋理、AVC 和 HEVC 各 12 幀硬解、畫面顏色、無相機及正常關機檢查。

下表各一輪，使用 `measure.py` 記錄虛擬機存活期間的程序組。新版從指令起算至第一次觀測到虛擬機為 70.64 秒，含 ISO 還原、分區比對、建立測試磁碟與取樣延遲。重複測試可直接使用還原後的目錄，Mac App 不需每次解壓。

| 指標 | 原版 | 新版 | 變化 |
| --- | ---: | ---: | ---: |
| 執行時間 | 70.32 秒 | 91.80 秒 | 上升 30.55% |
| 平均 CPU | 193.73% | 150.57% | 下降 22.28% |
| 累計 CPU | 136.23 秒 | 138.22 秒 | 上升 1.46% |
| 整組實體記帳中位數 | 3,108.40 MiB | 1,876.33 MiB | 下降 39.64% |
| 整組 RSS 中位數 | 3,135.91 MiB | 3,162.89 MiB | 上升 0.86% |

兩核心降低了平均 CPU，但這輪多花 21.48 秒，累計 CPU 增加 1.46%。另外使用相同已還原分區測兩種配置，兩者也均通過圖形、影音及關機檢查。資料採用客體回報的累計換入量與記憶體配置等待次數。

| 版本 | 虛擬 CPU | 上限 MiB | 執行秒數 | 平均 CPU | CPU 秒 | 實體記帳 MiB | 換入 MiB | 配置等待 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 原版 | 3 | 1,664 | 70.32 | 193.73% | 136.23 | 3,108.40 | 682.75 | 1,746 |
| 精簡版 | 2 | 1,664 | 91.80 | 150.57% | 138.22 | 1,876.33 | 770.84 | 2,279 |
| 精簡版 | 2 | 1,920 | 94.22 | 139.93% | 131.84 | 2,140.19 | 448.52 | 206 |
| 精簡版 | 3 | 1,664 | 76.04 | 172.28% | 131.00 | 2,104.04 | 723.07 | 1,149 |

提高額度可降低換頁量，這輪沒有縮短總時間。獨立 QEMU 離線預設保留兩核心及 1,664 MiB，優先降低平均負載與主機實體記帳。需要較短的冷啟動測試時，可設定 `AGENTICOS_WAYDROID_CPUS=3`，這輪以較高平均 CPU 縮短 15.76 秒。上述為單次量測，無法保證在不同快取或系統負載下有相同表現。

## 先前的空間和記憶體測試

同一份 Android 16 來源以相同方式壓縮，system 與 vendor 兩分區合計從 1,424.00 MiB 降至 1,133.94 MiB，減少 20.4%。整份 ISO 還包含 Linux 核心、根檔案系統、initrd 和校驗清單。主機程式、字型快取與各使用者的資料磁碟另計。

### Mac 視窗畫格傳輸與 1080p60 複測

本輪只更新獨立的 ARM64 Mac 測試版，保留原測試版、帳號資料和 ISO。使用 Apple M4 Pro、Android 16、Google Play 版 YouTube 21.50.522 及同一部 [Big Buck Bunny 60fps](https://www.youtube.com/watch?v=aqz-KE-bpKQ)。Android 的顯示器為 540 × 960，影片在直向視窗內等比例縮放。1920 × 1080 代表實際硬解的影片尺寸，畫面沒有以原始像素一比一顯示。

- 視窗移除每幀至少 32 毫秒的固定等待。ImageReader 取最新影像，NEON 比對有變動的列，歸還影像後再從可重用的直接緩衝區以 `writev` 送出標頭及像素。維持三張影像的取用上限與舊版完整畫格備援。旋轉首幀仍強制傳送全部像素。
- Android 16 的單一更新率模式沿用主顯示器的實際週期，上限 60 Hz。Mac 桌面通道兩端的緩衝下限調為 256 KiB，僅將視窗模式的解碼回傳方向調為 3 MiB，主機若拒絕則嘗試 512 KiB。保留其他圖形與音訊通道設定。
- Codec2 連續的亮度平面直接讀入輸出區，有填充的列及交錯色度使用固定 64 KiB 暫存。相較 1920 × 1080 單幀 3,110,400 位元組的舊暫存，每個解碼器少配置約 2.90 MiB。這個差值只計接收暫存。
- 使用獨立的未登入 Android 測試資料副本，每輪自相同起點開機。採用臨時啟動檢查及繁中影像辨識選擇畫質。Mac 取樣程式透過 `AGENTICOS_VIDEO_TRACE=1` 每約 200 毫秒讀取整個桌面的 Metal 累計發布與呈現值。桌面本身也會更新，不能以整體上屏數替代影片的異動畫格數。
- `build/waydroid-frames16/results.json` 彙整可驗證的取樣，`window.full_seconds` 為每一完整秒的送幀數。實體記帳採 QEMU 的 physical footprint，RSS 合計另列。兩者不可相加。軟體版本、背景工作與記憶體壓力都會影響量測。

| 批次 | 秒數 | 硬解 fps | 視窗 fps | 送幀間隔 P95 毫秒 | 超過 100 毫秒次數 | Metal 上屏 fps | QEMU 實體記帳中位 MiB | 合計 RSS 中位 MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `mac-h` | 28.79 | 59.98 | 25.70 | 93.33 | 20 | 未量 | 3,801.6 | 4,503.3 |
| `mac-i` | 29.58 | 56.85 | 15.65 | 112.59 | 59 | 未量 | 3,687.2 | 4,360.3 |
| `direct` | 29.69 | 50.58 | 27.79 | 115.85 | 114 | 未量 | 3,618.7 | 4,415.8 |
| `five` | 28.40 | 59.95 | 36.37 | 109.26 | 84 | 59.64 | 3,665.7 | 4,406.7 |
| `lean` | 29.54 | 53.46 | 15.71 | 117.22 | 164 | 60.01 | 3,679.9 | 4,368.3 |
| `cadence` | 29.29 | 59.03 | 43.39 | 98.83 | 62 | 59.96 | 3,650.3 | 4,431.9 |
| `raster` | 29.56 | 58.03 | 15.32 | 119.12 | 183 | 60.0 | 3,727.2 | 4,378.4 |
| `tuned` | 28.55 | 59.98 | 29.11 | 35.29 | 0 | 59.97 | 3,697.3 | 4,380.6 |
| `repeat` | 30.85 | 49.62 | 14.59 | 127.59 | 174 | 59.96 | 3,797.5 | 4,452.9 |
| `confirm` | 29.30 | 60.25 | 19.32 | 133.52 | 74 | 60.08 | 3,762.1 | 4,402.0 |

`mac-h`、`mac-i` 為前版紀錄。`direct` 使用兩張影像的取用上限。`five` 恢復三張、改為五顆虛擬 CPU。`lean` 改用 64 KiB 分批解碼接收。`cadence` 改為四顆虛擬 CPU、設定次螢幕更新率、放大解碼通道並還原 GLES 通道。`raster` 限制軟體合成執行緒並嘗試重接同尺寸佇列，兩項均已撤回。上述五輪新測試在暖機階段有做手動轉向再切回直向。`tuned` 改為 HWUI 完整重繪，`repeat` 另在建立顯示器前預先要求更新率。各輪環境有差異，單輪無法分離每個變因的效果。

保留的版本為 `tuned` 和相同設定的複測 `confirm`。只在 Android 16 的 Mesa 視窗模式關閉 HWUI 的緩衝區年齡與局部更新，因為離屏繪圖目標沒有可依賴的交換鏈歷史內容。保留視窗傳輸的異動列比對。已撤回 `repeat` 提早變更更新率的實驗。這三輪都沒有手動旋轉。

**仍未達到持續 60 fps。** 兩次相同設定都完成了 14 次播放狀態檢查，驗證解碼尺寸、音訊、Metal 與正常關機。`tuned` 最長送幀間隔 68.56 毫秒，`confirm` 最長 364.66 毫秒。先前的 `cadence` 有連續九個完整秒各送出 60 幀，但開頭十秒只有每秒 13 至 17 幀。播放前也觀察到長時間沒有異動畫格，`mac-i`、`tuned`、`confirm` 各為 75.62、75.88、76.67 秒。這是啟動期間兩次傳送間的最長間隔，沒有列入播放測量，亦不能僅憑這個間隔判斷程式是否無回應。

| 批次 | 取幀與比對 P95 毫秒 | 寫入 P95 毫秒 | 前次寫完至下次成功取幀開始的中位毫秒 | 同一間隔 P95 毫秒 | 異動畫格 MiB/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| `cadence` | 0.421 | 0.269 | 16.449 | 97.649 | 27.09 |
| `tuned` | 0.230 | 0.119 | 33.088 | 35.051 | 18.22 |
| `confirm` | 0.574 | 0.369 | 33.203 | 133.162 | 12.08 |

一幀 60 fps 影片的時間預算約 16.67 毫秒。兩輪主要時間都花在下一次有異動畫格可送之前，這段時間也可能包含排程、未變動畫格或合成等待。寫入完成只代表資料已交給客體通道。Android 的 SurfaceFlinger 仍回報 Mesa llvmpipe 軟體合成，即使兩輪 Mac 桌面都以約 60 fps 上屏、沒有記錄 GPU 失敗，仍無法證明每一幀影片都已呈現。後續應在 SurfaceFlinger 合成、虛擬螢幕交付與 ImageReader 回呼分別量測等待時間，並比對時間戳記。這台 Mac 有 12 個邏輯核心，`repeat` 與 `confirm` 期間曾觀察到主機一分鐘平均負載 22.28 與 27.79，尚無法量化對結果的影響。

相較 `mac-h`，兩次的 QEMU 實體記帳中位數各減少 104.3 和 39.5 MiB，相關程序合計 RSS 各少 122.7 和 101.3 MiB。相較 `mac-i`，兩次實體記帳各多 10.1 和 74.9 MiB，尚未證實總用量穩定下降。保留 1,920 MiB 啟動額度和原有動態回收，避免在開機時增加記憶體壓力。JSON 內 `min_guest_mib` 是整輪的最低客體額度，與主機用量分開計算。

移除播放用的臨時啟動檢查後，在同一份 Mac 測試版執行 `rotate` 離線驗證。89.72 秒內完成 Android 16 開機、圖示和共用字型、直式切橫式再切回直式、GLES 3 和 SystemUI 經 Metal 繪圖、AVC 和 HEVC 硬解、畫面像素檢查與關機。離線測試用來檢查功能，播放效能以上表為準。

另有 32 項 Python 測試和兩組原生程式檢查通過。可在專案根目錄重跑下列檢查。JNI 測試需將 `JAVA_HOME` 指向 JDK 17。

```sh
vm="$PWD/tests/android-vm/waydroid"
out=$(mktemp -d)
python3 -m unittest discover -s "$vm" -p 'test_*.py'
xcrun clang -std=c11 -O2 -Wall -Wextra -Werror -I"$JAVA_HOME/include" -I"$JAVA_HOME/include/darwin" \
  "$vm/hardware/window_frames.c" -o "$out/test-window"
"$out/test-window"
xcrun clang++ -std=c++17 -O2 -Wall -Wextra -Werror "$vm/hardware/video_planes.cpp" -o "$out/test-video"
"$out/test-video"
```

### 前一版 1080p60 播放與實體記憶體

測試版從 `build/waydroid-hd16/mac/apple-app/Waydroid.command` 啟動。獨立 QEMU 主機程式位於 `build/waydroid-hd16/bin`，沿用原有 Android 16 映像，沒有另做一份 ISO。啟動額度仍為 1,920 MiB，三顆虛擬 CPU。只有解碼器向客體傳送畫格的匿名通訊端提高緩衝區下限到 512 KiB。音訊、圖形與控制通道維持原設定。測試環境設 `AGENTICOS_VIDEO_TRACE=1` 時，VideoToolbox 另記錄送出畫格的序號、單調時間和尺寸。沒有開啟追蹤時不做每幀時間取樣。

Apple M4 Pro 使用 Google Play 版 YouTube 21.50.522，播放 [Big Buck Bunny 60fps](https://www.youtube.com/watch?v=aqz-KE-bpKQ)。資料分區來自這輪測試建立、已完成初始化且未登入的副本。Mac App 先完成 `mac-h`，再由該輪正常關機後的副本啟動獨立 QEMU。最後使用相同起始副本執行 Mac 複測 `mac-i`。三輪都在繁中選單操作 1080p60，確認 1920 × 1080 AVC 硬解、14 次播放狀態、音訊和正常關機。Mac 視窗使用 540 × 960 的直式虛擬螢幕，影片縮放顯示。獨立 QEMU 使用 1920 × 1080 的 Android 邏輯解析度，在無主機視窗的模式測量。兩者分別衡量能否播放該串流和實際畫格傳送，未測量實體面板的逐幀顯示。

| 測試 | 取樣秒數 | 送出解碼畫格／秒 | Android 影片圖層 | Mac 視窗送幀／秒 | QEMU footprint 中位數 | 相關程序 RSS 合計中位數 |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| Mac `mac-h` | 28.79 | 59.98 | 46.705 fps，掉 14 幀 | 25.70 | 3,801.6 MiB | 4,503.3 MiB |
| 獨立 QEMU `q-play` | 28.77 | 60.00 | 1,853 幀，掉 0 幀 | 不適用 | 3,676.6 MiB | 4,084.2 MiB |
| Mac 複測 `mac-i` | 29.58 | 56.85 | 14.946 fps，掉 8 幀 | 15.65 | 3,687.2 MiB | 4,360.3 MiB |

獨立 QEMU 的 SurfaceFlinger 彙總回報 62.5 fps，高於片源幀率。統計涵蓋的時間比 14 次取樣長，不能將 1,853 除以 28.77，也不能據此宣稱超過 60 fps。Mac 的 `mac-h` 視窗有 20 次送幀間隔超過 100 毫秒，最長 126.6 毫秒，第 95 百分位 93.33 毫秒。複測 `mac-i` 有 59 次超過 100 毫秒，最長 130.12 毫秒，第 95 百分位 112.59 毫秒。視窗會省略不變的畫格。硬體解碼達到片源速率仍未保證最終呈現流暢。

獨立 QEMU 在第 98 至 124 秒間從 1,920 降至 1,824 MiB。主機對 QEMU 的記憶體記帳從 3,729.8 降到 3,668.2 MiB，同時 QEMU RSS 從 3,760.6 變成 3,761.8 MiB。第 128 秒觀察到換入量增加，隨後恢復 1,920 MiB。Mac 的 `mac-h` 在第 166 至 168 秒由 1,920 降到 1,888 MiB，記帳量從 3,806.5 降至 3,796.2 MiB，RSS 維持 3,863 MiB。複測第 152 至 172 秒，額度從 1,920 降到 1,824 MiB，記帳量從 3,692.2 降至 3,664.1 MiB，RSS 從 3,751.0 變成 3,751.6 MiB。兩輪 Mac 的程序 RSS 合計中位數相差 143.0 MiB，但初始資料狀態、背景服務和送幀速度都有差異，無法歸因於單一修改。沒有證據能把額度或記帳量下降直接換算成整機釋放的實體 RAM。

前兩輪在測試桌面或測試通訊端逐步操作選單。Mac 複測以 Vision 自動選擇，獨立 QEMU 的三層辨識則用該輪截圖離線回測。實測使用臨時 initrd 縮短開機網路檢查，播放仍須實際連網。發行映像不變。最後版本另要求空閒頁達標才允許每次回收 64 MiB，三輪正式播放區間皆為 32 MiB 步幅。

冷啟動仍有風險。1,728 MiB 的 Mac 測試曾黑畫面，1,824 MiB 的 Mac 和 1,920 MiB 的獨立 QEMU 冷啟動都曾記錄 Android 以 `LOW_MEMORY` 終止 YouTube。已初始化的副本也曾在暖機時遇到 Google Play 服務更新而重啟應用。有效取樣只代表正式播放區間。較早的探索輪次還遇到選單順序改變、影片自動降畫質、測試逾時等情況，這些資料沒有列入表格。`build/waydroid-hd16/results.json` 保留通過檢查的測量值。

### 動態記憶體

Android 16 的獨立測試在具備動態記憶體元件時使用兩顆虛擬 CPU，離線預設 1,664 MiB，連網預設 1,920 MiB。具備共享畫格通道的 Mac 測試啟動器預設兩顆虛擬 CPU 和 2,048 MiB。可用 `AGENTICOS_WAYDROID_CPUS` 覆寫核心數，原先四核心的 Mac 測試使用 `AGENTICOS_WAYDROID_CPUS=4`。原先的環境若無 `aos-memory`，保留離線 1,792 MiB、連網和 Mac 2,048 MiB 的設定。可用 `AGENTICOS_WAYDROID_MEMORY_MB` 提高啟動上限。若要固定客體額度，可在啟動環境設 `AGENTICOS_WAYDROID_DYNAMIC_MEMORY=0`，空閒頁面回報仍然保留。

主機透過匿名通訊端使用 [QEMU virtio-balloon 統計](https://www.qemu.org/docs/master/interop/virtio-balloon-stats.html)。QMP 不對外監聽。每兩秒檢查可用記憶體、換入量、配置等待和記憶體不足事件。啟動後前 80 秒保留完整上限，至少三次連續取樣有足夠餘裕後才逐步回收，間隔至少 6 秒。第一步回收 32 MiB。客體已交還頁面，接著三次檢查的可用量都至少為 704 MiB、空閒頁至少為 96 MiB、每次換入低於 1 MiB 且沒有配置等待時，下一步可回收 64 MiB。其餘符合回收條件的時段仍以 32 MiB 為單位。最多回收 512 MiB，客體額度不低於 1,536 MiB。若可用量低於 384 MiB、出現大量換入、持續配置等待、核心自行歸還頁面或統計過期，控制器要求恢復到啟動上限，並暫緩下次回收。閒置與忙碌依實際記憶體壓力判斷，不以 App 名稱分類。

若核心提供 zram，採開機時可見記憶體的一半為壓縮交換空間的容量上限，最多 1,024 MiB，實際頁面按需配置。關機前 `AOS_ZRAM_BYTES` 會列出原始資料量、壓縮量、實際佔用及峰值，單位為位元組。zram 並未增加虛擬機的記憶體上限。

`AOS_RAM` 的 `target` 是請求，`actual` 是 QEMU 回報的客體額度，`available` 是客體可用記憶體估計值，單位均為 MiB。這台 Apple Silicon 主機為 16 KiB 頁面，QEMU 有較大頁面的回收警告。客體額度降低時未觀察到等量的主機常駐用量下降。詳見 [QEMU 對大頁面回收的處理](https://github.com/qemu/qemu/blob/master/hw/virtio/virtio-balloon.c)。

主機程序的 RSS 另包含映像對映、圖形與視窗緩衝區，程序相加時也可能重複計算共用頁。比較記憶體時，請區分客體配額、壓縮頁面的實際佔用和主機合計 RSS。

### 主機記憶體和動態調整

新版測試目錄為 `build/waydroid-ram16`。測試採用同一個 Android 16 ISO、Apple M4 Pro 與空白的使用者環境。主機 QEMU 以 11.1.1 原始碼建置，保留 ARM64 的 `virt` 機型、HVF、virtio PCI、磁碟、網路、圖形、序列埠、9p、亂數和記憶體裝置。精簡版可執行檔共 6,438,656 位元組。系統安裝的通用版共 31,500,032 位元組，兩者的支援範圍不同。這次沒有縮小 Android ISO，也沒有移除已安裝的通用版。

在 Mac 上以 [Darwin 的 rusage_info_v2](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/resource.h) 取得 `ri_phys_footprint`，與 `ps` 的 RSS 分開取樣。前者為 macOS 歸於程序的記憶體量，可能受壓縮、回收及映射的記帳方式影響。後者列出程序的常駐頁面。兩者都無法單獨證明整台 Mac 實際多出了多少空閒記憶體。

主機的 `reusable` 模式僅處理 QEMU 接收的完整氣球頁面與空閒頁面回報。由 QEMU 原有邏輯確認完整性後，再檢查對齊、範圍、HVF 和匿名私有記憶體條件。符合時使用 `MADV_FREE_REUSABLE`，讓 macOS 可以重用這段記憶體，並在氣球歸還時送出 `MADV_FREE_REUSE`。其他情況和系統呼叫失敗時走原有路徑。依 [XNU 的頁面處理](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/vm/vm_map.c)，可重用的頁面仍可能留在 RAM，故不可將這個數字和 RSS 的差額當作實際釋放量。

主機測試的 `window.log` 存放 Android 序列輸出，`hardware.log` 存放加速器和 QEMU 診斷。早期測試 `native` 內的第一幀訊息被圖形程序分成兩段而逾時，該輪未通過。分流後，測試程式在關機後才合併兩份紀錄供分析，避免序列埠輸出被插斷。分析時應依各自的時間戳，合併檔案的行序不代表跨程序的時序。

在精簡裝置清單前，以相同編譯選項及同一份測試 APK 比對三組 QEMU。各輪皆閒置 120 秒，再橫向、直向切換，三次畫面均驗證 Metal 和 AVC、HEVC 硬體解碼。起點採首次提出回收請求時，終點採第一次觀察到本輪最低額度時。主機用量以 QEMU 出現為時間起點，取事件前後各一秒內的中位數。兩個時間點之間可能也有其他配置、壓縮或回收活動。

| 測試 | 客體額度變化 | 主機記錄的 QEMU 用量 | QEMU 峰值用量 | 累計 CPU 時間 |
| --- | ---: | ---: | ---: | ---: |
| 原版 `before` | 1,920 → 1,696 MiB | 3,752.8 → 3,802.0 MiB | 3,814.5 MiB | 232.57 秒 |
| 可重用頁面 `reusable` | 1,920 → 1,696 MiB | 3,412.2 → 3,159.3 MiB | 3,421.6 MiB | 182.06 秒 |
| 專用配置 `native-retest` | 1,920 → 1,632 MiB | 2,142.8 → 2,142.0 MiB | 2,154.3 MiB | 161.80 秒 |

可重用頁面這輪的主機用量降了 252.9 MiB，RSS 從 3,745.5 降到 3,694.8 MiB。切換方向後該輪未記錄到回升。實驗選項 `native` 另外使用 Apple 的 `hv_vm_allocate` 和 `hv_vm_deallocate`。在獨立的 128 MiB 驗證中，客體逐頁寫入後，主機再寫同一區域，一般匿名配置被計入約 257 MiB，專用配置約 129 MiB。專用配置主要改變映射的記帳方式，不能推算實際 RAM 因此少了一半。其 Android 額度在第 184 秒恢復到 1,920 MiB，但降額時主機的用量變化很小。因此採用已觀察到主機用量隨降額下降的 `reusable` 建置。

```sh
vm=tests/android-vm/waydroid
out="$PWD/build/waydroid-ram16"
python3 "$vm/hardware/resources.py" --footprint "$out/before" "$out/reusable" "$out/native-retest"
```

### 精簡版的回收與歸還

`final-idle` 以 Mac App 開啟測試 APK，閒置 150 秒後切換兩次方向。下表採同一程序的取樣，時間從記憶體控制器啟動算起。回收過程曾因壓力恢復額度，並在壓力消失後重新回收。

| 經過時間 | Android 實際額度 | macOS 計入 QEMU 的用量 | QEMU 常駐記憶體 RSS |
| ---: | ---: | ---: | ---: |
| 92 秒 | 1,920 MiB | 3,459.4 MiB | 3,692.9 MiB |
| 218 秒 | 1,536 MiB | 3,263.6 MiB | 3,715.5 MiB |
| 226 秒 | 1,920 MiB | 3,465.2 MiB | 3,720.1 MiB |

最低額度比啟動時少 20%。macOS 計入 QEMU 的用量在這兩次取樣間減少 195.8 MiB，RSS 則增加 22.6 MiB。第 224 秒觀察到一個取樣區間換入 29,988 KiB，控制器要求恢復上限，下一筆於第 226 秒確認已歸還。直橫切換、共用字型、圖示、Metal、AVC、HEVC 和關機檢查通過。測試結果依負載而異，並非每一輪都會降到下限。

```sh
python3 tests/android-vm/waydroid/hardware/resources.py --footprint --cycle build/waydroid-ram16/final-idle
```

### 精簡主機程式的 ISO 和影片實測

`iso-check` 以獨立 QEMU、正式 ISO 和空白測試資料啟動。整輪 76.03 秒，QEMU 累計 CPU 130.50 秒，主機合計 RSS 峰值 3.52 GiB。相同 ISO 的前次 `iso-final` 為 94.76 秒、169.86 CPU 秒、3.53 GiB。兩輪都驗證 Android 16、SystemUI、Metal、GLES 3、硬體解碼、無相機與正常關機。單次耗時包含解開 ISO、開機、安裝與關機，各階段可能受快取和背景工作影響。

使用相同的 Google Play 版 YouTube，在獨立空白環境播放同一部公開影片。下列各輪的 14 次取樣皆在播放，並記錄到 854 × 480 AVC 硬體解碼和音訊。前兩輪的 Android 額度保持 1,920 MiB。`mac-yt2` 在取樣末段附近降至 1,888 MiB，觀察到 164 次配置等待後要求恢復，在第 108 秒確認已回到 1,920 MiB。此事件的時序不足以解釋整段影片的掉幀。

| 測試 | 圖層平均 FPS | 掉幀 / 總幀 | 主機合計 RSS 峰值 | QEMU 累計 CPU |
| --- | ---: | ---: | ---: | ---: |
| 獨立 QEMU `qemu-yt` | 23.891 | 0 / 827 | 3.99 GiB | 322.44 秒 |
| Mac App `mac-yt` | 22.954 | 34 / 828 | 4.43 GiB | 254.50 秒 |
| Mac App 顯示診斷 `mac-yt2` | 22.413 | 51 / 776 | 4.43 GiB | 223.37 秒 |

`mac-yt` 的 29.97 秒視窗取樣共送出 694 幀，平均 23.16 FPS，間隔的第 95 百分位為 72.37 毫秒。另以臨時映像在播放開始前擷取顯示狀態，確認使用 `drm_minigbm`。主畫面為 1024 × 768，同步率約 60 Hz，繪製率約 30 fps。AgenticOS 的 540 × 960 虛擬顯示器則回報 60 Hz。這些值和視窗實際送出幀率分別量測。這兩輪 Mac 測試仍會掉幀，作為下列更新率測試的對照。

完整資料見 `build/waydroid-ram16/results.json` 與各測試的同名紀錄。原始 ISO、主機程式和測試 APK 保留在目錄內。啟動器不含播放診斷或測試帳號。

### Mac 視窗的動態更新率

本次 Android 16 的主畫面只有一個硬體顯示模式。支援的同步率為 59.999382 Hz，原始的最低和最高更新率設定皆為 59。測試 `mac-yt3` 只在臨時環境將最低更新率改為 60.0，主畫面回報的繪製率由 29.999691 變為 59.999382，影片圖層回報的週期由 33,333,676 改為 16,666,838 奈秒。相對於 `mac-yt2`，這輪 QEMU 累計 CPU 時間從 223.37 增至 248.60 秒，影片圖層掉幀從 51 降到 0。兩次執行的開機和串流時序有差異。

視窗程式 `Window.java` 對所有套件共用同一套判斷。只有新版通訊協定、Android API 36 以上、主顯示器只有一種模式，且同步率比最近整數稍低、相差小於 0.01 Hz 時才考慮調整。若 1.5 秒內送出 20 張變動畫面，又確認最低和最高設定都等於該模式去掉小數後的值，暫時將 Android 使用者 0 的最低更新率設為最接近的整數。其他設定組合維持原狀。連續五秒未再達到門檻，或視窗正常關閉時，讀回設定，只有仍為本程式寫入的值才還原。工作執行緒隨之結束，閒置期間不輪詢。

依 [Android 影格速率說明](https://developer.android.com/media/optimize/performance/frame-rate)，應用程式提出的幀率要求不保證螢幕採用，因此測試另讀取實際週期。這項設定會寫入該測試環境的 Android 系統設定。若主機強制中止虛擬機或 Android 設定服務失效，可能來不及還原。若使用者原先自行指定的數字剛好和這組預設值相同，程式無法辨識其來源。這次只在空白測試環境驗證，未改寫既有的帳號環境。獨立 QEMU 的全畫面測試不建立這個虛擬視窗。

| Mac 測試 | 圖層 FPS | 掉幀 / 總幀 | 視窗幀間隔第 95 百分位 | QEMU 累計 CPU |
| --- | ---: | ---: | ---: | ---: |
| 臨時指定最低更新率 `mac-yt3` | 23.924 | 0 / 827 | 60.81 毫秒 | 248.60 秒 |
| 繪圖執行緒調整 `mac-yt4` | 23.936 | 0 / 835 | 60.87 毫秒 | 247.05 秒 |
| 背景調整、暫停十秒 `mac-yt5` | 24.025 | 0 / 853 | 61.37 毫秒 | 286.63 秒 |
| 背景調整、暫停十五秒 `mac-yt6` | 23.923 | 0 / 827 | 61.62 毫秒 | 231.54 秒 |

在 `mac-yt4` 初次切換時，前後兩個送出時間相隔 484.34 毫秒。這段在正式播放取樣之前。後續建置將設定服務的讀寫移到獨立工作執行緒。`mac-yt5` 首次確認更新率時，前後畫格相隔 76.92 毫秒。由於啟動中畫面內容和時序不同，兩個時間差不能單獨用來推算設定服務的執行時間。

`mac-yt5` 在擷取影片圖層統計後送出暫停指令。接下來的五秒多仍送出 143 張變動畫格，十秒時媒體已暫停，系統最低更新率仍為 60.0，關窗時才確認還原為 59。這輪的閒置檢查未通過。後續同一套程式改為觀察十五秒，保留原來的五秒無持續變化條件。含暫停的測試會延後關機，不宜直接和無暫停測試比較整輪 CPU 時間。

`mac-yt6` 確認同一實作在視窗仍開啟時還原設定。媒體回報已暫停，最低更新率從 60.0 回到 59，十五秒時再次讀回為 59。播放中 14 筆圖層更新週期都為 16,666,838 奈秒，硬體解碼 854 × 480 AVC 並有音訊，Android 額度保持 1,920 MiB。28.97 秒取樣內視窗送出 711 幀，最長間隔為 77.89 毫秒。圖層沒有記錄掉幀，仍有幀間隔不均。啟動階段的更新率切換與開啟影片連結重疊，相鄰畫格相隔 1,197.40 毫秒，未能確認啟動停頓縮短。

```sh
vm=tests/android-vm/waydroid
out="$PWD/build/waydroid-ram16"
python3 "$vm/hardware/analyze.py" --refresh-cycle "$out/mac-yt4" "$out/mac-yt6"
```

### 前版動態調整實測

`build/waydroid-perf16/mac-idle` 在 Mac App 啟動測試程式，閒置 120 秒後切到橫式再回直式。下表採 QEMU 回報的實際額度。主機 RSS 以量測程式首次看到 QEMU 的時間對齊，列出附近 1.5 秒內取樣的中位數，為近似值。完整紀錄見同層的 `results.json` 與 `mac-idle.json`。

| 控制器經過時間 | Android 額度 | Mac 上 QEMU 的 RSS | 事件 |
| ---: | ---: | ---: | --- |
| 96 秒 | 1,920 MiB | 3,778 MiB | 首次請求回收 |
| 124 秒 | 1,792 MiB | 3,780 MiB | 第一段下降 128 MiB |
| 132 秒 | 1,920 MiB | 3,847 MiB | 第 130 秒偵測到壓力，下一筆確認恢復 |
| 150 秒 | 1,920 MiB | 3,847 MiB | 再次開始回收 |
| 194 秒 | 1,664 MiB | 3,848 MiB | 第二段下降 256 MiB |
| 200 秒 | 1,920 MiB | 3,858 MiB | 切換方向後第 198 秒請求歸還，下一筆確認恢復 |

兩次循環均有回收、降低、歸還和回升的記錄。第二段客體額度少了 256 MiB，但主機 QEMU 的 RSS 沒有相應下降。這台 Mac 上尚未確認動態調整可以讓其他主機程式立即多用 256 MiB。控制器本身的 RSS 峰值約 15.7 MiB。三次顯示方向都通過 Metal 畫面與 AVC、HEVC 硬體解碼檢查，測試後 QEMU 正常退出。

## 即時編譯、字型與硬體解碼

前一輪使用 `build/waydroid-perf16`，保留 `build/waydroid-opt16` 供對照。所有測試均使用獨立空白環境。

`Waydroid-Android16-ARM64.iso` 為 1,202,558,976 位元組，SHA-256 為 `29c6bed5af1edfc6a07b4f6f360cebec8627d96f5017e54c761233a4456d2e4c`。檔案長度與前版相同。本機將前版 ISO 複製為獨立的 APFS 複本，依 64 KiB 比對後只改寫 5,701,632 位元組，再與完整重建版本比對 SHA-256。移至其他卷宗時仍要預留整份 ISO 的空間。

- 建置 Android 16 時依鍵名合併系統屬性，移除舊版的 `-Xint` 並啟用 ART 即時編譯，維持 `usejitprofiles=false`。Android 13 的原始設定不變。實驗映像的 `dumpsys meminfo -d system_server` 可查到 ZygoteJIT 與 AppJIT 已使用記憶體。
- Mac 建立新桌面時優先以 APFS 寫入時複製安裝字型。兩邊檔案的權限與後續寫入互相獨立。若檔案系統不支援，便逐檔複製。兩條路徑都以 256 KiB 分段檢查 SHA-256。206 個一般檔案的 APFS 複製識別碼逐一與來源相符，共用來源長度為 85,700,868 位元組，另有兩個別名。這是可共用的檔案內容大小，未扣除目錄和檔案系統中繼資料。
- VideoToolbox 將唯讀鎖定的 NV12 亮度與色度平面分批送入原有通道，跳過每列填充。主機少保留一份畫格，854 × 480 時為 614,880 位元組，1920 × 1080 時為 3,110,400 位元組。傳輸長度和客體端的複製不變。測試涵蓋連續與不同步幅的平面、部分寫入、無效來源及批次邊界。

以舊版和新版 Mac App 各自的 `prepare_desktop` 在獨立 Python 程序交錯建立三組空白桌面，均核對 208 個字型項目。程序最大 RSS 的中位數從 57.19 降至 23.48 MiB，初始化時間中位數從 0.543 降至 0.460 秒。這一段不含 QEMU、開機與影片播放。原始數據見 `font-memory.txt` 及 `font-check.txt`。

同一台主機以三顆虛擬 CPU 執行相同的離線測試。下列單輪數據含安裝、圖形、解碼及關機。測試階段僅調整 Android 設定、診斷輸出及記憶體上限，保留原主機解碼程式。

| 測試 | 開機上限 | 整輪耗時 | QEMU 累計 CPU | 測試 App 冷啟動 | 主機合計 RSS 峰值 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 原設定 `control` | 1,664 MiB | 86.17 秒 | 218.18 秒 | 1,032 毫秒 | 3.50 GiB |
| 啟用即時編譯 `jit` | 1,664 MiB | 71.40 秒 | 138.95 秒 | 449 毫秒 | 3.52 GiB |
| 減少開機額度 `jit1600` | 1,600 MiB | 74.75 秒 | 148.67 秒 | 546 毫秒 | 3.43 GiB |

在開啟即時編譯的兩輪中，1,600 MiB 比 1,664 MiB 的主機合計 RSS 峰值低約 92 MiB，整輪慢了 3.35 秒。控制器各區間累計換入量分別為 1,042.4 和 843.7 MiB。配置等待總數分別為 2,671 和 3,287 次，兩輪都曾有壓力。考量速度與換入量，保留 1,664 MiB 的離線開機上限，連網和 Mac 視窗維持 1,920 MiB，由控制器在餘裕足夠時下調。

最後使用新版主機解碼程式和正式 ISO 重跑 `iso-final`，包含解開 ISO，整輪 94.76 秒，QEMU 累計 CPU 時間 169.86 秒，主機合計 RSS 峰值 3.53 GiB。Android 16、SystemUI、GLES 3、Metal、AVC、HEVC、截圖、無相機與正常關機檢查均通過。前一版 ISO 同項測試為 99.39 秒、234.06 CPU 秒與 3.54 GiB。

### Google Play 版 YouTube

四個分割 APK 均核對過套件名稱、簽章及版本碼 1561322576。使用空白資料播放同一部公開影片，以下兩輪均為 AVC 硬體解碼 854 × 480，14 次取樣都在播放並有音訊。圖層統計期間與視窗取樣區間各自計算。

| 測試 | 影片圖層 FPS | 掉幀數 / 圖層總幀數 | 主機合計 RSS 峰值 | QEMU 累計 CPU | 整輪耗時 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 獨立 QEMU `qemu-yt` | 23.993 | 2 / 833 | 4.04 GiB | 316.04 秒 | 140.20 秒 |
| Mac App `mac-yt3` | 22.800 | 41 / 807 | 4.51 GiB | 260.29 秒 | 143.53 秒 |

相較前版同解析度的 `qemu-final-yt`、`mac-final-yt`，QEMU 累計 CPU 時間分別少了 54.83 秒和 80.67 秒，主機合計 RSS 峰值卻分別多了約 109 MiB 和 91 MiB。Mac 視窗在 30.10 秒內收到 694 幀，平均 23.06 FPS，間隔第 95 百分位為 72.07 毫秒，最大 91.21 毫秒。仍有掉幀，未證實播放更順暢。網路、啟動時間與背景服務都可能影響單輪數據。

保留另外兩輪結果。`mac-yt` 自動選用 640 × 360，無法等解析度比較。`mac-yt2` 雖已解碼 859 幀，但 Mac 視窗停在啟動畫面，判定失敗。測試腳本現在會等候啟動畫面消失及應用圖層出現，再送出影片連結。`mac-yt3` 的播放取樣、截圖和視窗時間戳均確認畫面持續更新。這項變更僅影響測試時序，尚未驗證使用者在啟動畫面期間開啟外部連結的行為。

## 前一版的磁碟與畫面傳輸量

- Android 16 的 system、vendor 唯讀分區改以 128 KiB 區塊壓縮。每個分區通過 `qemu-img check` 並比對完整虛擬磁碟內容。新建的空白 ext4 稀疏檔案只延後初始化日誌，保留日誌、原有 4 GiB 容量和既有設定檔。本機以 `du -k` 測得實際配置從 68,944 KiB 降至 3,424 KiB。安裝 App 仍會用到額外空間。
- GLES 呈現時，主機將連續同色像素無損編碼，其他像素可直接複製。每一幀獨立，壓縮緩衝區上限為 512 KiB。壓縮後若超過原大小的四分之三或任一端為舊版，就走原始 RGBA 路徑。客體依尺寸重用紋理。這段最佳化沒有移除 GPU 的讀回或 SurfaceFlinger 的合成。
- `AOS_PRESENT` 只統計已結束工作階段的 GLES 呈現資料，沒有計入 VideoToolbox 的影像、視窗通道與網路串流。實際效益受畫面內容影響。測試使用連續色塊、雜訊、混合像素及不完整的封包，並逐位元比對解壓結果。

前一版位於 `build/waydroid-opt16`。ISO 為 `Waydroid-Android16-ARM64.iso`，共 1,202,558,976 位元組，較初版少 20,015,104 位元組。SHA-256 為 `9263959e798a751b2bace782dccd450c2637ee66fbfce315f9e7d7da2eb69de2`。Mac 版使用同目錄下的 `mac/apple-app/Waydroid.command`，沿用獨立的測試資料目錄。

同一台 Apple M4 Pro 重新執行離線測試，以下數值為單次執行，用於比較不同配置。整輪耗時包含開機、安裝、圖形及解碼檢查和關機。測試過程未登入任何帳號。

| 測試 | 客體啟動額度 | 主機合計 RSS 峰值 | 整輪耗時 | QEMU 累計 CPU 時間 |
| --- | ---: | ---: | ---: | ---: |
| 原版 `baseline` | 1,792 MiB | 3.70 GiB | 93.99 秒 | 239.77 秒 |
| 加大 zram 與壓縮區塊 `memory1536` | 1,536 MiB | 3.21 GiB | 118.56 秒 | 262.78 秒 |
| 加上 GLES 傳輸改善 `packed1664` | 1,664 MiB | 3.48 GiB | 83.34 秒 | 205.53 秒 |

上述三組是固定額度測試。Android 16 配備新版的主機程式才有動態控制。各輪的開機與背景服務有自然變動，無法將單輪差異單獨歸因於某項變更。

### 動態模式的測量方式

`adaptive-mac` 使用 120 秒的閒置區間後切換兩次方向。第一次確認客體由 1,920 降到 1,888 MiB，因配置等待回到 1,920 MiB。接著客體分六次降到 1,728 MiB。第二段最後的歸還請求出現在關窗附近，關機前沒有下一筆實際額度紀錄。兩次切換後的比例正確，三次 AVC、HEVC 各解碼 12 幀。控制程序 RSS 峰值約 15.8 MiB，量測腳本將它計入總用量。第二段的 QEMU RSS 約 3,733 MiB，未見同步減少。

主機圖形程序改用獨立的匿名記憶體對映回讀大型畫格。保留至少 1 MiB 緩衝區且通道五秒沒有新指令時，回收回讀區與收送暫存資料。GL context 及應用程式紋理保留。單獨建立 1,920 × 1,080 的 Metal 測試表面，圖形程序 RSS 從 35,360 KiB 降到 27,248 KiB。再次提交的畫格與原始像素完全相同。這項數據只涵蓋一個圖形程序。

以下命令核對主機緩衝區釋放、非同步記憶體額度、視窗方向與無損傳輸。第一次測試後再執行時，請使用不同的輸出名稱。

```sh
vm=tests/android-vm/waydroid
out="$PWD/build/waydroid-ram16"
python3 -m unittest discover -s "$vm" -p 'test_*.py'
xcrun clang++ -std=c++17 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined \
  "$vm/hardware/present.cpp" -o "$out/test-present"
"$out/test-present"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined \
  "$vm/hardware/video_planes.cpp" -o "$out/test-video-planes"
"$out/test-video-planes"
python3 "$vm/hardware/idle.py" "$out/bin"
python3 "$vm/measure.py" "$out/idle-check.json" python3 \
  "$out/mac/apple-app/Scripts/waydroid-smoke.py" --hardware --idle-seconds 150 \
  "$out/idle-check" "$out/Probe.apk"
python3 "$vm/hardware/verify.py" --android16 "$out/idle-check"
python3 "$vm/hardware/resources.py" --footprint --cycle "$out/idle-check"
```

`--cycle` 只在紀錄中同時出現回收、實際降低、歸還及實際恢復時通過。若客體持續忙碌或尚未恢復額度，應重新檢查取樣時間與壓力，不能只用目標值推算實際變化。

### 同一影片的前後對照

比較同一版 Google Play YouTube，使用獨立的空白環境。四輪均完成 14 次播放中取樣，VideoToolbox 回報 AVC 硬解並有音訊輸出。下表為 SurfaceFlinger 影片圖層統計，主機 RSS 合計包含 QEMU、加速程序、控制器與測試中的 Mac App。初版和新版測試目錄分別是 `build/waydroid-android16` 及 `build/waydroid-opt16`。

| 執行方式 | 測試目錄 | 解析度 | 主機 RSS 峰值 | QEMU CPU 秒數 | 影片 FPS | 掉幀 |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 獨立 QEMU 初版 | `yt16d` | 854 × 480 | 4.09 GiB | 401.26 | 24.098 | 0 |
| 獨立 QEMU 新版 | `qemu-final-yt` | 854 × 480 | 3.94 GiB | 370.87 | 24.063 | 2 |
| Mac App 初版 | `mac-yt16d` | 854 × 480 | 4.58 GiB | 356.32 | 23.238 | 34 |
| Mac App 新版 | `mac-final-yt` | 854 × 480 | 4.42 GiB | 340.96 | 23.102 | 37 |

獨立 QEMU 的主機合計 RSS 峰值少了約 162 MiB，累計 CPU 時間少了 30.39 秒。影片圖層從零掉幀變為掉 2 幀。部分記憶體回收發生在播放取樣後，因此不能把測試期間最低的客體額度當成穩定播放所需的容量。

Mac 新版在 32.93 秒的取樣範圍內收到 769 幀，平均 23.35 FPS，間隔第 95 百分位為 70.54 毫秒，最大 74.57 毫秒。RSS 峰值比初版低約 158 MiB，但影片圖層仍有掉幀，這輪無法證明播放更順暢。已撤回改動視窗送幀時機的實驗，該實驗在 480p 時掉了 42 幀。不同測試的網路及背景活動可能有差異。

`iso-final` 以 1,664 MiB 直接從 ISO 測試，主機合計 RSS 峰值約 3.54 GiB。通過 Android 16、SystemUI、GLES 3.0、Metal、AVC、HEVC、像素比對和關機檢查。含 ISO 讀取與校驗的完整測試花了 99.39 秒，不宜與直接掛載分區的時間比較。測得 434 幀 GLES 呈現資料從 1,097,917,504 位元組減至 15,823,920 位元組。實際 Mac 播放測試的 GLES 呈現資料減幅為 95.35%，未包含獨立的視訊資料通道。

## 2026 年 12 月 23 日 Apple M4 Pro 初版實測

測試 ISO 共 1,222,574,080 位元組，約 1,165.94 MiB。SHA-256 為 `4a8b253038068f32cdd49342754f2344361a0619ab5876db0c4c0075752743b3`。Mac 與 ISO 內的五個開機檔案逐一比對相符。

| 測試目錄 | 結果 |
| --- | --- |
| `final-check` | 獨立 QEMU 以 1,792 MiB 啟動。API 36、繁中、無相機、SystemUI、GLES 3.0、AVC 和 HEVC 通過。媒體服務的 PID 維持 299。主機程序合計 RSS 峰值約 3.67 GiB。 |
| `mac-rotate` | 螢幕方向經兩次切換，三張桌面截圖均符合目標比例，三次 AVC、HEVC 都硬解 12 幀。關窗後 QEMU 正常退出。 |
| `yt16c` | 1,792 MiB 搭配壓縮交換空間仍不足以穩定播放 YouTube。Android 記錄低記憶體終止，第四次取樣時已回到桌面。 |
| `yt16d` | 獨立 QEMU 以 2,048 MiB 連網。33.73 秒內共 14 次取樣均為播放中。影片圖層共 940 幀，平均 24.098 FPS，掉 0 幀。整次測試 AVC 硬解 1,366 幀，主機程序合計 RSS 峰值約 4.09 GiB。 |
| `mac-yt16c` | 2,048 MiB 的 Mac App 在 32.06 秒內送出 737 幀，平均 22.99 FPS，最長間隔 84.48 毫秒。影片圖層統計為 22.894 FPS，掉 42 幀。關機前 zram 的原始資料約 483.4 MiB，實際占用約 83.0 MiB。 |
| `mac-yt16d` | 最新視窗版本的影片圖層共 926 幀，平均 23.238 FPS，掉 34 幀。33.96 秒內桌面收到 796 幀，平均 23.44 FPS。幀間隔第 95 百分位為 70.51 毫秒，最長 76.30 毫秒。主機程序合計 RSS 峰值約 4.58 GiB，關機前約 484 MiB 的交換資料實際占用 88 MiB。 |

使用 Google Play 版 YouTube 的四個分包，版本碼 1561322576。影片為 [Big Buck Bunny](https://www.youtube.com/watch?v=YE7VzlLtp-4)，測到的 AVC 解析度為 854 × 480。這些數字只代表短時間播放，沒有驗證長時間穩定性、高解析度或音畫同步。

## 重跑檢查

需要 Apple Silicon、QEMU、e2fsprogs、ffmpeg、Android SDK 36、Python 3 和本機含 Metal 後端的 ANGLE。主機程式從 `bin/angle-dir` 找到函式庫。每次測試請使用新的輸出目錄。

```sh
export PATH="$PWD/build/waydroid-tools:$ANDROID_HOME/build-tools/36.0.0:$PATH"
base="$PWD/build/waydroid-efficiency16"
export AGENTICOS_WAYDROID_HW="$base/bin"
iso="$base/media/Waydroid-Android16-ARM64.iso"
vm=tests/android-vm/waydroid
(cd "$base/media" && shasum -a 256 -c Waydroid-Android16-ARM64.iso.sha256)
python3 "$vm/measure.py" "$base/recheck.json" "$vm/run.sh" \
  --android16 --compact "$iso" --apps "$base/recheck" "$base/Probe.apk"
python3 "$vm/hardware/verify.py" --android16 "$base/recheck"
```

核對 Android 版本、SystemUI 程序與 Metal 通道、GLES 紋理讀回、影片顏色、各 12 張 AVC 和 HEVC、媒體服務持續運作，以及無相機與正常關機。只有安裝成功或程序位於前景仍不足以通過。

Mac 端使用獨立的應用程式目錄與空白測試桌面。依序檢查 540 × 960、960 × 540、540 × 960 三個畫面，再關閉視窗。

```sh
python3 "$PWD/build/waydroid-3d16/mac/apple-app/Scripts/waydroid-smoke.py" --hardware "$base/mac-recheck" "$base/Probe.apk"
python3 "$vm/hardware/verify.py" --android16 "$base/mac-recheck"
```

唯有隔離的播放測試才用 `hardware/playback.py` 建立暫時 initrd，停用首次設定精靈並拒絕 YouTube 通知。此設定不寫入發行 ISO。測試使用既有 Google Play 版分包與未登入的公開影片。在播放開始後每隔約兩秒擷取一次資料，合計 14 次。以 `hardware/analyze.py` 比對同一個影片圖層、解碼、音訊和關機紀錄。SurfaceFlinger 的 `timestats` 涵蓋整段統計期間，和 14 次取樣的時間範圍不同。若只有圖層彙總，無法推算逐幀間隔。Mac 視窗傳送時間另計，無法代表實體螢幕刷新率。

建立暫時測試 initrd 時，`hardware/playback.py --pause-window` 在 Mac 播放測試結束後加入暫停和更新率讀回。獨立 QEMU 不會執行這段視窗檢查。測試時只將臨時 initrd 用於隔離的 Mac 測試資料夾，結束時換回原檔。輸出資料夾可用 `hardware/analyze.py --refresh-cycle` 確認調整區間、14 次實際週期與還原時序。

### 重跑 1080p60 檢查

使用未登入的隔離桌面和測試映像。先把 `build/waydroid-frames16/mac` 複製到獨立目錄，確認複本的 `runtime/profiles` 為空。這套指令從空白資料開始，不會沿用前述實測用的初始化副本。下列 `mac` 指向該複本，`work` 為新建的絕對路徑目錄，`yt` 指向 Google Play 安裝的 YouTube 21.50.522 ARM64 完整分包。使用前一節的工具路徑。

```sh
vm="$PWD/tests/android-vm/waydroid"
runtime="$mac/build/waydroid-apps/runtime"
export AGENTICOS_VIDEO_TRACE=1 AGENTICOS_BALLOON_TRACE=1
export AGENTICOS_WAYDROID_HW="$PWD/build/waydroid-frames16/bin"
swiftc "$vm/hardware/quality.swift" -o "$work/quality"
cp -cR "$runtime/compact" "$work/compact"
python3 "$vm/hardware/playback.py" --full-hd "$runtime/compact/initrd.gz" "$work/compact/initrd.gz"
(
  set -e
  cp "$runtime/compact/initrd.gz" "$work/original.gz"
  trap 'cp "$work/original.gz" "$runtime/compact/initrd.gz"' EXIT
  cp "$work/compact/initrd.gz" "$runtime/compact/initrd.gz"
  python3 "$vm/measure.py" "$work/mac-test.json" python3 "$mac/apple-app/Scripts/waydroid-smoke.py" \
    --online --playback --quality-reader "$work/quality" "$work/mac-test" "$yt"
  python3 "$vm/hardware/analyze.py" --size 1920x1080 "$work/mac-test"
)
```

確認 Mac 的檢查完成、測試版已關機後，再獨立執行 QEMU。

```sh
AGENTICOS_TEST_QUALITY_READER="$work/quality" python3 "$vm/measure.py" "$work/qemu-test.json" \
  "$vm/run.sh" --android16 --compact "$work/compact" --online --apps "$work/qemu-test" "$yt"
python3 "$vm/hardware/analyze.py" --size 1920x1080 "$work/qemu-test"
```

測試使用繁中介面。Mac 以 Vision 在隔離桌面的截圖中辨識畫質選單、進階和 1080p60。獨立 QEMU 使用一次性通訊端依序傳送三層選單截圖。兩者都要求 1080p60 和 720p60 出現在同一欄。串流未就緒、介面版本不同或出現廣告時可能無法選到指定畫質。只有分析器確認整段取樣的硬解尺寸、畫格計數、音訊紀錄、14 次播放狀態、主機取樣和正常關機才採計。測試通過僅表示取樣有效，流暢度仍要看圖層與視窗統計。

## 建置 Apple Silicon 專用 QEMU

建置腳本使用 [QEMU 官方原始碼](https://download.qemu.org/qemu-11.1.1.tar.xz)，校驗碼固定在 `linux/waydroid/hardware/hvf/build.sh`。需要 Xcode 命令列工具、Homebrew、Python 3.14、Ninja、pkg-config、glib、pixman、libslirp、dtc 與 zstd。建置在新目錄完成，不會修改系統 QEMU。若不安裝專用執行檔，原有的 QEMU 啟動方式仍可使用。

```sh
out="$PWD/build/hvf-rebuild"
mkdir -p "$out/wheels"
curl -fL https://download.qemu.org/qemu-11.1.1.tar.xz -o "$out/qemu-11.1.1.tar.xz"
python3.14 -m pip download --only-binary :all: --no-deps -d "$out/wheels" pip setuptools
linux/waydroid/hardware/hvf/build.sh "$out/qemu-11.1.1.tar.xz" "$out/wheels" "$out/bin" native
```

將產生的 `qemu-system-aarch64` 與 `COPYING.qemu` 放到新版 `AGENTICOS_WAYDROID_HW` 指向的加速套件目錄。Android 16 命令列測試和新建的 Mac 精簡版環境會優先使用這份程式。保留 `qemu-img` 處理資料分區。已在使用的桌面和磁碟不會自動切換。此建置只適用於支援 HVF 的 Apple Silicon 主機。

## 從來源重建

使用獨立建置目錄，設定 `WAYDROID_ZIP` 為上述社群映像的 ZIP，`AGENTICOS_ANDROID16_MEDIA_SYSTEM` 為已校驗的官方 64 位元 system.img。Linux 核心、模組和根分區的準備方式見 [ARM64 執行映像](waydroid-slim.md)。另需 Android NDK 27.2、Xcode 命令列工具及 JDK 17。首次建置從 AOSP 下載標頭。

```sh
out="$PWD/build/android16-rebuild"
mkdir -p "$out"
export AGENTICOS_ANDROID16_MEDIA_SYSTEM
python3 scripts/android/build-waydroid-slim.py --arch arm64 --android16 "$WAYDROID_ZIP" --output "$out/images"
linux/waydroid/hardware/build.sh "$out/images" "$out/hw" "$AGENTICOS_ANGLE_DIR" --android16
python3 linux/waydroid/compact.py build/waydroid-source "$out/runtime" \
  --android "$out/images" --hardware "$out/hw/bin"
python3 scripts/android/pack-waydroid.py archive "$out/runtime" "$out/Android16.iso"
tests/android-vm/waydroid/hardware/build.sh "$out" 3
```

只有圖形驗證時，可省略媒體來源，使用空白的建置目錄，建置測試 APK 時加上 `3 --graphics-only`，驗證時加上 `--android16 --graphics-only`。此模式不驗證影音。
