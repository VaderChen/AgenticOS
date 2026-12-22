# Matter 本機控制器

AgenticOS 使用 [Matter.js 控制器](https://github.com/matter-js/matter.js/tree/main/examples/control-onoff) 維護配對與狀態訂閱。支援已在同一 IP 網路的裝置，包含探索、配對、列出裝置、On/Off 叢集開關、燈具亮度、溫溼度、解除配對與服務重啟後恢復。依照每個端點實際支援的叢集顯示控制項及感測數值。

需有可用的 IPv6、mDNS 多播和裝置間連線。此版本尚未加入藍牙配網、寫入 Wi-Fi 憑證、設定 Thread 網路或其他叢集控制。測試使用軟體燈具、插座與感測器，未對實體產品做相容性或認證測試。

## 桌面「智慧家庭」

啟動下方對應平台的控制器，在應用程式庫搜尋「智慧家庭」開啟。控制器預設停用，開啟視窗不會安裝套件、啟動服務或自動掃描網路。

1. 按「加入裝置」，讓燈具或插座進入配對模式。可按「搜尋附近裝置」核對廠商及產品編號，也可以直接輸入配對碼。
2. 輸入 11 或 21 位數字，或貼上以 `MT:` 開頭的 QR 內容。送出、取消或按 Esc 都會清除欄位。配對碼不經命令列參數或 MCP。
3. 切換「全部」「在線」「離線」篩選裝置。每張卡片列出各端點的實際狀態，離線或狀態未知時停用開關。開關可以用鍵盤空白鍵操作。
4. 已開啟且支援調光的燈具會顯示可操作的亮度滑桿。可拖曳或按方向鍵調到 1% 至 100%。拖曳時顯示預覽，放開後才送出命令。亮度未知、關燈或離線時無法調光。要關燈請使用開關。
5. 感測器按端點分別顯示溫度及相對溼度。讀值為零時仍顯示數字，離線或數值無效時顯示未知。
6. 按裝置右上角的解除配對按鈕，核對名稱及裝置代號後再確認。預設焦點在「保留裝置」。裝置必須在線才能解除配對。

裝置回報可能稍有延遲。系統只重查狀態，不重送開關、調光或配對命令。若提示結果尚未確認，先重新整理。一般每 15 秒更新一次，控制器忙碌時每 3 秒更新，視窗隱藏或開啟對話框時停止定時更新。狀態讀取失敗會收起舊開關，恢復服務後按「重新整理」。

## Linux 系統服務

桌面 APK 與獨立安裝包都附上服務程式及鎖定版本。預設停用。使用 OpenRC 的系統可由管理員執行一次啟用程序，會安裝 Node.js、npm 及鎖定的相依套件，首次啟用需要網路。啟用後由 OpenRC 在開機時啟動。

```sh
/opt/agenticos/matter/enable
rc-service agenticos-matter status
agenticos --matter status
```

控制器使用獨立的 `agenticos-matter` 帳號，將私鑰及配對資料保存在 `/var/lib/agenticos-matter` 的私人目錄中。控制指令只由本機 `/run/agenticos-matter/control.sock` 接收，限服務帳號、agenticos 群組及系統管理員。具備 socket 存取權的帳號可控制或解除配對，請限制群組成員。

若要停止並取消自動啟動，執行以下指令。配對資料會保留。

```sh
rc-service agenticos-matter stop
rc-update del agenticos-matter default
```

## Mac 本機開發

在專案根目錄，以一般帳號執行以下指令。需要 Node.js 22.13 以上及 npm。此服務使用目前帳號的 `~/Library/Application Support/AgenticOS/Matter`，不會自動在 Mac 登入時啟動。

```sh
npm ci --prefix linux/matter --ignore-scripts --omit=dev --omit=optional --no-audit --no-fund
node linux/matter/service.mjs
```

保持該視窗開啟。在另一個終端機以編譯出的 `target/debug/agenticos` 或 `AgenticOS.app/Contents/MacOS/AgenticOS` 執行下列命令。結束服務可按 Ctrl+C。

Mac App 的智慧家庭視窗使用 Mac 帳號下的控制器。客體桌面先確認目前視窗為內建應用且未鎖定，主機工具再核對頁面和指令碼的完整內容。修改 `apps/matter` 後需同步重建 Linux 客體服務與 Mac 內附工具。Mac 主機的配對碼不會交給客體桌面的指令處理程式。iPad 目前沒有主機控制器橋接。

## 配對與操作

開啟裝置的配對視窗後執行探索。執行 `pair` 後，在標準輸入貼入一行數字配對碼或以 `MT:` 開頭的 QR 內容再按 Enter。勿把配對碼寫入命令參數、對話或共用紀錄。一般終端機可能回顯輸入。

```sh
agenticos --matter discover
agenticos --matter pair
agenticos --matter list
```

從清單找出裝置 id 及 endpoint。以下假設要控制的是 `peer1` 的端點 `1`。請依實際清單替換。

```sh
agenticos --matter on peer1 1
agenticos --matter list
agenticos --matter brightness peer1 1 45
agenticos --matter list
agenticos --matter off peer1 1
```

`accepted` 表示命令已被接受。以 `list` 回報的 `online` 及 `endpoints[].on` 核對訂閱狀態，離線時開關值為 null。若回應逾時，先查閱狀態。確定要移除配對時，在裝置在線的情況下執行 `agenticos --matter unpair peer1`。

## 端點資料

每個端點只列出有支援的欄位，支援但無法取得的值為 `null`。

| 欄位 | 意義 |
| --- | --- |
| `on` | 已開啟為 true，關閉為 false |
| `brightness_percent` | 可調光燈具的整數百分比，1 至 100 對應 Level Control 的 1 至 254。控制器使用 `moveToLevel`，不會為了調光開燈 |
| `temperature_c` | 攝氏溫度，保留負溫 |
| `humidity_percent` | 相對溼度 0 至 100，單位為百分比 |

溫度與溼度讀值會從百分之一單位換算為畫面和 API 所用的單位。可參考 [Matter 感測器範例](https://github.com/project-chip/connectedhomeip/blob/master/examples/air-quality-sensor-app/linux/README.md)。

## Agent 本機介面

使用 `agenticos --find-tools app:智慧家庭 --json` 可找出五種工具。`agenticos --matter mcp` 透過標準輸入輸出提供獨立的 MCP 服務，預設只有服務狀態與裝置清單兩項查詢。需要探索或控制時才將相應的名稱加入允許清單。配對及解除配對由使用者透過桌面或 CLI 執行。裝置回報的名稱視為外部資料。Mac App 可直接傳入相同參數，僅允許下表所列工具。

```sh
agenticos --matter mcp
agenticos --matter mcp --allow matter_devices,matter_set_brightness
AgenticOS.app/Contents/MacOS/AgenticOS --matter mcp
```

| 工具 | 輸入與結果 |
| --- | --- |
| `matter_status` | 空物件，查詢服務是否啟動、忙碌狀態及配對數 |
| `matter_devices` | 空物件，列出裝置、連線狀態、端點開關、燈具亮度及溫溼度 |
| `matter_discover` | 空物件，探索約五秒，回傳開放配對的候選裝置 |
| `matter_set_power` | `{"id":"peer1","endpoint":"1","power":"on"}`，只接受 `on` 或 `off`，會操作實際裝置 |
| `matter_set_brightness` | `{"id":"peer1","endpoint":"1","percent":"45"}`，亮度為 1 至 100 的整數字串，僅適用於已開啟的可調光燈具 |

## 隔離測試

`tests/matter_smoke.mjs` 在專用、對外隔離且支援 IPv6 的 Node 22 Alpine 容器中執行。將 `service.mjs`、依 lockfile 安裝的 `node_modules` 與測試檔放在相同目錄，掛載對應架構的 `agenticos` 至 `/usr/bin/agenticos`，設 `HOME=/tmp`，以 `AGENTICOS_MATTER_SMOKE=1 node matter_smoke.mjs` 啟動。測試會建立獨立服務使用者環境及虛擬端點，核對不同帳號的存取、配對、開關、亮度上下限、溫溼度、MCP 權限、狀態更新、重啟與解除配對。

安裝 Playwright Core、WebKit 及 Chromium 後，可用 `node tests/matter_webview_smoke.cjs target/debug/agenticos` 驗證內建頁面。測試使用模擬回覆，涵蓋四種語言、窄視窗、無法連線、鍵盤、移除確認與延遲回報。

Mac 的整合測試需要 Docker、Node.js、內含相符工具的 Debug App、獨立的空白測試環境及 ARM64 Linux 執行檔。下方的 `root` 需含測試專用的 `Environments` 副本，`lab` 為前述含測試檔、控制器及相依套件的目錄。測試先在臨時帳號檢查 Mac 控制器的長路徑，再由 App 操作隔離容器的燈具，核對燈具只開、調光、關閉各一次，並驗證感測器讀值。

```sh
python3 -B tests/matter_mac_smoke.py "$app" "$root" "$lab" "$guest"
```
