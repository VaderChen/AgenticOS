# 水族箱螢幕保護與動畫桌布

從「螢幕 → 閒置設定 → 螢幕保護」開啟設定，或從「應用程式 → 媒體」開啟淡水或海水水族箱。兩款預先安裝，可各自移除與重新安裝。移除正在使用的場景會停用它，重新安裝後需自行啟用。

從「螢幕保護類型」下拉選單選擇場景，按「預覽」全螢幕觀看。移動滑鼠、按鍵或觸控可返回。選單也可用 Enter 展開、方向鍵選擇、Enter 確認、Esc 取消。

「用作螢幕保護」和「用作動畫桌布」預設皆關閉。可以先選海水並開啟螢幕保護，再選淡水並開啟動畫桌布。兩者各自記住場景。閒置時間預設 5 分鐘，可選 1、5、10、15、30 分鐘。保持喚醒時暫停自動啟動。熄屏與鎖定仍沿用原本的期限，若希望先播放螢幕保護，請將時間設得比熄屏短。

## 命令列與本機工具

在已解鎖的 Linux 桌面工作階段執行下列命令。MCP 工具 `screen_saver` 可讀取已安裝場景、閒置分鐘數和畫面規格。`screen_saver` 與 `wallpaper` 欄位是已儲存的場景，`playing` 是當下全螢幕播放的場景。`max_fps` 是更新上限。只需要查詢時可使用 `agenticos --mcp --allow screen_saver`。

MCP 工具 `desktop_control_screen_saver` 接受 `action`、`scene`、`minutes` 三個字串。`set` 設定螢幕保護，`wallpaper` 設定動畫桌布，`preview` 立即預覽。場景可用 `freshwater`、`marine` 或 `off`。`minutes` 傳 `keep` 可保留時間，只有 `set` 可改用指定分鐘數。`preview` 配合 `off` 可結束全螢幕播放，保留螢幕保護設定。若收到 `outcome_unknown`，先查詢狀態再決定是否重試。

```sh
agenticos --screen-saver --json
agenticos --local-tool screen_saver '{}'
agenticos --local-tool desktop_control_screen_saver '{"action":"set","scene":"marine","minutes":"10"}'
agenticos --local-tool desktop_control_screen_saver '{"action":"wallpaper","scene":"freshwater","minutes":"keep"}'
agenticos --screen-saver preview marine
agenticos --screen-saver preview off
agenticos --screen-saver set marine 5
agenticos --screen-saver wallpaper freshwater
agenticos --screen-saver wallpaper off
agenticos --screen-saver set off keep
```

## 繪製方式

原始畫面為 1280 × 720，螢幕保護與動畫桌布皆以每秒 30 幀為上限，同一幀內重用畫面，負載過高時跳過錯過的幀，依螢幕比例等比填滿。淡水使用程序繪圖。海水場景以自製截面網格建立四種魚，依距離調整網格密度，分別計算身體和鰭膜的運動。礁岩、魚與氣泡共用深度緩衝。三叢軟珊瑚的基座固定，每根觸手依水流位置和長度偏移。靜態礁岩與硬珊瑚保留原位。

底景與魚體材質使用本專案生成的素材。組譯時由 `linux/shell/assets.S` 嵌入，執行時不需網路。底景 `assets/reef.rgb.z` 採 zlib 壓縮的 1280 × 720 RGB24，魚類材質 `assets/reef-fish.rgb` 採 768 × 512 RGB24，四格依序為小丑魚、藍倒吊、黃倒吊、三間雀鯛。替換材質需同步調整網格取樣座標。

魚群與軟珊瑚由 CPU 繪製，畫面縮放與合成沿用系統顯示路徑。切換場景時重建底景，兩種用途均未顯示時釋放畫格緩衝。

## Apple App 的水族箱加速

iPad 與 Mac 的 ARM64 桌面可透過 framebuffer 提交場景與時間。宿主以原生 CPU 執行同一份魚體網格、軟珊瑚與水波程式，直接更新客體的 720p 圖層，後續由 Metal 合成。只在同步繪圖期間借用通過權限、長度和重疊檢查的記憶體。舊版 App、缺少共享記憶體或一般 Linux 主機會沿用桌面內建繪圖。

測試時先準備 macOS 版 Unicorn TCI、ARM64 使用者環境與 ARM64 zlib，再於專案根目錄使用具開發標頭的 Python 3.14 執行 `python3.14 apple-app/Scripts/aquarium-smoke.py`。測試會比較相同時間的前三幀、同幀快取與海水、淡水間的切換，並另外記錄連續 90 幀的原生繪圖耗時。這項測量不含顯示面板更新與桌面合成。

## 海水場景遮擋檢查

海水場景只在載入時依底景像素建立深度遮罩，兩側珊瑚間的水域也讓後排魚通過。更換底景後可用 `tests/aquarium_frames.c` 檢查第 26 秒的右側黃倒吊、左側水隙與實體礁岩的遮擋。Apple 原生與 Linux 桌面共用這份遮罩程式。

## 白沙上的螃蟹

海水螢幕保護與動畫桌布共用三隻小蟹。牠們在三條路線上錯開出場，每輪由時間種子決定方向、起步延遲、速度與停頓節奏，一趟約 28 至 39 秒。背甲、蟹螯、上腿與末節取自 ImageGen 生成的透明材質，內嵌於 `linux/wallpaper/reef-crab-textures.h`。各部位使用預乘透明度與雙線性取樣，沿關節方向繪製。八隻步足跟著行進距離交替落地，雙螯獨立活動。路線繞過中央海星與兩側礁石。超寬螢幕從底部對齊，保留前景白沙。沿用海水場景的 30 FPS 上限與暫停快取。
