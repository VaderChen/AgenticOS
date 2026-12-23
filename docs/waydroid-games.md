# Android 16 遊戲實測

## 啟動

在這台 Apple Silicon Mac 執行 `build/waydroid-games16/mac/apple-app/Waydroid.command`。選擇「Android 16 遊戲」桌面上的遊戲圖示。Unciv 建議按標題列的旋轉鍵切到橫式。地牢遊戲若跳出 Google Play 遊戲個人資料視窗，可按取消繼續單機遊戲。這輪沒有建立玩家檔案、購買內容或啟用雲端存檔。

此環境由原有 Android 16 登入資料的副本建立。磁碟採獨立的稀疏 qcow2，虛擬容量 7 GiB，建立時實際配置 2.94 GiB。已用 `qemu-img check` 檢查，並以 `qemu-img compare` 確認內容和完成安裝的資料相同。原環境、原映像及 ISO 保持不變。這是有帳號狀態的本機測試環境，請勿散布，移動資料夾會改變桌面識別路徑。

## 安裝與測量方法

2026-12-23 使用 Apple M4 Pro 的 AgenticOS Mac App，在 Google Play 商店逐一安裝三款免費遊戲。Android 套件管理器回報三者均由 `com.android.vending` 安裝，桌面目錄由 8 個圖示增至 11 個。版本代碼以此次實際安裝結果為準。

