![AgenticOS 雙斜框標誌](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS 是以 AI 助理為主畫面的 Linux 作業系統。你可以按下麥克風說出問題，也可以切到桌面，用鍵盤和滑鼠處理對話、查詢系統或開發 App。x64 與 ARM64 共用一套原生桌面和 Rust 服務。

**[下載安裝 ISO](#選擇安裝媒體)** · [快速安裝](#快速安裝) · [線上更新](#線上更新) · [桌面與應用程式](#桌面與應用程式) · [Apple App](#apple-app) · [技術手冊](TECHNICAL.md)

## 選擇安裝媒體

| 裝置 | 安裝方式 | 大小 |
| --- | --- | ---: |
| Intel 或 AMD 的 x64 UEFI 電腦、x64 虛擬機 | [x64 標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0344/AgenticOS-X64-standard.iso) | 781.3 MiB |
| ARM64 UEFI 虛擬機 | [ARM64 標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0344/AgenticOS-ARM64-standard.iso) | 788.4 MiB |
| Lenovo Tab P10（需 root、參考用） | [平板專用安裝、USB 救援與 OTA](ota/README.md) | 依板級套件而定 |
| Apple 晶片 Mac（macOS 14 以上） | [Apple App 原型（Xcode 建置）](#apple-app) | 依建置內容而定 |
| iPad（iPadOS 17 以上） | [Apple App 原型（Xcode 簽署與實機安裝）](#apple-app) | 依建置內容而定 |

兩份 ISO 均已在對應架構的 UEFI 虛擬機開啟圖形化安裝精靈。P10 使用專用核心與開機映像，從內部 eMMC 啟動。

## 線上更新

從左上系統選單開啟「軟體更新」即可檢查更新。簽章索引列出最近五個 OTA 版本，以及各版的安裝媒體與套件。[簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json)

**0.26.1211 build 1846** · Linux 桌面支援 Vulkan 直接取樣 MP4，毛玻璃與預覽可共用解碼畫格。RTX 同卡預設低功耗，桌布設定保留自動升頻。

**0.26.1211 build 1807** · 新版桌面會記住各程式的視窗位置、大小和貼齊狀態。音量滑桿右側可一鍵靜音或恢復原本音量。通知中心可依時間瀏覽、篩選未讀、標記已讀與清除通知，也能直接切換勿擾。活動監視器的「記憶體」頁面顯示即時用量、趨勢、配置及交換空間。

桌面與 Rust 服務可顯示 Agent 的工具執行進度、接續長對話、在首次開機設定本地 AI，並在關機或重新啟動時顯示等待視窗。

x64 與 ARM64 使用 Linux LTS 核心。Chrome 和 WebView 在系統具備沙箱條件時可原生執行。調整 Chrome 視窗大小時，網站依內容區重新排版。P10 目前使用板級核心及相容模式。[三平台瀏覽器驗證與效能數據](TECHNICAL.md#webview-與-chrome-三平台實測)

本地模型啟動後，可從「本地 AI → 對外 API」選擇開放區網連線。開關預設關閉。啟用後，支援 OpenAI API 格式的用戶端可使用畫面顯示的網址與獨立金鑰。[本地 AI 對外 API](TECHNICAL.md#本地-ai-對外-api)

## 快速安裝

準備至少 **12 GiB 的安裝空間**。ISO 可離線安裝基本系統，其餘套件在開機後連線補裝。在虛擬機中，將對應架構的 ISO 掛為光碟，並新增一顆空白虛擬磁碟。

1. 以 UEFI 從安裝媒體開機。精靈頁首可切換繁體中文、英文、日文及韓文，也可開啟既有網路設定。系統會沿用 Live 環境已儲存的 Wi‑Fi。設定本機管理員名稱與密碼，這組帳密供桌面解鎖及 SSH 登入使用。
2. 儲存帳密後，精靈會開啟「AI 供應商」。選擇 OpenAI、Claude 或自訂 Responses API，輸入金鑰後選擇預設模型。也可以按「稍後設定」，安裝後從「系統設定 → 連線 → AI 供應商」補上。
3. 選擇是否安裝 GCC、G++、Rust 與 Cargo，再選擇目標磁碟。若磁碟已裝有 Windows，可選「保留 Windows」，使用同一顆 GPT 磁碟上至少 12 GiB 的連續未配置空間。選「清除整顆磁碟」時，請在對話框核對目標，再按「立即安裝」。開發工具日後也可從「系統設定 → 系統 → 開發工具」安裝。
4. 安裝完成後移除安裝媒體，讓系統自動重新開機。也可事先關閉自動重啟開關。首次開機若尚未連網，桌面會引導設定 Wi-Fi。日後可從左上系統選單開啟「軟體更新」。

想在本機執行 Agent，可在安裝時略過線上供應商，於首次開機的「本地 AI」視窗選擇模型，也可從「系統設定 → 連線 → AI 供應商 → 本地 AI」開啟。可選 Qwen3、Qwen4-35B-A3B 或 Inkling 2 Mini。Inkling 的權重約 16.4 GiB，建議配備 24 GiB RAM。安裝精靈會顯示下載與驗證進度，確認所選模型可用後才啟用。[模型安裝與實測](TECHNICAL.md#linux-安裝媒體與套件來源)

## 桌面與應用程式

| 想做的事 | 從哪裡開始 |
| --- | --- |
| 使用傳統桌面 | 從左上系統選單切換至「傳統桌面」。用桌面圖示或 Dock 開啟工具，在桌布空白處按右鍵選「更換桌布」。 |
| 調整圖示大小 | 在 Dock 設定中將「圖示大小」調為 16–64 px。桌面捷徑會同步縮放，名稱底框會依圖示大小與文字寬度調整，並在圖示下方置中。 |
| 用語音問一個問題 | 在對話模式點右下角的麥克風開始收音。「流光字幕」是預設外觀，齒輪可切換。開機時麥克風預設關閉。也可從 Dock 的「快速詢問」直接進入臨時對話。內容只保留在記憶體中，最多 30 分鐘，助理模式的歷史紀錄只列一般對話。 |
| 繼續先前的對話 | 從左上系統選單切換至「助理模式」，可查看對話歷史、閱讀 Markdown 與數學公式，或開啟其他視窗。視窗標題列顯示助理名稱，對話上方顯示連線狀態。 |
| 整理助理的對話紀錄 | 從對話旁的「⋯」封存。搜尋對話時按 F6 可找回並還原。終端機可用 `agenticos --conversation-search --archived` 查詢。 |
| 了解裝置狀態 | 點狀態列的網路圖示查看 Wi-Fi 或有線連線。從系統選單開啟「活動監視器」，可按 PID 查看 CPU、記憶體與 I/O 活動。 |
| 複製或貼上文字 | 在系統輸入欄位按滑鼠右鍵，或使用 Ctrl+C、Ctrl+V。螢幕鍵盤由狀態列鍵盤圖示切換。可在「剪貼簿記錄」釘選常用文字，或只清除未釘選的項目。VirtualBox 可在「裝置」選單開啟共用剪貼簿。 |
| 用終端機複製或貼上文字 | 用 `agenticos --clipboard-text set` 接收管線中的 UTF-8 文字，用 `agenticos --clipboard-text get` 讀回桌面的剪貼簿文字。 |
| 尋找檔案或查看 Git 變更 | 在檔案清單按 F3 可用檔名開頭定位，按 F8 可勾選多個項目。開啟「Git 狀態 → 提交紀錄」，選取一筆提交即可查看變更的檔案。 |
| 依檔案條件搜尋文字 | 在檔案管理員按 Ctrl+Shift+F，輸入文字及選填條件，例如 `ext:log depth:2`。可預覽命中行、儲存搜尋，或在終端機用 `--files search-content` 執行。 |
| 驗證下載檔案 | 在檔案管理員對 `SHA256SUMS` 或 `.sha256` 開啟「取得資訊」，選「驗證 SHA-256 清單」。終端機可用 `agenticos --files verify-sha256 SHA256SUMS`。 |
| 使用觸控板 | 單指移動指標、輕點或按下點選，兩指上下滑動捲動，兩指輕點開啟右鍵選單。速度與捲動方向沿用「系統設定 → 滑鼠」。 |
| 調整實體鍵盤輸入 | 在「系統設定 → 語言與輸入」設定慢速鍵、防連按及暫留按鍵。 |
| 查找 Agent 共用記憶 | 開啟「系統設定 → 系統 → 全局記憶」，點搜尋圖示即可查詢鍵名或內容。 |
| 輸入 Agent 所需的憑證 | Agent 可預填項目名稱與連線資訊，並開啟「憑證金庫」讓你在本機輸入帳密或金鑰。 |
| 建立自己的 App | 在桌面對話輸入「做一個待辦清單 App」，再從「應用程式」開啟或卸載。也可以匯入既有的 `.aosapp`。[計算機範例](apps/calculator.aosapp) · [3D 檢視器範例](apps/solid.aosapp) |

## Apple App

AgenticOS Apple App 是供 Apple 晶片 Mac（macOS 14 以上）與 iPad（iPadOS 17 以上）使用的開發原型。可在 App 內安裝和啟動獨立的 ARM64 Linux 桌面環境，以鍵鼠、觸控或語音操作。AI 可連接 OpenAI 相容的 Responses API，也可用 llama.cpp 執行本機 GGUF 模型。 [建置方式、iPad 實機安裝與支援範圍](apple-app/README.md)

## 系統架構

Linux 核心負責硬體與程序管理。原生 C 桌面負責視窗、觸控與繪圖，Rust 服務管理對話、AI 供應商、App 與系統工具。App 可以使用原生控制項、WebView 或 Vulkan 視圖。桌面與工具透過簽章 APK 更新，系統會依架構與板型選擇套件。[架構、建置與驗證](TECHNICAL.md) · [簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [第三方授權](assets/NOTICE.txt)
