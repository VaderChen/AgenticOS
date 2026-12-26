# AgenticOS AirDrop 操作與實機驗證

2026-12-17。目標是讓 iPhone、iPad 和 Mac 使用內建 AirDrop 與 AgenticOS 互傳，不要求 Apple 端另裝程式。Apple 宿主端已加入截圖、多檔及剪貼簿分享。Linux 已提供實驗性檔案總管入口和 CLI。NVIDIA 站台已完成 iPad 原生 AirDrop 雙向直傳。

## 使用方式

在「系統設定 → AirDrop」或「檔案總管 → AirDrop → 接收」選擇「關閉」、「開啟十分鐘」或「永遠開啟」，按儲存。預設關閉。十分鐘從儲存時起算，倒數結束或桌面重啟後關閉。永遠開啟會保留至下次啟動。

兩種開啟模式待命時只監聽藍牙。附近的分享廣播無法證明目的地或身分。第一個對話框只詢問是否開啟臨時無線通道，請在 20 秒內確認。傳送方選中本機後，第二個對話框會顯示來源、數量及檔名。每批都要再按確認才接收，取消、鎖屏或逾時均拒絕。收到的檔案放在 `~/Downloads/AirDrop/`，網址存成文字檔。

反向傳檔時，可在 iPad 暫時開啟「開放所有人 10 分鐘」。在 NVIDIA 選取檔案後按 AirDrop → 傳送，或使用 AirDrop → 剪貼簿。在傳送對話框確認，再於終端機輸入裝置編號並核對接收裝置，然後在 iPad 接受。用完請還原原本的接收設定。

本站使用獨占模式。Wi-Fi 和 YourDesk 會暫時中斷，請在本機操作。成功接收一批後會結束接收並還原 Wi-Fi。桌面開啟通道後等待請求約 45 秒。獨立 CLI 的 `agenticos --airdrop receive` 則在終端機逐次確認，最長等待 10 分鐘。平時僅啟動無線管理服務，不會自動收檔。

## 站台現況

NVIDIA 站台的 Linux 核心為 6.18.66-0-lts，Wi-Fi 為 MediaTek MT7925（PCI 14c3:7925、mt7925e），可見 hci0、/dev/net/tun 與 monitor 能力。連線的主頻道為 161，頻寬 80 MHz。以下為 2026-12-17 使用 iPad Air M2、iPadOS 27.2.1 原生分享表單的測試結果。

