# iPad 測試版桌面原生加速檢查

單獨更換環境中的桌面 ELF 時，環境的 manifest 只核對檔案完整性。App 內的 LinuxUserland/OrbBlitter.json 另以檔案長度與 SHA-256 選擇已驗證的原生加速路徑。即使啟動紀錄顯示 Metal 已啟用，缺少索引仍可能讓大量記憶體複製、縮放與畫面傳輸在模擬器中執行。

在專案根目錄執行下列步驟。DESKTOP 指向實際要傳到 iPad 的 ARM64 桌面，APP 指向實機版 AgenticOS.app。

1. 執行 `python3 apple-app/Scripts/ipad-desktop-profile.py "$DESKTOP"`，將桌面寫入本機建置索引來源。
2. 重新建置 iPad App。建置腳本會從桌面機器碼比對可用的原生函式。
3. 執行 `python3 apple-app/Scripts/ipad-desktop-profile.py "$DESKTOP" --app "$APP"`，核對雜湊、長度、記憶體複製、縮放、圖層索引與面板傳輸。若失敗，先確認 App 和桌面來自同一輪建置。
4. 安裝後讀回環境的桌面與 manifest，確認雜湊，並檢查啟動紀錄的 Metal 裝置。保留原本的螢幕保護設定。

全螢幕水族箱在畫布不變時更新保留圖層，依單調時鐘跳過已過期的幀，上限每秒 30 幀。桌面失效或圖層已混色時恢復完整繪製。Time Profiler 的繪圖批次間隔可用於判斷停頓，實際面板呈現頻率仍須由顯示端計數。

## iPad Air M2 海水場景實測

2026-12-15 使用 Xcode Time Profiler，面板為 2360 × 1640，桌面為 1726 × 1200。以 aquarium_frame 呼叫堆疊的取樣時間分群，間隔超過 12 毫秒視為下一批。更新後的取樣使用相符 UUID 的 AgenticOS.debug.dylib 符號位址，只統計 AgenticOS 程序。

| 指標 | 更新前 | 更新後 |
| --- | ---: | ---: |
| 首末批次間距 | 12.39 秒 | 12.60 秒 |
| 繪圖批次 | 32 | 379 |
| 每秒繪圖次數 | 2.5 | 30.0 |
| 間隔中位數 | 412 ms | 33 ms |
| 第 95 百分位 | 434 ms | 34 ms |
| 最長間隔 | 436 ms | 35 ms |

本次同時更新了桌面保留圖層和 App 的原生加速索引，數據反映兩者合併的效果。
