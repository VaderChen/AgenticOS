# AgenticOS 1080p 桌面與 Android 16 遊戲

2026-12-23 在 Apple M4 Pro 上，用 ARM64 的 AgenticOS Mac 測試版執行 Waydroid。啟動入口為 `build/waydroid-3d16/mac/apple-app/Waydroid.command`，桌面環境名稱為「Android 16 遊戲與 3D 加速」。雙擊「3D Bowling」或「魔方」即可遊玩。保齡球從 Play Now 選 One Player，在球上向球瓶方向拖曳。魔方可拖動色塊或旋轉整顆方塊。

本機環境含登入狀態，請勿分發。磁碟由已安裝遊戲的測試副本建立，已獨立於來源磁碟。虛擬容量為 7 GiB，建置完成時約佔 3.2 GiB。已經過 `qemu-img check` 和逐區塊比對。關閉最後的 Android 視窗會同步資料並結束 QEMU。原有的遊戲測試目錄與 ISO 保持原狀。

## 畫面與資源

- 測試版桌面使用 1920×1080。視窗內容區約為 522×928，Android 採 540×960，橫向為 960×540，保留 360×640 dp 的版面。480 dpi 可建立 1080×1920 或 1920×1080 的 Android 畫面。在小視窗啟用這種密度會讓遊戲及合成器處理四倍像素。桌面尺寸與 Android 密度可各自設定。
- `AGENTICOS_WAYDROID_FHD=0` 可讓啟動器沿用原本的桌面設定。建置或更新視窗元件時，`AGENTICOS_WAYDROID_DPI` 可指定 160、192、240 或 480。未指定時會沿用執行目錄的 `window-dpi`，新環境預設 240。
- 這份測試版的客體上限為 2,048 MiB，配合現有的動態回收。保留 `AGENTICOS_WAYDROID_MEMORY_MB` 覆寫功能。測試採 4 顆虛擬 CPU、靜態桌布和相同的離線資料副本。記憶體數字來自 macOS 對 QEMU 的實體記帳中位數，包含虛擬化開銷，與客體額度及各程序 RSS 總和分開計算。CPU 為 Mac App、QEMU、視窗工作程序及圖形、音訊等輔助程序的合計，100% 相當於佔用一個核心。

## 先量桌面

關閉 Android 後，固定 11 個圖示與靜態桌布，以相同的滑鼠軌跡往返拖曳檔案視窗。在 `deskA` 與 `deskC` 之間，桌面呈現由 43.46 提高至 59.99 FPS，拖曳時 CPU 由 95.6% 降至 84.9%。桌面實體記帳約為 580 和 582 MiB。新版將小型 RGBA 圖像的取樣、色序和不透明區段快取，重畫時仍用目前背景處理半透明邊緣。快取會隨來源、尺寸或像素色序變動而重建。

最後以交付用的 13 個圖示重測，630 次拖曳事件全部送出。桌面呈現 58.92 FPS，最長間隔 33.33 毫秒。拖曳時 CPU 93.9%，停止後 3.1%，停止後實體記帳 405.5 MiB。這次的圖示數量與前述對照組不同。

## 遊戲與圖形通道

