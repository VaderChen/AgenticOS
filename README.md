![AgenticOS 雙斜框標誌](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS 是以 AI 助理為主畫面的 Linux 作業系統。你可以按下麥克風說出問題，也可以切到桌面，用鍵盤和滑鼠處理對話、查詢系統或開發 App。x64 與 ARM64 共用一套原生桌面和 Rust 服務。

**[下載安裝 ISO](https://github.com/VaderChen/AgenticOS/releases/latest)** · [快速安裝](#快速安裝) · [線上更新](#線上更新) · [桌面與應用程式](#桌面與應用程式) · [技術手冊](TECHNICAL.md)

## 選擇安裝媒體

| 裝置 | 安裝媒體 | 大小 |
| --- | --- | ---: |
| Intel 或 AMD 的 x64 UEFI 電腦、x64 虛擬機 | [x64 標準 ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/X64/standard/AgenticOS-X64-standard.iso) | 358.3 MiB |
| ARM64 UEFI 虛擬機 | [ARM64 標準 ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/ARM64/standard/AgenticOS-ARM64-standard.iso) | 381.4 MiB |
| Lenovo Tab P10（需 root、參考用） | [平板專用安裝、USB 救援與 OTA](ota/README.md) | 依板級套件而定 |

標準 ISO 為 **0.26.1203 build 1507**。兩份 ISO 均已在對應架構的 UEFI 虛擬機開機，驗證到安裝精靈的開發工具選擇頁。P10 使用專用核心與開機映像，從內部 eMMC 啟動。[安裝媒體 Release](https://github.com/VaderChen/AgenticOS/releases/tag/v0.26.1203-build.1507)

## 線上更新

從左上系統選單開啟「軟體更新」可查看 **0.26.1204 build 0444**。Vulkan 合成器可一次提交多個小區域，Chrome 與原生 App 視窗也會略過已被內容覆蓋的背景繪製。Chrome 加快捲動畫格的解碼，Chrome 與 WebView 會在閒置後釋放解碼暫存。背景計畫保存中間成果，並支援中止執行中的模型請求與主機查詢。Agent 可透過 `agenticos-monitor cpu-cgroup --json` 查詢 CPU 額度與節流，系統也提供 `taskset`、`chrt`、`ionice` 與 `renice`。 [簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json)

桌面與 Rust 服務可顯示 Agent 的工具執行進度、接續長對話、在首次開機設定本地 AI，並在關機或重新啟動時顯示等待視窗。

x64 與 ARM64 的 OTA 核心維持 Linux **6.18.66 LTS**。Chrome 和 WebView 在系統具備沙箱條件時可原生執行。P10 目前使用板級核心及相容模式。[三平台瀏覽器驗證與效能數據](TECHNICAL.md#webview-與-chrome-三平台實測)

## 快速安裝

準備可連網的環境與一顆至少 **12 GiB 的空白磁碟**。在虛擬機中，將對應架構的 ISO 掛為光碟，另建一顆空白虛擬磁碟供安裝使用。

1. 以 UEFI 從安裝媒體開機。在「本機管理員」設定帳號與密碼，這組帳密供桌面解鎖及 SSH 登入使用。
2. 儲存帳密後，精靈會開啟「AI 供應商」。選擇 OpenAI、Claude 或自訂 Responses API，輸入金鑰後選擇預設模型。也可以按「稍後設定」，安裝後從「系統設定 → 連線 → AI 供應商」補上。
3. 選擇是否安裝 GCC、G++、Rust 與 Cargo，再核對目標磁碟，按下確認後開始寫入。開發工具日後也可從「系統設定 → 系統 → 開發工具」安裝。
4. 安裝完成後，移除安裝媒體，從系統碟重新開機。日後由左上系統選單開啟「軟體更新」，檢視更新內容，確認後可看到下載與安裝進度。

## 桌面與應用程式

| 想做的事 | 從哪裡開始 |
| --- | --- |
| 用語音問一個問題 | 在對話模式點右下角麥克風開始收音。開機時麥克風預設關閉。臨時對話保留 30 分鐘，桌面歷史紀錄只列一般對話。 |
| 繼續先前的工作 | 從左上系統選單切換至「桌面模式」，可回到對話歷史、閱讀 Markdown 與數學公式，或開啟其他視窗。 |
| 了解裝置狀態 | 點狀態列的網路圖示查看 Wi-Fi 或有線連線。從系統選單開啟「活動監視器」，可按 PID 查看 CPU、記憶體與 I/O 活動。 |
| 建立自己的 App | 在桌面對話輸入「做一個待辦清單 App」，再從「應用程式」開啟或卸載。也可以匯入既有的 `.aosapp`。[計算機範例](apps/calculator.aosapp) · [3D 檢視器範例](apps/solid.aosapp) |

## 系統架構

Linux 核心負責硬體與程序管理。原生 C 桌面負責視窗、觸控與繪圖，Rust 服務管理對話、AI 供應商、App 與系統工具。App 可以使用原生控制項、WebView 或 Vulkan 視圖。桌面與工具透過簽章 APK 更新，系統會依架構與板型選擇套件。[架構、建置與驗證](TECHNICAL.md) · [簽章版本索引](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [第三方授權](assets/NOTICE.txt)