[Owly 硬體表與限制](https://github.com/t4t5/owly)記載 MT7925 雙向共用成功的案例，PCI 為 14c3:0717，核心為 7.2.5。共用模式要求 AP 的主頻道為 6、44 或 149。本站主頻道不符，即使 80 MHz 頻寬包含其他頻道也不能據此判定可用。不要自動切換至會中斷網路的獨占模式。先用獨立測試 AP 和有線管理連線，或另接相容 USB 無線網卡。

| 模式 | iPad 傳向 NVIDIA | NVIDIA 傳向 iPad |
| --- | --- | --- |
| 雙頻 161 + 6 | 找不到接收器 | 未找到 iPad |
| 主動監聽 44 | 找不到接收器 | 未找到 iPad |
| 主動監聽 149 | 未交付資料封包 | 未測 |
| 獨占 149，使用 hostapd 建立臨時隱藏基地台 | 28 B 與 1 MiB 均核對 SHA-256 | 原生接受，傳送端確認完成 |

第一筆以 Owly 接收測試文字，SHA-256 為 `ef021b4b08eb2f20145c14332816dd6c2797daf634c75178ebeacc5991bbc7ed`。第二筆透過正式安裝的 AgenticOS 接收命令與測試用虛擬終端機，將 ASCII 字串 `AgenticOS 0123456789abcdef test` 加換行重複 32768 次，共 1048576 位元組，SHA-256 為 `9868284be4788b9311b6648487d5b4a465b3562ef0ee2edab73df04cb28d5806`。反向測試使用 Owly 傳送同一份 28 B 測試文字，iPad 原生面板接受，未另外從 iPad 讀回雜湊。Mac 僅負責操作測試，沒有轉送檔案。

早期雙頻測試曾造成站台失聯，需重開機。改用獨占模式後，兩次正式驗證都在備援程序介入前自動返回頻道 161，閘道各 3 次測試均有回應。路由器設定未變，iPad 已回到只限聯絡人。以上結果限本站網卡與版本。設定檔沿用 Owly 的 untested 標記，避免推論其他硬體也能運作。

## AgenticOS 站台互傳

兩站使用相同的 Owly 版本。接收端先啟用藍牙待命，另一端發起傳送。也可透過兩端的互動終端機測試，先啟動接收器再傳送。使用單張無線網卡且必須獨占頻道時，請在兩端本機操作。透過原 Wi-Fi 連線的 YourDesk 和 SSH 在測試期間都會中斷。結束後，確認兩站已回到原本的基地台，並檢查閘道是否有回應。

接收端在 AWDL 的 IPv6 連結本機位址使用 TCP 8770。Owly 在未收到 mDNS 公告時會向鄰近裝置的這個連接埠查詢。雙方都使用 /etc/owly/display-name 的裝置名稱，查找裝置的時間設為 14 秒。確認前仍須核對檔案及來源。

AgenticOS 防火牆啟用時，監看服務依接收器實際監聽狀態加入或撤回 UDP 5353 與 TCP 8770 規則，限定 `awdl0` 及 IPv6 連結本機來源 `fe80::/10`。請勿為待命手動新增永久放行規則。

兩站透過互動 CLI 在獨占通道互傳 1 MiB 測試檔。兩次收發端 SHA-256 一致，結束後兩站均回到頻道 161，閘道各回應三次。此輪先使用手動限定規則，與桌面藍牙待命分開驗證。

| 方向 | SHA-256 |
| --- | --- |
| NVIDIA → AMD2-2 | `2bc193fed6664016a36a8a827a5f1823f8ce817fc90f2d508cd2efdc5dd876fd` |
| AMD2-2 → NVIDIA | `a08aaa0762bef386b4d127dce5aa5df58ae4f2421fd891c11b0a7dd43d491a7e` |

新版另以 NVIDIA 的 CLI 傳送 1 MiB 給 AMD2-2 的桌面接收程式，以測試程式模擬對話框回覆。確認前接收目錄為空，確認後兩端 SHA-256 均為 `38b239bdac874d1f60f37d9afff9cc950cac356d2c9b4bdffbb2ae2455680785`。AMD2-2 的臨時放行規則從零條變為兩條，完成後回到零條。兩站均已另外驗證藍牙廣播喚醒，尚未用 iPad 重測新版完整畫面流程。可執行 `python3 tests/airdrop_dialog_smoke.py` 檢查對話框取消、逾時與到期行為。

安裝腳本會按本機 PCI 編號產生設定。若已有不同的 drivers.toml，安裝會停止，以免覆寫管理員的設定。可執行 `python3 tests/airdrop_profile_smoke.py` 離線檢查支援的兩種網卡、重複介面、未支援的裝置和設定保護。

## 唯讀診斷

開啟檔案總管，按 AirDrop → 診斷，或在終端機執行 `agenticos --airdrop check`。文字報告列出驅動、模式、預定頻道和 AWDL 介面。若顯示「通道前置檢查通過」，仍須另行測試探索與傳檔。

`agenticos --airdrop status` 的 JSON 保留原始 radio 欄位。Agent 可透過 `agenticos --local-tool desktop_airdrop_status '{}'` 或同名 MCP 工具取得 diagnosis 摘要。此查詢不會開啟通道、列出附近裝置或取用剪貼簿。discovery_tested 和 transfer_tested 只描述本次診斷，不代表歷史結果。若引擎未安裝，blockers 會包含 engine。

## Linux 實驗版

檔案總管下方的 AirDrop 按鈕可傳送選取的檔案、分享剪貼簿或接收。終端機會要求選擇接收裝置並確認。接收預設關閉，每次最多十分鐘，逐筆核對後才會存入家目錄的 Downloads/AirDrop。剪貼簿文字和 PNG 各次限制 4 MiB，機密剪貼簿禁止分享。

```sh
agenticos --airdrop status
agenticos --airdrop browse
agenticos --airdrop send ./sample.txt
printf 'AgenticOS' | agenticos --airdrop text
agenticos --airdrop receive
```

以 `sh scripts/airdrop/build.sh build/owly` 建置固定版本的 [Owly](https://github.com/t4t5/owly/tree/b611c3024924cf9fa20a048dfeaaafd3ce1e39c2)。在 Alpine 上核對產物後以管理員執行輸出目錄內的 `install.sh`。需要讓桌面帳號申請通道時加上環境變數 `AGENTICOS_AIRDROP_DESKTOP=1`。OpenRC 啟動的 owlyd 只保留 NET_ADMIN 和 NET_RAW，檔案傳輸以使用者身分執行。

已確認網卡為 MT7925（14c3:7925 或 14c3:0717）且頻道 149 可用時，可在全新安裝選擇 `AGENTICOS_AIRDROP_PROFILE=mt7925-exclusive AGENTICOS_AIRDROP_DESKTOP=1 sh install.sh`。這會安裝 hostapd 並允許獨占，不會啟用常駐基地台。已有設定時請核對 drivers.toml，並確認 radio.toml 允許實驗設定。接收器顯示名稱可放在 /etc/owly/display-name，最多 63 位元組，未設定時使用主機名稱。移除 /etc/owly/allow-offline 可停用獨占。

MT7925 的雙頻設定範例在 `scripts/airdrop/mt7925-concurrent.toml`，只適用已核對 PCI ID 和頻道能力的實驗機。安裝程式不覆寫內容不同的 /etc/owly/drivers.toml。測試設定須在 /etc/owly/radio.toml 明確允許未驗證硬體。移除監聽介面後無線驅動可能停止收包，需驗證回復後的實際連線。受影響的設定使用重新啟用介面和 wpa_supplicant 重新連線。獨占模式需管理員指定相容的無線模式並建立 /etc/owly/allow-offline，AgenticOS 命令會再詢問是否中斷 Wi-Fi。遠端測試應預先安排站台本機限時復原，若只是臨時測試，測完移除許可檔並恢復設定。

## 平台設計

- iPad 與 Mac 宿主端在桌面工具列提供「分享螢幕截圖」。iPad 全螢幕下先用五指抓合顯示工具列。選取方框向上箭頭，檢查預覽與檔名，按「分享」後從系統表單選 [AirDrop](https://developer.apple.com/documentation/uikit/uiactivity/activitytype-swift.struct/airdrop) 或其他服務。相機圖示仍可直接存檔。預覽最長邊為 1024 像素，分享內容為原始 PNG。用 `sh apple-app/Scripts/desktop-share-smoke.sh` 檢查 iPad 型別、Mac 預覽及資料傳遞。接收仍待整合。
- 跨平台另提供 [LocalSend 協定](https://github.com/localsend/protocol)作為區網選項。對端需使用相容軟體，介面應清楚區分兩種傳輸，手動選擇後才送出。

## Apple 宿主端分享選單

點工具列的分享圖示，選擇來源後核對預覽，再按「分享」選擇傳送方式。關閉預覽可取消本次選擇。

- 「分享系統剪貼簿」只在點選後讀取系統剪貼簿，預覽期間不會跟隨新的複製操作。支援文字、HTTP 或 HTTPS 網址、圖片及系統提供的可讀檔案網址。iPadOS 可能要求允許貼上。
- 「分享檔案」可分次選擇多個一般檔案，檢查檔名和總大小，或按叉號移除單一項目。重複選取相同路徑只列一次。資料夾及符號連結不接受。
- 「分享螢幕截圖」會重新擷取桌面，不必先複製圖片。

「分享桌面剪貼簿」會向目前的 Linux 客體要求一次快照，支援一般文字、網址、PNG 及最多 256 個檔案。客體與 Apple 宿主都須更新至 V2 分享協定。每次請求使用獨立識別碼，按序檢查每段的 UTF-8 位元組長度及結尾段數。缺段、重複或長度不符時取消預覽。舊客體或鎖定畫面可能不回應，五秒後取消等候。失敗時不會改用系統剪貼簿。這個入口不會自動同步兩邊的圖片或檔案。

客體分享限於 `/home/agenticos` 下非隱藏的一般檔案。外接掛載位置、符號連結、硬連結或無法建立快照的檔案請改用「分享檔案」手動選取。分享時會在 Apple 宿主上建立檔案快照，項目釋放時刪除。分享剪下的檔案不會移除原件。

Linux 傳送端可用下列指令測試。測試程式以記憶體內的資料驗證分段、私人文字與檔案清單，不依賴目前桌面的剪貼簿。

```sh
cc -DAGENTICOS_LINUX -ffunction-sections -Wl,--gc-sections tests/guest_share_smoke.c linux/input/clipboard.c -o build/guest-share-smoke
build/guest-share-smoke
```

## 操作與驗收

沿用 [桌面拖放](desktop-share.md) 與 linux/sharing/share-event.h 的資料型別。先做檔案總管的「分享」選單及可接收拖放的視窗。CLI 和 MCP 共用狀態查詢、短時探索、傳送草稿、進度與取消。傳送前列出接收裝置、檔名、數量及總大小，由使用者確認。接收預設關閉，開啟後限時可見，拒絕逾時請求。不得把裝置名稱當成已驗證身分。

依 [Apple 安全說明](https://support.apple.com/en-ie/guide/security-pdf/sec2261183f4/web)，AirDrop 涉及 BLE、點對點 Wi-Fi、TLS 及聯絡人識別。依 [Apple 操作說明](https://support.apple.com/zh-tw/119857)，新版系統與非聯絡人分享可能涉及代碼。先測「開放所有人 10 分鐘」與代碼相容性，另行驗證「只限聯絡人」。

驗收時分別記錄 Mac、iPhone、iPad 系統版本、網卡、頻道、雙向探索、接受、拒絕、取消、傳輸時間、檔案 SHA-256 和原 Wi-Fi 是否保持。測試中文檔名、重名、多檔、磁碟不足及中斷清理。接收端應限制路徑，拒絕越界及連結，完整接收後再移入下載資料夾。未通過雙向驗證前標示為實驗功能。
