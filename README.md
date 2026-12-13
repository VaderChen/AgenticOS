![AgenticOS 雙斜框標誌](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS 原創程式碼採用 [MIT 授權](LICENSE)。[第三方元件](assets/NOTICE.txt) 各自適用原授權條款。

AgenticOS 是以 AI 助理為主畫面的 Linux 作業系統。你可以按下麥克風說出問題，也可以切到桌面，用鍵盤和滑鼠處理對話、查詢系統或開發 App。x64 與 ARM64 共用一套原生桌面和 Rust 服務。

**[下載安裝 ISO](#選擇安裝媒體)** · [快速安裝](#快速安裝) · [線上更新](#線上更新) · [桌面與應用程式](https://vaderchen.github.io/AgenticOS/desktop.html) · [Apple App](#apple-app) · [技術手冊](TECHNICAL.md)

## 選擇安裝媒體

| 裝置 | 安裝方式 | 大小 |
| --- | --- | ---: |
| Intel 或 AMD 的 x64 UEFI 電腦、x64 虛擬機 | [x64 標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0612/AgenticOS-X64-standard.iso) | 781.3 MiB |
| ARM64 UEFI 虛擬機 | [ARM64 標準 ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0612/AgenticOS-ARM64-standard.iso) | 788.4 MiB |
| Lenovo Tab P10（需 root、參考用） | [平板專用安裝、USB 救援與 OTA](ota/README.md) | 依板級套件而定 |
| Apple 晶片 Mac（macOS 14 以上） | [Apple App 原型（Xcode 建置）](#apple-app) | 依建置內容而定 |
| iPad（iPadOS 17 以上） | [Apple App 原型（Xcode 簽署與實機安裝）](#apple-app) | 依建置內容而定 |

兩份 ISO 均已在對應架構的 UEFI 虛擬機開啟圖形化安裝精靈。P10 使用專用核心與開機映像，從內部 eMMC 啟動。

## 線上更新

從左上系統選單開啟「軟體更新」即可檢查更新。簽章索引列出最近五個 OTA 版本，以及各版的安裝媒體與套件。[簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json)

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
sudo apk --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/community add libreoffice-writer libreoffice-impress libreoffice-calc python3 poppler-utils
```

**0.26.1211 build 1846** · Linux 桌面支援 Vulkan 直接取樣 MP4，毛玻璃與預覽可共用解碼畫格。RTX 同卡預設低功耗，桌布設定保留自動升頻。

**0.26.1211 build 1807** · 新版桌面會記住各程式的視窗位置、大小和貼齊狀態。音量滑桿右側可一鍵靜音或恢復原本音量。通知中心可依時間瀏覽、篩選未讀、標記已讀與清除通知，也能直接切換勿擾。活動監視器的「記憶體」頁面顯示即時用量、趨勢、配置及交換空間。

開發版可在通知中心的設定齒輪中選擇「勿擾排程」，設定每天或指定星期的開始和結束時間。終端可用 `agenticos --notification-schedule --help` 查閱操作方式。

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

Qwen4 和 Inkling 可在本機思考與回答，也可用 Qwen-Image 或 Z-Image Turbo 生圖。Strata 與快速生圖由你選擇。快速模式可能改變圖片細節。Radeon 8060S 也可選用[縮小版 Inkling 草稿](docs/local-ai/2026-12-12/matched-draft-size.md)，兩輪測試的整題速度均提升約 31%，實際效果因題目而異。查看[各平台的生成速度與等待時間](docs/local-ai/2026-12-12/matched-overview.md)。

## Apple App

AgenticOS Apple App 是供 Apple 晶片 Mac（macOS 14 以上）與 iPad（iPadOS 17 以上）使用的開發原型。可在 App 內安裝和啟動獨立的 ARM64 Linux 桌面環境，以鍵鼠、觸控或語音操作。AI 可連接 OpenAI 相容的 Responses API，也可用 llama.cpp 執行本機 GGUF 模型。 [建置方式、iPad 實機安裝與支援範圍](apple-app/README.md)

## 系統架構

Linux 核心負責硬體與程序管理。原生 C 桌面負責視窗、觸控與繪圖，Rust 服務管理對話、AI 供應商、App 與系統工具。App 可以使用原生控制項、WebView 或 Vulkan 視圖。桌面與工具透過簽章 APK 更新，系統會依架構與板型選擇套件。[架構、建置與驗證](TECHNICAL.md) · [簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [第三方授權](assets/NOTICE.txt)