| 遊戲 | Android 套件 | 版本代碼 |
| --- | --- | ---: |
| [Simon Tatham’s Puzzles](https://play.google.com/store/apps/details?id=name.boyle.chris.sgtpuzzles) | `name.boyle.chris.sgtpuzzles` | 149 |
| [Shattered Pixel Dungeon](https://play.google.com/store/apps/details?id=com.shatteredpixel.shatteredpixeldungeon) | `com.shatteredpixel.shatteredpixeldungeon` | 937 |
| [Unciv](https://play.google.com/store/apps/details?id=com.unciv.app) | `com.unciv.app` | 1293 |

效能測試使用可丟棄的資料副本，關閉客體網路以隔離商店背景工作。交付版預設連網。測量範圍為 Mac App 內的 ARM64 QEMU／HVF、4 個虛擬核心、1920 MiB 起始客體記憶體、1280 × 720 桌面和 540 × 960 或 960 × 540 的 Android 視窗。未測獨立 QEMU、x64、長時間遊玩或多人連線。

CPU 是 Mac App、QEMU、圖形、音訊、影片及輔助程序在取樣期間的累計 CPU 秒數除以經過秒數，100% 代表一個核心。記憶體取 macOS 對 QEMU 的 physical footprint 中位數，包含虛擬化相關開銷，與客體記憶體上限不同。合計 RSS 另列在結果檔，不能與 footprint 加總。不同時段的主機負載與 Android 開機背景工作會影響數據。

## 共用改動

- GLES 2 同時使用客體頂點陣列與 GPU 索引緩衝時，依實際索引與偏移更新頂點。每個繪圖環境最多保存 4 MiB 的索引內容，重用暫存緩衝物件。ES 3 使用原本的 VAO 狀態。
- Metal 端以 16 KiB 暫存接收短指令，保留未讀資料。客體非阻塞 virtio 通道只在讀寫無法前進時等候。
- 只在遊戲環境關閉動態桌布。桌面仍以 Metal 共享靜態主題，在主題或尺寸改變時更新。可在桌布設定重新開啟動畫。其他環境沿用原設定。
- 記憶體回收先觀察 80 秒，確認已回收至少 64 MiB，且連續三筆可用量至少 704 MiB、空閒至少 48 MiB、每筆換入少於 512 KiB 時，可將原本 32 MiB 的步幅提高到 48 MiB。更充裕時保留既有 64 MiB 步幅。遇到壓力或統計失效就恢復上限。
- 測試版封裝前先核對兩份客體程式的 AArch64 ELF 格式。前一次誤用同名的 Mac 主機服務，導致桌面無法啟動 Android。換回原 Linux 服務後重新封裝並完成驗證。

## 操作結果

每個操作區間約 16 秒。取樣時要求 Google Play 安裝紀錄、同一前景程序、連續的主機取樣、有效的視窗畫格、桌面計數和正常關機。Puzzles 與 Unciv 在操作間會停下來，以下回應時間量測桌面消費指令後到首次觀察到新送幀的間隔，包含輪詢誤差。這不能代表實體螢幕的觸控延遲。

| 遊戲與批次 | 更新次數／操作數 | 回應中位／P95 毫秒 | CPU | QEMU 實體記帳 MiB |
| --- | ---: | ---: | ---: | ---: |
| Puzzles 舊版第一輪 | 24／24 | 75.2／105.4 | 60.0% | 3702.3 |
| Puzzles 新版第一輪 | 24／24 | 69.5／115.9 | 54.8% | 3691.3 |
| Puzzles 舊版暖機後 | 24／24 | 69.2／102.3 | 55.4% | 3641.7 |
| Puzzles 新版暖機後 | 24／24 | 78.2／106.5 | 52.4% | 3621.8 |
| Unciv 舊版 | 22／22 | 76.6／118.2 | 61.7% | 3605.8 |
| Unciv 新版 | 22／22 | 70.2／105.2 | 31.9% | 3611.1 |

- Puzzles 在 Net 棋盤每 670 毫秒轉動一格，批次 `puzzles1` 與 `puzzles4` 的兩輪分別約在啟動後 58、95 秒開始。各輪座標相同，棋盤隨機生成。暖機後 CPU 減少 3 個百分點，實體記帳減少 19.9 MiB，回應中位數增加 9.0 毫秒。
- Unciv 在同一局希臘地圖中，每 720 毫秒交替選取移民與勇士。批次 `mapA` 與 `mapB` 均約在第 133 秒開始比較。CPU 降低約 48%，實體記帳增加 5.3 MiB。新版同一輪從第 60 秒到第 133 秒的兩段操作，記憶體中位數由 3731.5 降至 3611.1 MiB。暖機前後的差額不能當作版本改進幅度。
- 只關閉桌布動畫時，Puzzles 的 CPU 在 `puzzles3` 暖機後仍達 82.4%。在靜態模式沿用共享圖層後才降至 52.4%。`puzzles4`、`mapB` 與 `dungeon5` 的桌布共享計數各為 1。

### Shattered Pixel Dungeon

原版出現錯圖和旋轉崩潰，無法取得同等移動測試。早期修正後也有一次在 Play 遊戲視窗出現前後程序終止，原因尚未確認，該次重開的數據未列入比較。下表的起點為已修正 GLES、關閉桌布動畫、尚未保留 Metal 靜態圖層的中間版。地圖隨機生成，兩版本優先比較相同操作節奏，不能視為完全相同的場景。

| 批次 | 動作 | 視窗 fps | 桌面 fps | 送幀間隔 P95 毫秒 | 超過 100 毫秒 | CPU | QEMU 實體記帳 MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `dungeon4` 中間版 | 旋轉後移動 18 次 | 19.87 | 17.16 | 113.2 | 45 | 192.3% | 3667.9 |
| `dungeon5` 新版 | 旋轉前移動 18 次 | 25.77 | 26.98 | 68.0 | 4 | 134.7% | 3686.9 |
| `dungeon5` 新版 | 旋轉後移動 18 次 | 43.90 | 45.28 | 50.9 | 0 | 177.4% | 3618.0 |
| `dungeon5` 新版 | 連續移動 36 次 | 58.55 | 58.88 | 19.1 | 0 | 199.3% | 3578.8 |

18 次操作間隔 840 毫秒，36 次間隔 420 毫秒。實測有角色移動、動畫與音訊，旋轉後能繼續玩。連續移動的最長送幀間隔 52.8 毫秒，CPU 約佔兩個核心。旋轉前仍有四次較長停頓，尚無全程穩定 60 fps 的證據。桌面 fps 由 Mac 的 Metal 呈現計數算出，包括其他桌面更新。

## 複核

`build/waydroid-games16/results.json` 保留各段指標及每個程序的 CPU。原始資料留在同目錄各批次內。下列命令讀取這次量測，無須啟動 Android。

```sh
base=build/waydroid-games16
tests=tests/android-vm/waydroid
python3 "$tests/hardware/gameplay.py" warm "$base/puzzles1" "$base/puzzles4"
python3 "$tests/hardware/gameplay.py" map "$base/mapA" "$base/mapB"
python3 "$tests/hardware/gameplay.py" walk "$base/dungeon4" "$base/dungeon5"
python3 "$tests/hardware/gameplay.py" run "$base/dungeon5"
python3 "$tests/hardware/verify.py" --android16 "$base/rotate4"
python3 -m unittest discover -s "$tests" -p 'test_*.py'
```

`play/window.log` 保留安裝來源。硬體測試 `rotate4` 通過 GLES 3、Metal 紋理、AVC、HEVC、共用字型、圖示、兩次旋轉及正常關機。另以交付用磁碟的獨立副本啟動未加入量測程式的版本，從原始桌面圖示依序開啟 Puzzles、Unciv、Shattered Pixel Dungeon 並切回 Unciv。三款遊戲在同一個 QEMU 程序中切換，已確認各自的遊戲畫面與最後正常關機。實際遊戲語言由各遊戲決定，Unciv 首次使用會預選繁體中文，Puzzles 顯示英文，地牢遊戲顯示簡體中文。

本機實測截圖保存在 `build/waydroid-games16/final/`，其中 `desktop-1.png` 為遊戲桌面，`desktop-4.png` 為 Net，`desktop-16.png` 為地牢，`desktop-21.png` 為 Unciv。
