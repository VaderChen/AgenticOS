![AgenticOS 雙斜框標誌](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS 原創程式碼採用 [MIT 授權](LICENSE)。[第三方元件](assets/NOTICE.txt) 各自適用原授權條款。

AgenticOS 是以 AI 助理為主畫面的 Linux 作業系統。你可以按下麥克風說出問題，也可以切到桌面，用鍵盤和滑鼠處理對話、查詢系統或開發 App。x64 與 ARM64 共用一套原生桌面和 Rust 服務。

**[下載安裝 ISO](#選擇安裝媒體)** · [快速安裝](#快速安裝) · [線上更新](#線上更新) · [桌面與應用程式](https://vaderchen.github.io/AgenticOS/desktop.html) · [Apple App](#apple-app) · [技術手冊](TECHNICAL.md)

## OTA 0.26.1226 build 0804 · 桌面與核心原始碼重整

自行編譯 AgenticOS 時，可從 `src/lib.rs` 找到各項 Rust 服務。Linux 的視窗管理程式已移到 `linux/shell/`，共用控制項在 `linux/ui/`，輸入法與剪貼簿在 `linux/input/`。

若自訂腳本直接引用舊檔案路徑，請參閱[技術手冊](TECHNICAL.md#linux-桌面原始碼的分組)更新路徑。透過 OTA 更新的使用者無須調整設定。

## OTA 0.26.1224 build 0800 · 多餐備料與方案評比

在「生活試算」開啟「多餐備料」，分別調整每道菜的份數。系統會合併相同食材、扣除共用庫存，再依包裝大小算出要買幾包。按「複製採買清單」即可帶走結果。

「方案評比」可設定權重和門檻，逐項檢查得分與未達標原因。「工具效能」可比較兩組紀錄。這版也修正了拖曳視窗時切換 Dock 位置會卡住的問題。

## OTA 0.26.1222 build 0800 · 採買、行李與紀念日

把食譜換算出的缺料貼進「採買清單」，採買時逐項記下實付金額。出發前可在「行李清單」勾選已打包的物品，用「紀念日與倒數」查看還有幾天。

「多表彙整」依欄名對齊不同月份的報表。開發工具新增「測試穩定度」和「執行時間軸」，可比對多輪 JUnit 測試結果，或檢視 Chrome Trace 事件耗時。

## OTA 0.26.1220 build 0808 · 全民打麻將與本機通訊錄

在「應用程式」開啟《全民打麻將》，可自由選擇牌友與難度，或在故事模式《八盞燈》挑戰八位牌友。台灣十六張規則包含花牌、補花與算臺。初次上桌可開啟教學，查看建議出牌與原因。

「聯絡人」支援以姓名、公司、電話或電子郵件搜尋。合併重複資料前可先比對欄位，按「寫郵件」會開啟草稿。

## OTA 0.26.1217 build 1747 · 上網搜尋與檔案下載

試著說「找出 Python 官方教學，附上來源」。助理會先查 Google，沒有可用結果時改查 Yahoo! JAPAN，並標明來源。搜尋時請避免輸入私人資料。搜尋語言跟隨系統設定，輸入英文關鍵字也會沿用目前語言。

提供公開 HTTPS 連結，再說「請下載這份 PDF，存成手冊.pdf」。檔案會存到家目錄的 `Downloads/AgenticOS`，不會覆寫同名檔案或自動執行。每個檔案上限 256 MiB。想檢查連線，也可以說「列出網路工具包」。

## OTA 0.26.1217 build 1631 · 生活試算與 PDF 縮放

「生活試算」整合分帳、單價比較、百分比、行車費用、家電用電和食譜換算。切換功能時會保留輸入。PDF 閱讀器支援符合頁寬、符合整頁，以及 25% 至 800% 的固定比例。檔案總管可按 `Ctrl+Shift+0` 回到上次使用的分頁。

## 選擇安裝媒體

| 裝置 | 安裝方式 | 大小 |
| --- | --- | ---: |
| Intel 或 AMD 的 x64 UEFI 電腦、x64 虛擬機 | [x64 標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1216-build.1741/AgenticOS-X64-standard.iso) | 846.3 MiB |
| ARM64 UEFI 虛擬機 | [ARM64 標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1216-build.1741/AgenticOS-ARM64-standard.iso) | 851.7 MiB |
| Lenovo Tab P10（需 root、參考用） | [平板專用安裝、USB 救援與 OTA](ota/README.md) | 依板級套件而定 |
| Apple 晶片 Mac（macOS 14 以上） | [Apple App 原型（Xcode 建置）](#apple-app) | 依建置內容而定 |
| iPad（iPadOS 17 以上） | [Apple App 原型（Xcode 簽署與實機安裝）](#apple-app) | 依建置內容而定 |

兩份 ISO 均已在對應架構的 UEFI 虛擬機開啟圖形化安裝精靈。P10 使用專用核心與開機映像，從內部 eMMC 啟動。

## 快速安裝

準備至少 **12 GiB 的安裝空間**。ISO 可離線安裝基本系統，其餘套件在開機後連線補裝。在虛擬機中，將對應架構的 ISO 掛為光碟，並新增一顆空白虛擬磁碟。

1. 以 UEFI 從安裝媒體開機。精靈頁首可切換繁體中文、英文、日文及韓文，也可開啟既有網路設定。系統會沿用 Live 環境已儲存的 Wi‑Fi。設定本機管理員名稱與密碼，這組帳密供桌面解鎖及 SSH 登入使用。
2. 儲存帳密後，精靈會開啟「AI 供應商」。選擇 OpenAI、Claude 或自訂 Responses API，輸入金鑰後選擇預設模型。也可以按「稍後設定」，安裝後從「系統設定 → 連線 → AI 供應商」補上。
3. 選擇是否安裝 GCC、G++、Rust 與 Cargo，再選擇目標磁碟。若磁碟已裝有 Windows，可選「保留 Windows」，使用同一顆 GPT 磁碟上至少 12 GiB 的連續未配置空間。選「清除整顆磁碟」時，請在對話框核對目標，再按「立即安裝」。開發工具日後也可從「系統設定 → 系統 → 開發工具」安裝。
4. 安裝完成後移除安裝媒體，讓系統自動重新開機。也可事先關閉自動重啟開關。首次開機若尚未連網，桌面會引導設定 Wi-Fi。日後可從左上系統選單開啟「軟體更新」。

想在本機執行 Agent，可在安裝時略過線上供應商，於首次開機的「本地 AI」視窗選擇模型，也可從「系統設定 → 連線 → AI 供應商 → 本地 AI」開啟。可選 Qwen3、Qwen4-35B-A3B 或 Inkling 2 Mini。Inkling 的權重約 16.4 GiB，建議配備 24 GiB RAM。安裝精靈會顯示下載與驗證進度，確認所選模型可用後才啟用。[模型安裝與實測](TECHNICAL.md#linux-安裝媒體與套件來源)

Qwen4 和 Inkling 可在本機思考與回答，也可用 Qwen-Image 或 Z-Image Turbo 生圖。Strata 與快速生圖由你選擇。快速模式可能改變圖片細節。Radeon 8060S 也可選用[縮小版 Inkling 草稿](docs/local-ai/2026-12-12/matched-draft-size.md)，兩輪測試的整題速度均提升約 31%，實際效果因題目而異。查看[各平台的生成速度與等待時間](docs/local-ai/2026-12-12/matched-overview.md)。

## Apple App

AgenticOS Apple App 是供 Apple 晶片 Mac（macOS 14 以上）與 iPad（iPadOS 17 以上）使用的開發原型。可在 App 內安裝和啟動獨立的 ARM64 Linux 桌面環境，以鍵鼠、觸控或語音操作。AI 可連接 OpenAI 相容的 Responses API，也可用 llama.cpp 執行本機 GGUF 模型。 [建置方式、iPad 實機安裝與支援範圍](apple-app/README.md)

## 虛擬桌面（開發版）

Linux 桌面預設有一個桌面，包含主桌面在內最多八個。從系統選單開啟「虛擬桌面」或按 Super + Tab 即可管理。「新增背景桌面」會建立空白桌面並保留目前畫面，「新增桌面」則會立即切換過去。要讓已開啟的視窗留在背景，請在標題列按右鍵，選「移至虛擬桌面」→「新增桌面」或選擇已有的桌面。目前畫面會留在原桌面。關閉桌面會把視窗併入相鄰桌面，程式會保持開啟。

```sh
agenticos --windows desktop list
agenticos --windows desktop new-background
agenticos --windows desktop move terminal 2
agenticos --windows desktop switch 2
agenticos --windows desktop close 2
```

上例從只有桌面 1 且終端機已開啟的狀態開始。也可用 `agenticos --windows desktop move terminal new` 一次完成建立與移窗。

在「虛擬桌面」選單用 Shift + ↑ / ↓、列尾箭頭或拖曳可[調整桌面順序](docs/workspace-order.md)，Mac App 可按 Control + Command + G 開啟清單。執行 `agenticos --windows desktop reorder 3 1` 可將整個桌面 3 移至第一個位置，保留正在操作的工作區。MCP 工具 `desktop_reorder_workspace` 會核對原順序，避免使用已過期的編號。

本機 Agent 可用 MCP 工具 `desktop_workspaces` 查詢桌面與視窗 ID，再以 `desktop_move_window` 傳入 `{"id":"terminal","target":"new"}`。指定已有桌面時，`target` 使用字串 `"1"` 至 `"8"`。

按 `Alt+Space` 或 `Super+Space` 開啟「快速搜尋」，搜尋下列支援的程式後，點選右側的「＋」或按 `Shift+Enter`，即可在新背景桌面開啟，焦點會回到原視窗。直接按 `Enter` 仍會在前景開啟或切換到已有視窗。

若要一次開啟多個程式，點選「＋」左側的多選按鈕，或在選取的程式上按 `F6`。換搜尋詞後仍會保留勾選。核對底部的已選數量與圖示後，點「▶」或按 `Shift+Enter`，即可在同一個新背景桌面開啟整組程式。再按一次 `F6` 可移除該程式，底部的「×」可清空勾選，`Esc` 可取消並關閉搜尋。

在快速搜尋中，對已開啟且支援群組的程式按 F6 或點選勾選按鈕。底部顯示「移動」後，按 Shift+Enter 即可一起搬到新背景桌面。未開啟的程式請另組勾選，底部會顯示「開啟」。

若終端機和檔案管理員已經開啟，可用 `agenticos --windows desktop move terminal,files new --json` 將兩個視窗一起移到新背景桌面。MCP 工具 `desktop_move_group` 接受 `{"ids":"terminal,files","target":"new"}`。也可指定已有的桌面編號。視窗可來自不同桌面，已在目的地的視窗會留在原位。若有視窗已關閉或 ID 重複，整組維持原狀，也不會新增桌面。

要讓 Agent 在背景直接開啟程式，可執行 `agenticos --windows desktop open monitor new --json`，或呼叫 MCP 工具 `desktop_open_background` 並傳入 `{"id":"monitor","target":"new"}`。取得新桌面編號後，可將 `target` 改為該編號字串，讓多個程式共用同一個背景桌面。

要一次準備開發環境，可執行 `agenticos --windows desktop open terminal,files,development new --json`，或呼叫 MCP 工具 `desktop_open_group` 並傳入 `{"ids":"terminal,files,development","target":"new"}`。請用半形逗號分隔不同的程式 ID，不要加空格。若任一程式已在其他桌面開啟，整組都不會啟動，也不會建立空桌面。若指定既有背景桌面，系統只會補開缺少的程式。

支援終端機 `terminal`、檔案 `files`、活動監視器 `monitor`、硬體資訊 `hardware`、計算機 `calculator`、時鐘 `clock`、文字編輯器 `text-editor` 和開發工具 `development`。文字編輯器會建立空白文件並保留前景組字。開發工具開啟時只檢查工具鏈狀態。指定目前桌面會被拒絕。程式已在目標桌面開啟時會保留原狀，已在其他桌面開啟時請先查詢位置，確認需要搬移再用 `desktop_move_window`。

使用 `desktop_create_workspace` 可建立空白背景桌面，無須參數。`desktop_switch_workspace` 和 `desktop_close_workspace` 接受 `{"target":"2"}`，分別用於切換及關閉指定桌面。關閉後編號會重排，後續操作請依回傳清單指定桌面。虛擬桌面共用登入帳號和硬體資源，系統對話框仍可能顯示在目前桌面。

## 在對話中產生與修改圖片（開發版）

在 Linux 桌面安裝本機生圖模型後，可在新對話點「文生圖」或「圖生圖」，也能直接輸入下列指令。每次都會在 `~/Pictures/AgenticOS/` 另存一張 PNG，預設為 512 × 512。點對話中的縮圖即可開啟圖片。

| 操作 | 對話範例 |
| --- | --- |
| 產生新圖 | `文生圖：自然光下，白桌上的紅色陶瓷茶壺` |
| 產生橫式圖片 | `/image --size 768x432 清晨的山景` |
| 將最近的圖改成直式 | `/edit-image --size 432x768 改成直式海報` |
| 接續修改這段對話最近產生的圖 | `圖生圖：把茶壺改成藍色，畫成水彩風格` |
| 依原圖選擇裁切最少的比例 | `圖生圖：--size auto 把天空改成晚霞` |
| 從倒數第二張圖繼續修改 | `圖生圖：@2 --size auto 把天空改成晚霞` |
| 沿用最近一張圖的種子產生新圖 | `/image --seed @1 清晨的山景` |
| 指定其他原圖 | `/edit-image "/home/mars/Pictures/紅色 茶壺.png" --strength 45% 把茶壺改成綠色` |

圖片編號依送出時的對話內容倒數，`@1` 是最近一張，`@2` 是倒數第二張。一般文字和失敗的請求不計入。原圖與種子可以分開指定，例如 `/edit-image @2 --seed @1 --strength 45% 畫成水彩`。找不到指定圖片或該回覆未記錄所需種子時，系統會提示原因並停止這次生成。要在多次生成時固定同一張原圖和種子，請使用完整路徑及數字種子。

`/image` 和 `/edit-image` 分別對應「文生圖」和「圖生圖」。重開對話後仍可接續改圖，請保留原圖檔案。若要改較早的圖，可點該縮圖旁的「圖生圖」，也可用選檔器指定原圖。

原圖支援 PNG、JPEG 和 WebP，檔案上限為 32 MiB，寬、高各不超過 8192 像素。系統會依相片的 EXIF 方向校正旋轉和鏡像，依輸出比例裁切中央區域送入模型。輸入生圖指令後，可點工具列的比例按鈕輪流切換標準和高解析的 1:1、4:3、3:2、16:9、3:4、2:3、9:16 比例。圖生圖可再點一次切換到「自動」。系統會依校正方向後的原圖，在這七種標準比例中選擇保留面積最大的尺寸。原圖比例若與選項都不同，邊緣仍會裁切。

重繪強度預設為 65%，可在修改描述前加上 `--strength 10%` 到 `--strength 95%`。數值較低時通常會保留較多原圖細節。

比較構圖時，可輸入 `文生圖：--seed 12345 白桌上的紅色茶壺`。每張圖的回覆都會顯示種子，下一次可沿用該數值。若省略，系統會自動選取。切換模型或裝置可能改變結果。

在使用內建 Radeon 生圖套件的 Linux 桌面，對話和 MCP 會沿用系統的 ROCm 設定。可用 `agenticos-image-rocm status` 查看狀態。啟用後，每次請求都會確認桌面帳號能否使用 ROCm。選用 `fast` 時會重用部分運算，可能改變圖片細節。未啟用或未偵測到 ROCm 裝置時，沿用原本的 Vulkan 設定。

ROCm 回報顯存不足時，系統會沿用原圖、尺寸和種子，改試 Vulkan。若 Vulkan 顯存也不足，系統會重新檢查可用記憶體與 CPU 後端，再決定是否改由 CPU 完成。對話回覆和 MCP 的 `backend` 欄位會顯示實際完成工作的後端。

本機 Agent 可透過 MCP 呼叫 `local_image_generate`。`size` 可選標準尺寸（512x512、576x432、624x416、768x432、432x576、416x624、432x768）或高解析尺寸（1024x1024、1152x864、1248x832、1280x720、864x1152、832x1248、720x1280），回覆包含 `width`、`height`。可選的 `seed` 是 0 到 2147483647 的整數。參數 `request` 是 JSON 字串。圖生圖需提供原圖的絕對路徑 `source`，可指定 `"size":"auto"` 自動選擇比例，強度 `strength` 用 0.1 到 0.95 的小數表示。以下兩個 CLI 範例使用相同的參數格式，第二個範例需換成自己的圖片路徑。

```sh
agenticos --local-tool local_image_generate '{"request":"{\"prompt\":\"白桌上的紅色茶壺\",\"seed\":12345}"}'
agenticos --local-tool local_image_generate '{"request":"{\"prompt\":\"改成綠色\",\"source\":\"/home/mars/Pictures/紅色 茶壺.png\",\"strength\":0.45}"}'
```

## 桌面操作（開發版）

- 在「生產力」開啟 [預算執行分析](apps/budget/README.md)，貼上試算表明細，查看含承諾未付金額的可用餘額與各項超支合計。
- 在「開發」開啟 [測試穩定度](apps/test-stability/README.md)，比對多輪 JUnit XML、追查反覆變化和連敗。終端機可用 `agenticos --test-stability --run 早期.xml --run 上次.xml --run 本次.xml`，本機 Agent 可呼叫 `test_stability`。
- 在「開發」開啟 [執行時間軸](apps/trace-report/README.md)，檢視 Chrome Trace 同步事件或純計算流程的計時，分辨事件自身與子工作耗時。用 `agenticos --trace-report --current now.json --view threads` 查看各執行緒活動時間。本機 MCP 工具為 `trace_report`。
- 在「開發」開啟 [Agent 流程工作台](apps/flow-studio/README.md)，用同一份範本反覆比對表格、對帳或統計模型用量，逐步查看耗時與結果大小。命令列可用 `agenticos --local-tool --calculate-flow --template flow.json` 從標準輸入讀取資料，MCP 工具為 `desktop.calculate_flow`。
- 活動監視器在「這台裝置」顯示負載最高的兩張顯卡。圖例分別標示卡名及使用率，缺少樣本時曲線會中斷。
- 「程序列表」可按[記憶體增減](apps/local-tools/README.md#查看程序的記憶體增減)排序，快速找出兩次取樣間常駐記憶體增加或減少的程序。終端機執行 `agenticos-monitor processes --memory-change`，本機 Agent 可用 `top_memory_changes`。
- 倉頡、注音與智慧注音可用上下鍵逐字選擇，Page Up 和 Page Down 翻頁。組字期間用左右鍵、Home 或 End 移動組字游標。日文與韓文依轉換單元移動。
- 「清單核對」可貼上兩份試算表並依欄位核對數量與重複項目。命令列可用 `agenticos --compare-lists --files A.tsv B.tsv`，MCP 工具為 `compare_lists`。

### 本機工作範本

在支援 MCP 提示範本的用戶端，用 `prompts/list` 列出可用範本，再用 `prompts/get` 取得工作說明與工具參數。列舉和展開都不會執行工具。範本清單會依目前平台及連線的允許、排除清單調整。按需模式會把工具調用包成 `agenticos.call`。

| 範本 | 用途 |
| --- | --- |
| `device-load` | Linux 本機 CPU、RAM 及多張 GPU 快照 |
| `memory-changes` | [記憶體增減與壓力](apps/agent-workflows/README.md#記憶體增減與壓力)，同時查看程序增減排行、整機可用容量與記憶體停等 |
| `test-stability` | [追查多輪測試結果](apps/test-stability/README.md)，統計反覆變化、連敗與缺測 |
| `trace-review` | [比較事件耗時與執行緒](apps/trace-report/README.md)，核對群組 P95 變化與未配對事件 |
| `gpu-load` | Linux 多卡短時取樣、型號與顯存 |
| `process-gpu-load` | 比對 Linux 指定 PID 的 GPU 引擎活動與整卡負載，需要 `process_gpu` 及 `gpu_activity` |
| `attendance-review` | 依班次開始日統計連續出勤，核對自訂最低班間休息時間 |
| `score-target` | 依權重試算未評分項目需要的平均分數 |
| `list-reconciliation` | 核對兩份名單的缺漏與重複次數 |
| `json-record-changes` | 依唯一鍵找出新增、刪除與修改的 JSON 記錄 |
| `bill-settlement` | 依代墊金額及分攤權重試算結算方式 |
| `schedule-review` | 預覽 cron 的下八次執行時間 |

也可以從終端機列出或展開範本。參數值使用字串，較長的 JSON 可以從標準輸入傳入。

```sh
agenticos --local-tool --prompts
agenticos --local-tool --find-prompts 日誌 --allow log_query
agenticos --local-tool --prompt schedule-review '{"expression":"0 9 * * MON-FRI","after":"2026-12-16T08:00"}'
```

### 執行唯讀範本

用 `--check-prompt` 檢查唯讀範本的工具權限和輸入資料。成功時 `tools` 會依序列出每一步的工具名稱，保留重複項目，`dispatched` 為 `false`。檢查只在記憶體中試算班表、排程等資料，報告省略輸入和試算結果。硬體查詢只檢查可用性與參數，實際讀值仍取決於執行時的裝置和權限。

用 `--prompt` 預覽完整工具清單和參數。MCP 的 `prompts/get` 採用相同資料檢查。用 `--run-prompt` 直接執行內建唯讀範本。三種 CLI 操作都可使用 `-` 從標準輸入讀取參數 JSON，並支援 `--allow` 和 `--deny`。執行前會先核對整組工具是否可用、是否符合允許及排除規則，接著依範本順序呼叫。任一步驟失敗時指令回傳非零狀態。成功時 `results` 陣列依序保留各工具的名稱和原始結果，同一工具可使用不同參數。

```sh
agenticos --local-tool --check-prompt attendance-review '{"shifts":"2025-12-31\t20:00\t23:00\n2026-01-01\t06:00\t10:00","minimum_minutes":"480"}' --allow timesheet_total
agenticos --local-tool --run-prompt attendance-review '{"shifts":"2025-12-31\t20:00\t23:00\n2026-01-01\t06:00\t10:00","minimum_minutes":"480"}' --allow timesheet_total
agenticos --local-tool --run-prompt gpu-load --allow gpu_activity,gpu_status
agenticos --local-tool --run-prompt process-gpu-load '{"pid":"1234"}' --allow process_gpu,gpu_activity
```

第一例回傳連續出勤兩天、班間休息七小時，比指定門檻少一小時。後兩例需要 Linux 活動監視器。請把 1234 換成要觀察的程序 PID。每個查詢只取第一頁，如有 `next_cursor`，請用相同工具接續查詢。程序的 `stdout` 內含 JSON，核對 `start_ticks` 可避免混淆重複使用的 PID。整卡取樣和程序取樣的時間不同，單靠顯存占用無法判定運算量。

### 桌面 Agent 管理模式

預設使用一般桌面帳號。系統管理員可在 `/etc/agenticos/desktop-agent-root` 指定單一官方程式名稱（`codex`、`claude` 或 `agy`），重新開啟對應的互動桌面後，標題列會標示 **ROOT**。設定檔與其目錄須由 root 擁有，群組與其他使用者不可寫入。程式須安裝在受保護的 `/usr/local/bin`。

此模式使用獨立的 `/root` 家目錄，需在該環境登入。Agent 與它啟動的程序可能變更整台設備的資料和設定，官方 App 的命令審核與沙箱規則仍然適用。若要恢復一般權限，請移除該設定檔並重新開啟桌面 Agent。

## Android 應用程式（實驗功能）

用 `agenticos --android --check 檔案.apk --json` 檢查 APK 或 XAPK 的套件資訊與原生架構。這個指令不會執行應用程式，也不驗證簽章。用 `agenticos --android --status --json` 查看執行環境。預設建置透過 Waydroid 開啟應用程式，需要另備相容的 Android 環境。

[Android 16 測試映像](docs/waydroid-android16.md)與[直接執行相容層](docs/android-direct.md)分別記錄兩條開發路線。後者須另以 `android-reference` 功能建置。

## 系統架構

Linux 核心負責硬體與程序管理。原生 C 桌面負責視窗、觸控與繪圖，Rust 服務管理對話、AI 供應商、App 與系統工具。App 可以使用原生控制項、WebView 或 Vulkan 視圖。桌面與工具透過簽章 APK 更新，系統會依架構與板型選擇套件。[架構、建置與驗證](TECHNICAL.md) · [簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [第三方授權](assets/NOTICE.txt)

## 線上更新

從左上系統選單開啟「軟體更新」即可檢查更新。簽章索引列出最近五個 OTA 版本，以及各版的安裝媒體與套件。[簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json)

**0.26.1216 build 1741 · ISO / OTA · 雲端 Agent、終端機與 Office**

桌面可切換帳號、金鑰與本地模型。Office 可從終端機安裝轉檔工具，SVG 由看圖程式開啟，PDF 可用獨立閱讀器。新增旅費試算。

共用帳號 `agenticos` 在內建終端機使用 `sudo` 執行一般指令時，預設以 root 執行。原有密碼驗證及權限規則仍有效。可用 `sudo id -u` 確認結果為 `0`。

**0.26.1215 build 1740 · OTA · Agent 對談與圖片編輯**

桌面 Agent 可選擇已安裝的模型、調整思維強度、貼上附件，並從對話選單重新命名或刪除對話。

切換到「圖片生成」可選擇尺寸。編輯圖片時，可在送出鍵旁開啟「維持臉部」和「維持姿勢」。連續生成會保留模型與尺寸，新圖不會自動沿用上一張的種子或臉部框選範圍。

ARM64 與 x64 請從「軟體更新」安裝後重新啟動。標準 ISO 沿用 build 0612。

**0.26.1215 build 1202 · OTA · YourDesk 遠端控制與試算表預測**

YourDesk 可設定預設密碼與常駐共享。從 Mac 連入時，⌘C 預設對應 Ctrl+C。串流依雙方能力優先使用 HEVC，再依序使用 H.264、JPEG。

[YourDesk 開源專案（GitHub）](https://github.com/VaderChen/YourDesk)

從[下載頁](https://github.com/VaderChen/YourDesk/releases/latest)取得 Windows 版（x64 或 ARM64，解壓縮即可執行）或 macOS 版（Apple 晶片，使用 DMG 安裝），即可與 AgenticOS 互連。在被控端設定預設密碼並開啟常駐共享，再於另一台裝置輸入被控端的裝置 ID 和密碼。

試算表可根據多筆數值填入線性趨勢，簡報可指定頁碼範圍放映。新增工時表、分帳、工作日計算和兩款水族箱螢幕保護。可用 `agenticos --plan-status --watch` 追蹤 Agent 計畫，或透過本機 MCP 按應用程式搜尋工具。

ARM64 和 x64 請從「軟體更新」安裝後重新啟動。使用 YourDesk 請另行更新對應架構的連線引擎。標準 ISO 沿用 build 0612。

**0.26.1214 build 1729 · OTA · 本地模型與網頁對話**

在「AI 供應商」選擇線上帳號後，可用 `agenticos --online-agents --desktop-login-status codex` 核對桌面登入狀態。也可將 `codex` 換成 `claude` 或 `agy`。輸出的 `scope` 表示這次查詢使用的身分，一般使用者只能查詢自己的狀態。管理員執行時會依桌面設定選擇帳號。若要比對一般推論使用的帳號，可執行 `agenticos --online-agents --login-status codex`。兩種查詢都只回報狀態，不輸出憑證。

「AI 供應商」將本地對話與圖片生成分開管理。圖片可選標準或高解析度，各有七種比例。已安裝網頁對話服務的 x64 設備，可在「本地」分別切換 HTTP 與 HTTPS，並查看開機設定和執行狀態。HTTP 未加密，建議使用 HTTPS。

活動監視器並列活動與非活動記憶體。Agent 計畫可驗收嚴格上下限，本機 MCP 可用 `chat_web_status` 查詢網頁服務。JSON 工具可反轉紀錄順序，表格工具支援大小寫轉換與整理空白。

ARM64 和 x64 請從「軟體更新」安裝後重新啟動。標準 ISO 沿用 build 0612。網頁對話服務另行安裝。

**0.26.1214 build 1057 · OTA · 背景桌面、日曆與跨表對帳**

按 Super + Tab 管理最多八個桌面。快速搜尋可用 F6 勾選程式，按 Shift + Enter 在背景開啟整組程式，或將已開啟的視窗一起搬到新桌面。

日曆可找空檔，表格工具可核對兩份資料並標示來源。Agent 可透過本機 MCP 查詢空檔、比對表格及調度背景視窗。Linux 會依近期 CPU 節流調整並行工作數。

ARM64 和 x64 請從「軟體更新」安裝後重新啟動。標準 ISO 沿用 build 0612。Apple App 原始碼新增 Metal 縮小抗鋸齒，需重新建置宿主 App。

**0.26.1213 build 0958 · OTA · 桌面工具與本機 MCP**

新增文字統計、時間戳轉換與單位換算。表格工具可篩選、分組和加總 CSV，JSON 工具可排序鍵名與轉換 JSONL。開發工具新增 SVN、diff 和 patch。

執行 `agenticos --local-tool --list` 可查看目前可用的工具。用 `agenticos --mcp` 啟動本機服務，讓受信任的 Agent 呼叫 CLI、已解鎖桌面與核心提供的工具。 [本機工具說明](apps/local-tools/README.md)

Apple App 原始碼同步更新 Metal 桌面繪圖。ARM64 和 x64 請從「軟體更新」安裝後重新啟動，標準 ISO 沿用 build 0612。

**0.26.1212 build 2113 · OTA**

Agentic Office 可指定頁碼範圍匯出 PDF。世界時鐘可比較同一時刻各城市的時間，碼表可匯出分圈 CSV，倒數計時器可重新開始。

在活動監視器依狀態篩選程序。Git 差異檢視可切換前後行數、跨頁跳到變更區塊及複製多行。終端機和本機 Agent 也能查詢程序狀態與差異統計。

從「軟體更新」安裝後重新啟動。這次更新適用於 ARM64 和 x86‑64，標準安裝 ISO 沿用 build 0612。

**0.26.1212 build 1729 · Agentic Office**

從「應用程式 → 生產力 → Agentic Office」開啟 Word 文件（DOCX）、Excel 試算表（XLSX）或 PowerPoint 簡報（PPTX）。可編輯並儲存原格式，或選「檔案 → 匯出 PDF」。匯出包含尚未儲存的編輯，原檔與復原紀錄會保留。同名 PDF 不會被覆蓋。

文件與簡報新增 16 色螢光筆。試算表可使用公式、命名範圍和多張工作表。複雜排版或缺少字型時，PDF 外觀可能與 Microsoft Office 有差異。

這是 Linux 桌面 OTA 更新。安裝 ISO 維持 0612，安裝後請從「軟體更新」更新並重新啟動。若缺少文件引擎或 Calc，請連網後在終端機執行下列指令。

```sh
sudo -u root /sbin/apk --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/main --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/community --wait 30 add python3 libreoffice-writer libreoffice-impress libreoffice-calc poppler-utils
```

**0.26.1211 build 1846** · Linux 桌面支援 Vulkan 直接取樣 MP4，毛玻璃與預覽可共用解碼畫格。RTX 同卡預設低功耗，桌布設定保留自動升頻。

**0.26.1211 build 1807** · 新版桌面會記住各程式的視窗位置、大小和貼齊狀態。音量滑桿右側可一鍵靜音或恢復原本音量。通知中心可依時間瀏覽、篩選未讀、標記已讀與清除通知，也能直接切換勿擾。活動監視器的「記憶體」頁面顯示即時用量、趨勢、配置及交換空間。

開發版可在通知中心的設定齒輪中選擇「勿擾排程」，設定每天或指定星期的開始和結束時間。終端可用 `agenticos --notification-schedule --help` 查閱操作方式。

桌面與 Rust 服務可顯示 Agent 的工具執行進度、接續長對話、在首次開機設定本地 AI，並在關機或重新啟動時顯示等待視窗。

x64 與 ARM64 使用 Linux LTS 核心。Chrome 和 WebView 在系統具備沙箱條件時可原生執行。調整 Chrome 視窗大小時，網站依內容區重新排版。P10 目前使用板級核心及相容模式。[三平台瀏覽器驗證與效能數據](TECHNICAL.md#webview-與-chrome-三平台實測)

本地模型啟動後，可從「本地 AI → 對外 API」選擇開放區網連線。開關預設關閉。啟用後，支援 OpenAI API 格式的用戶端可使用畫面顯示的網址與獨立金鑰。[本地 AI 對外 API](TECHNICAL.md#本地-ai-對外-api)