| Google Play 遊戲 | 版本代碼 | 實測繪圖方式 |
| --- | ---: | --- |
| [魔方](https://play.google.com/store/apps/details?id=com.maximko.cuber) | 1000130 | GLES 3.0 經 ANGLE Metal |
| [3D Bowling](https://play.google.com/store/apps/details?id=com.threed.bowling) | 31 | GLES 2 經 ANGLE Metal |
| Shattered Pixel Dungeon | 937 | GLES 2 經 ANGLE Metal |
| Unciv | 1293 | GLES 2 經 ANGLE Metal |
| Summoner | 605 | GLES 3.0 經 ANGLE Metal |
| Simon Tatham’s Puzzles | 149 | Android RenderThread 經 ANGLE Metal |

依套件管理員的 `com.android.vending` 來源、前景 PID、繪圖通道的 PID 與 UID、Metal 渲染器和遞增的繪製與交換次數交叉核對。後四款只在這一版做 GPU 與切換檢查，沒有完整關卡的流暢度結論。Android 最後的視窗上傳、合成和部分像素複製仍使用 CPU。

Android 16 的 Mesa 可建立軟體 GLES 3.2。原本《魔方》因此走 llvmpipe。視窗版現在向應用程式宣告可加速的 GLES 3.0 上限，對更高版本要求回傳 EGL_BAD_MATCH，讓引擎依自己的支援順序重新協商。要求更高版本且不願降版的遊戲仍可能無法開啟。切換遊戲時舊的 EGLContext 可能仍佔用通道，新增兩條備用通道，有請求時才建立 Metal 資源。

## 3D 操作測量

第一組在相同 1080p 桌面和相同手勢間隔比較不同設定。魔方連續轉動 26 次，手勢間隔 670 毫秒。保齡球連續投六球，間隔 5.1 秒。保齡球每次從開始觸控起取 1.5 秒，包含起手等待。另列全程幀率，包含靜止和計分時間。魔方畫面包含計時器更新。

| 批次 | Android 畫面 | 客體上限 MiB | Metal 交換 FPS | 視窗全程 FPS | CPU | QEMU 實體記帳 MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 魔方 cubeF3 | 1080×1920 | 2560 | 39.76 | 18.27 | 205.6% | 4719.5 |
| 魔方 cubeW1 | 540×960 | 2048 | 59.94 | 29.79 | 149.2% | 4040.0 |
| 保齡球 bowlF1 | 1080×1920 | 2304 | 56.82 | 13.42 | 230.7% | 4429.6 |
| 保齡球 bowlW1 | 540×960 | 2048 | 60.00 | 12.32 | 105.1% | 3913.5 |

魔方超過 100 毫秒的送幀間隔由 25 次降為 0 次。保齡球六段動作由 23.78 提高至 27.00 FPS，全程平均則因等待計分、球道復位與實際擊倒結果而變化。這組同時調整畫面、記憶體額度及傳輸設定，不能將全部改善歸因於單一改動。

第二組經過 Mac 原生視窗、桌面座標換算與 Android 觸控輸入。這些數字取自最後一版，與前一組的輸入路徑及間隔不同。

| 批次 | 實際操作 | Metal 交換 FPS | 視窗動作 FPS | 視窗全程 FPS | CPU | QEMU 實體記帳 MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| cubeMac | 26 次拖曳，20.50 秒 | 59.90 | 29.69 | 29.71 | 152.9% | 3980.5 |
| bowlMac | 6 次投球，30.15 秒 | 59.98 | 26.89 | 16.19 | 110.1% | 4061.0 |

魔方動作每次取前 0.5 秒。全程最長送幀間隔 66.7 毫秒，沒有超過 100 毫秒的停頓。保齡球從 Android 收到按下至下一張變動畫面需 98.2 至 141.8 毫秒，六段中有四次超過 100 毫秒。每段收到首張後最大間隔為 67.3 毫秒。這個指標包括遊戲本身的判斷時間。總桌面計數還包含滑鼠游標，無法單獨代表遊戲畫格。兩款的 GPU 都接近每秒交換 60 次，尚未達到玩家看到每秒 60 張不同遊戲畫面的程度。

## 畫格傳輸與重測

以 `linux/waydroid/hardware/hvf/build.sh` 編譯的 ARM64 HVF 加入選用的 `aos-frame` 裝置。準備環境時先檢查 QEMU 裝置清單。啟用時每個工作階段建立 8 MiB、權限 0600 的共享記憶體，建立後立刻移除名稱。虛擬機只把對應的 PCI 資源交給顯示程序。一般遊戲不需開啟它。

畫面列範圍和輸入沿用既有通道。工作程序核對顯示尺寸、列範圍和資料長度，複製完成才歸還共享空間。共享區忙碌、缺少裝置或資料不適合時使用舊的序列傳輸。可用 `AGENTICOS_WAYDROID_SHARED_FRAMES=0` 停用。以《魔方》大於 4 MiB 的送幀為例，`cubeF3` 的 98 筆資料寫入中位數 6.01 毫秒，`cubeF4` 的 93 筆為 0.14 毫秒。此段改善不代表整個遊戲的幀率等比例提升。

以下命令從專案根目錄執行。桌面測試需使用尚未存在的輸出目錄。遊戲分析只讀取本機紀錄，無須啟動虛擬機。

```sh
dir=build/waydroid-3d16
python3 apple-app/Scripts/desktop-motion-smoke.py "$dir/mac/apple-app/Waydroid.command" "$dir/desk-repeat"
python3 tests/android-vm/waydroid/hardware/gameplay.py spins "$dir/cubeF3" "$dir/cubeW1"
python3 tests/android-vm/waydroid/hardware/gameplay.py spins "$dir/cubeMac" --motion-seconds 0.5
python3 tests/android-vm/waydroid/hardware/gameplay.py shots "$dir/bowlF1" "$dir/bowlW1" "$dir/bowlMac" --motion-seconds 1.5
```

## 相容性與限制

測試環境為 Android 16、API 36、僅有 arm64-v8a，依既有要求不提供相機。Google Play 的設定頁顯示裝置未通過 Play 安全防護認證。Google 的[裝置認證說明](https://support.google.com/googleplay/answer/7165974?hl=zh-Hant)及[商店篩選條件](https://developer.android.com/google/play/filters)列出不同的相容性因素。實測 Mekorama 的商店頁明示適用較舊的 Android 版本，可參照[目標 API 政策](https://support.google.com/googleplay/android-developer/answer/16561298?hl=zh-Hant)。Smash Hit、PinOut 和 Stack 無法安裝的個別原因尚未確認。沒有繞過商店限制或另載非商店 APK。
