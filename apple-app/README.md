# AgenticOS Apple App 原型

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

macOS 與 iPadOS 共用啟動選單、環境管理和 ARM64 Linux 使用者空間相容層，直接啟動發行套件內的 `agenticos-desktop` ELF。macOS 在安裝時驗證並解包 APK。iPadOS 使用建置時從已簽章 APK 解出的資料包，App 安裝時核對資料包及 ELF 的 SHA-256。

## 目前功能

- ARM64 桌面會在各個環境中記住程式視窗的位置、大小與貼齊狀態。活動監視器會透過 macOS 的 Mach 計數器顯示用量、匿名頁面、常駐及壓縮記憶體，並在主機提供資料時顯示交換空間。

- 從「安裝 AgenticOS ARM64」可安裝多套 AgenticOS ARM64 環境並個別啟動。每套有自己的 `linux-root`、AgenticFS 資料卷和對話紀錄，存於 App 的 Application Support `AgenticOS/Environments/<UUID>`。桌面的「電源 → 立即關機」會結束本次 Linux 工作階段並回到系統環境選單。刪除前會顯示所選環境的確認視窗。
- Linux 執行層用 Unicorn 執行 CPU 指令。專案實作 ELF 載入、Linux 系統呼叫轉接、隔離檔案路徑及 `fbdev`、`evdev` 裝置。macOS 與 iPadOS 都在 App 程序內執行 Linux 相容層，透過圖形工作程序 ABI 將桌面合成、對話光帶和三角形場景提交給 Metal。相容層和 Metal 共用畫素記憶體，AppKit 與 UIKit 各自轉送平台輸入。 [Unicorn API](https://github.com/unicorn-engine/unicorn/blob/master/include/unicorn/unicorn.h) · [在 iOS 嵌入 Python](https://docs.python.org/3.14/using/ios.html)
- 測試覆蓋原始桌面程式的視窗、對話光帶、主控台鍵鼠和資料卷。Linux 透過標準 rtnetlink 與 sysfs 列舉有線介面 `eth0`，IPv4／IPv6 的 TCP 與 UDP socket 由 Apple 系統處理。DNS 與可讀取的路由資訊取自 Apple 系統。iPad 的 Wi‑Fi 與實體網路連線由 iPadOS 管理。
- 桌面麥克風與工具列的「語音對話」使用裝置麥克風。iPadOS 26、macOS 26 以上會在首次使用時下載所選語言的裝置端語音模型，之後可離線辨識。工具列的「朗讀回覆」透過系統音訊輸出。ARM64 Linux 程式可使用 ALSA `hw:0,0` 的交錯 16 位元 PCM 播放與錄音，App 透過 Apple Audio Queue 使用系統選定的輸出與輸入。錄音須先在 Apple 系統設定授予 App 麥克風權限。
- ALSA 的 `MMAP_INTERLEAVED` 可讓 Linux 程式直接存取 Apple 音訊佇列使用的 PCM 環形緩衝區，省去在相容層複製樣本。應用程式可透過 `snd_pcm_mmap_begin`、`snd_pcm_mmap_commit` 管理讀寫範圍，原有的 ALSA 讀寫模式也可使用。[ALSA 直接存取](https://www.alsa-project.org/alsa-doc/alsa-lib/group___p_c_m___direct.html) · [PCM 測試程式](Guest/alsa-mmap-smoke.c)
- ARM64 Linux 程式可透過 `fork`、`posix_spawn` 及 `execve` 啟動客體內的 ELF 或有已安裝直譯器的腳本，透過管線交換資料，並用 `waitpid` 取得結束狀態。服務管理及完整 `agenticos --linux-desktop` 服務程序仍在開發中。
- iPadOS 的 ARM64 執行層透過 Darwin `vm_copy` 處理 `fork()`。父子程序的私有映射共享完整宿主頁，任一方寫入時分離。共用映射依原有 Linux 語意保留。不符合宿主頁對齊、權限或執行層要求的範圍仍逐段複製。設定 `AGENTICOS_PROFILE_FORK=1` 可在 `desktop.log` 查看 `snapshot_bytes`，再加上 `AGENTICOS_COPIED_FORK=1` 可對照逐段複製路徑。[Apple 記憶體配置說明](https://developer.apple.com/library/archive/documentation/Performance/Conceptual/ManagingMemory/Articles/MemoryAlloc.html)
- 桌面內建的「終端機」透過 App 提供的 Linux `/dev/ptmx` 啟動客體 shell，支援鍵盤輸入、回顯、管線、視窗尺寸變更與 Ctrl+C。App 會在缺少時安裝隨附的 ARM64 BusyBox 和 `/bin/sh`，並補上使用者目錄。終端機建立的檔案隨各環境保存。BusyBox 的原始碼、授權及 Alpine 套件來源隨 App 封裝。[BusyBox 授權](https://busybox.net/license.html)
- 「模型設定 → 本地 AI」可從 AgenticOS 模型目錄下載適合裝置記憶體的 GGUF。App 核對檔案大小與 SHA-256，並透過內建 llama.cpp 執行推論。支援 Metal 的 Apple 裝置會將模型運算交給 GPU。權重由同一部裝置的環境共用，對話紀錄由各環境分別儲存。支援此功能的模型可在同一對話中重用已算過、且仍與輸入相符的 token 前綴。切換對話會建立新的推論上下文，進入背景會釋放快取。
- 模型設定接受 OpenAI 相容的 `/v1/responses` API。一般連線使用 HTTPS，Mac 本機模型可用 `http://127.0.0.1`。API 金鑰只保留在目前程序的記憶體中。
- 在已啟動 Linux 桌面的對話中，Responses API 模型預設可使用客體提供的唯讀與資料運算工具。例如「檢查前景與背景的色彩對比」、「統計這段文字的字頻」、「目前系統可分配多少工作執行緒？」、「用商品編號合併兩份 CSV」或「依 id 比較兩份 JSON 清單」。工具執行時，桌面會顯示工具名稱。結果會送回所選的模型服務，並存入對話紀錄。工具紀錄不占用桌面顯示的 24 則訊息。直接載入 GGUF 的推論路徑維持原有行為。
- Mac 和 iPad 的「模型設定」提供「串流顯示回覆」，預設關閉。開啟後，Responses API 的文字會先在對話視窗或桌面首頁顯示，預覽更新間隔至少 80 毫秒。只顯示回覆文字或拒答內容。一般 JSON 與串流每次最多讀取 8 MiB。服務若直接回傳一般 JSON，App 會讀取同一次請求的回覆。服務若拒絕串流，請關閉選項再送出。
- 串流中的工具要等到 `response.completed` 才能執行。App 會核對工具位置、識別碼、名稱及結束事件中的參數。若有非空的 `response.function_call_arguments.delta`，每個呼叫的片段必須依序組成完成事件中的完整參數，包含空白與跳脫字元。呼叫交錯時按各自的識別碼或輸出位置核對。若片段對不上、無法唯一辨認呼叫，或有任何一筆參數不是 JSON 物件，整批都不會執行。只送出完整呼叫的模型也可使用。
- 按下「停止回覆」、串流中斷或驗證失敗時，預覽會清除，未完成的對話不會寫入歷史。停止不會撤銷已執行的工具操作。
- Responses 模型在同一輪提出多項請求時，App 會先檢查整批呼叫識別碼和工具名稱。連續的唯讀請求可以並行，相同工具且參數的 UTF-8 位元組完全相同時只執行一次，結果依呼叫順序回傳。遇到變更顯示設定或啟動背景程式時，App 會先等前面的查詢完成，再單獨執行該操作。操作後的查詢會重新取樣。
- 每輪送出模型請求前，App 會記錄主機 CPU 的累計使用時間。收到多項獨立唯讀工具請求時，App 依這段期間的閒置比例估算可用核心數，並與溫度、低耗電模式及記憶體壓力的限制取最低值。平時最多並行四項，低耗電、高溫或記憶體警告時最多兩項，CPU 滿載、溫度或記憶體壓力危急時一次一項。取樣間隔太短或取不到資料時，沿用該輪上次的 CPU 估算。沒有估算值時，仍套用其他限制。
- 只要還有工具排隊，App 就會在收到結果時及每隔約 250 毫秒重新評估。若第一項仍在等磁碟或客體回覆，資源恢復後可先派下一項。額度降低時會等執行中的工作完成再補位。取消會停止派送後續請求，已送出的工作可能繼續完成。沒有排隊工作時不會定期取樣。
- ARM64 客體將唯讀工具交給背景執行緒，桌面事件迴圈負責收件與回覆。執行中和排隊中的工作合計最多八項，超額時只回覆該筆忙碌。客體依[資源調度規則](../docs/agent-resource-dispatch.md)分配一至四個名額。若仍有工作排隊且尚未達四項，等待期間每 250 毫秒重新檢查額度。無法建立執行緒時，桌面迴圈會直接完成該項。相容層採用交錯排程，實際耗時視工作和主機負載而定。
- 工具清單按 UTF-8 位元組數分頁，每則訊息含識別碼最多 16 KiB。Apple App 取得所有頁面後才快取清單。若續頁位置不符、名稱重複或缺頁，該次對話會略過客體工具。舊版客體的單頁清單仍可使用。單次工具的參數和結果各自受訊息上限限制，較大的資料可在客體內直接使用 CLI 或本機 MCP。
- 資料處理工具包含表格轉換、查詢、跨表查找、JSON 鍵名與路徑查詢、合併、產生及套用 JSON Patch、依鍵比對紀錄，以及[文字比對與正反向套用差異](../apps/text-diff/README.md)。這些操作只處理輸入文字，不會修改原始檔案。
- 檔案管理員的「條件」頁可[加選、取消勾選或只保留符合條件的項目](../docs/file-selection.md)。本機 Mac App 的 `file-refine-a` 測試使用獨立的 1280 × 720 桌面，檢查套用四種操作後的狀態列及測試檔案內容。
- 在[檔案管理員的搜尋條件](../docs/file-search.md)可用 `created:today` 等建立日期條件。Apple 使用者空間依 [Linux statx 的欄位定義](https://github.com/torvalds/linux/blob/master/include/uapi/linux/stat.h)填入建立時間，優先取用 [Python 提供的整數奈秒](https://docs.python.org/3/library/os.html#os.stat_result.st_birthtime_ns)，舊版可改讀浮點秒。虛擬節點沒有此資料時，保留缺值。已設定下方的 `LIBUNICORN_PATH` 與 `PYTHONPATH` 時，可用 `python3 -B Scripts/guest-statx-smoke.py` 核對時間欄位。
- 在檔案管理員可[依日期批次更名](../docs/file-date-rename.md)。Apple 相容層把 [Linux 的 `RENAME_NOREPLACE`](https://man7.org/linux/man-pages/man2/rename.2.html) 對應到 [Darwin 的 `RENAME_EXCL`](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/man/man2/rename.2)。更名時由檔案系統直接檢查目標是否已被占用。若磁碟不支援排他更名，操作會回報失敗。
- 開啟目錄及禁止跟隨符號連結的旗標依 [Linux ARM64 定義](https://github.com/torvalds/linux/blob/master/arch/arm64/include/uapi/asm/fcntl.h)解讀。客體要求取得本機連結本身的中繼資料時，使用 [Darwin 的連結與事件描述元旗標](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/fcntl.h)。即使連結目標不存在，仍可比對連結自己的建立時間。外部磁碟沿用原有的連結限制。
- 客體尚未啟動或版本不支援工具查詢時，模型仍可呼叫 `linux_uname`，由 Swift 執行層載入安裝內的靜態 ARM64 ELF。執行層提供該工具所需的 A64 指令與 Linux ABI `uname`、`write`、`exit`，並將結果回送模型。 [Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst) · [Linux 系統呼叫慣例](https://man7.org/linux/man-pages/man2/syscall.2.html)

## 瀏覽 Responses API 的模型

在 Mac 或 iPad 開啟「模型設定」，填寫 API 基底網址和服務要求的金鑰。按「瀏覽模型」會向該網址下的 `models` 送出一次 GET。可在取得清單前留空模型名稱。輸入部分名稱可在本機搜尋，按「重新整理」會重讀服務。點模型只會填入表單，按「儲存」才切換。取消會停止查詢並保留原先選擇。更改網址會清空表單中的金鑰。

使用 [LocalAI 的模型清單](https://github.com/mudler/LocalAI/blob/master/core/http/endpoints/openai/list.go) 時，例如 Mac 上的本機服務，請填 `http://127.0.0.1:8080/v1`。App 從 `data[].id` 讀取名稱，清單中也可能有語音或嵌入模型。對話另需服務支援 `/v1/responses`，使用工具時也須模型支援工具呼叫。若服務沒有提供清單或無權列出模型，可在原表單手動輸入。iPad 上的 localhost 指 iPad 本身，跨裝置連線請使用 HTTPS。

### Mac 命令列與本機 MCP

使用包含此功能的 Mac App 執行檔。下列指令只讀取清單，無須先開啟 Linux 桌面。

```sh
APP="/Applications/AgenticOS.app/Contents/MacOS/AgenticOS"
"$APP" --provider-models --base-url http://127.0.0.1:8080/v1 --query qwen --limit 5
"$APP" --provider-mcp --base-url http://127.0.0.1:8080/v1
```

需要驗證時，透過啟動程序的環境變數 `AGENTICOS_PROVIDER_API_KEY` 傳入金鑰。命令列與 MCP 不讀取圖形介面的金鑰、模型或對話。MCP 服務只提供 `apple_provider_models`，網址由啟動命令指定，工具呼叫端無法更換服務或金鑰。啟動及列舉工具時都不會連到供應商，只有實際查詢才會連線。這是獨立的標準輸入輸出服務，原有的 `--mcp` 和 `--conversation-mcp` 不會增加對外查詢。

例如，可在 Codex 的 MCP 設定加入以下項目，將執行檔和基底網址調整為實際位置。

```toml
[mcp_servers.agenticos_models]
command = "/Applications/AgenticOS.app/Contents/MacOS/AgenticOS"
args = ["--provider-mcp", "--base-url", "http://127.0.0.1:8080/v1"]
```

使用 `{}` 取得前 20 筆，或傳入 `{"query":"qwen","limit":5}`。欄位可省略，`query` 最多 256 個 Unicode 純量，搜尋不分大小寫，`limit` 可指定 1 至 100。CLI 使用同名的 `--query`、`--limit` 與 `--cursor`。回傳的 `total` 是去重後的模型總數，`matched` 是符合條件的筆數，`data` 列出當頁的 `id`。保留原本的搜尋條件，將 `next_cursor` 交給下一次的 `cursor`，直到收到 `null`。每次呼叫皆重讀清單。若命中清單或條件改變，請從第一頁重查。分頁參考 [Codex App Server 的 model/list](https://developers.openai.com/codex/app-server#list-models-modellist)，工具只回傳供應商實際列出的名稱。

每次只接受一份不超過 2 MiB 的完整 JSON 清單。服務回傳 `has_more: true` 時會提示清單不完整。依 Linux 供應商設定的名稱規則，保留 1 至 255 個可見 ASCII 字元且不含空格的名稱，區分大小寫去重並排序。空陣列表示尚未列出模型，有資料但全部無效時回報格式錯誤。查詢不跟隨重新導向，整次網路請求最多等候 15 秒。CLI 失敗時結束碼為非零，MCP 工具失敗時 `isError` 為真。

從專案根目錄使用獨立識別碼建置的 Debug App 執行 `python3 -B apple-app/Scripts/provider-models-smoke.py "$APP" --app-root "$TEST_ROOT" --codex`。測試以本機回環服務提供模型清單與兩輪 Responses，核對客體工具回覆、重新開啟後的紀錄、CLI 與 MCP。省略 `--codex` 可略過外部 Codex 程序，省略 `--app-root` 則不啟動圖形介面。

## 在對話裡連續處理資料

把 JSON 貼進對話後，可以請 Agent「取出 rows，保留 n 大於 2 的項目，按 n 由大到小取前兩筆，轉成 CSV，保留編號前導零」。支援工具呼叫的模型可用一次 `data_pipeline` 完成，只有最後的文字、UTF-8 位元組數和步數會作為工具結果回傳。原始對話與貼上的資料仍會送到選用的模型服務。

```json
{"rows":[{"id":"001","n":3},{"id":"002","n":12},{"id":"003","n":2}]}
```

本機 MCP 與 Apple 對話工具使用相同參數。`text` 是上面的 JSON 原文，`steps` 是下列陣列序列化後的字串，也可將這個字串直接傳給 CLI 的 `agenticos --transform`。

```json
[
  {"op":"select","pointer":"/rows"},
  {"op":"filter","pointer":"/n","test":"gt","value":"2"},
  {"op":"rank","pointer":"/n","limit":2},
  {"op":"table","from":"records","to":"csv","action":"convert"}
]
```

```csv
id,n
002,12
001,3
```

每次可串接 1 至 8 步，步驟字串最多 4,096 個 UTF-8 位元組。工具輸入文字最多 32 KiB，各步結果最多 256 KiB。Apple 客體的請求與回覆仍各受 16 KiB 訊息限制。任一步失敗就停止。此工具僅處理傳入的資料，不讀取檔案或其他對話的呼叫紀錄。

## 讓對話 Agent 在背景桌面啟動程式

啟動 Linux 桌面後，在 Mac 或 iPad 工具列的「桌面更新率」選單開啟「允許對話 Agent 查詢桌面與背景啟動程式」。這項權限預設關閉，與顯示設定權限分開。啟用後，支援此功能的 ARM64 客體會向 Responses 對話提供以下工具。舊版客體僅提供前兩項。

- `desktop_workspaces` 列出目前桌面、各桌面的視窗 ID 與最小化狀態。這些資訊會隨工具結果送往選用的模型服務。
- `desktop_open_background` 使用 `{"id":"calculator","target":"new"}` 在新背景桌面開啟計算機。也可將 `target` 設為其他既有桌面的編號字串。支援 `terminal`、`files`、`monitor`、`hardware`、`calculator`、`clock`、`text-editor` 和 `development`，含主桌面最多八個。
- `desktop_open_group` 使用 `{"ids":"terminal,files,development","target":"new"}` 在同一個背景桌面開啟終端機、檔案和開發工具。若任一程式已在其他桌面開啟，整組都會留在原狀。指定既有背景桌面時，只會補開缺少的程式。

可以直接說「先查詢桌面，在新的背景桌面開啟計算機，再確認目前桌面沒有切換」。若同時查詢系統資源與桌面清單，兩項查詢可並行，背景啟動會等兩項都完成後才執行。已在其他桌面開啟的程式會留在原位，對話工具不提供移窗、切換或關閉桌面。若啟動結果未確認，請先查詢桌面清單。關閉權限後，尚未送出的操作會被拒絕，已送出的操作可能繼續完成。

## macOS 影音播放

建置前請安裝 FFmpeg，或將 Xcode 的 `AGENTICOS_FFMPEG` 設成適用於目標架構的靜態執行檔絕對路徑。建置步驟會複製 FFmpeg 及非系統相依庫到 App 內，重新簽章並測試能否執行。發行二進位檔前請確認所用 FFmpeg 組態和各相依庫的授權條件。

Mac 封裝會對已複製的 FFmpeg、相依動態庫和 Unicorn 執行 `strip -x`，保留外部定義及原有架構。對於獨立啟動、沒有外掛依賴其匯出符號的執行檔，可明確指定 `embedded_macho.py --standalone`，以 `strip -u -r` 保留動態連結需要的符號。只有候選檔比較小時才換用它，接著依建置設定簽章。建置機上的原始工具和編譯產物仍保留原有符號。

從 `apple-app` 目錄執行 `sh Scripts/embedded-media-smoke.sh "/路徑/AgenticOS.app"` 可用指定 App 的 FFmpeg 製作本機測試片段，核對音訊播放、暫停、影片封裝轉換及重新編碼。省略 App 路徑時沿用本機開發環境。

播放音樂時可在上方切換封面、頻譜柱狀圖、聲線及兩者合併的顯示方式。播放控制列位於視窗下方，保留最多 10 點間距。

播放 FLAC、MP3 等音檔時，播放器會在背景分段解碼成暫存的 PCM 音訊，完成後開始播放。切換曲目或關閉播放器時會清除暫存檔。若預估解碼後超過 1 GiB、暫存空間不足或無法預解碼，掛載目錄的音樂會優先保留完整的本機原格式副本。原檔超過 1 GiB 或無法建立副本時才直接讀取來源檔，播放期間請保持磁碟連線。

使用耳機時，在「3D 空間音訊與 HRTF 測試」的「聲場高度」選擇「高、稍高、標準、稍低、低」其中一階，重新開啟媒體後生效。若聲音偏高，建議先選「稍低」。新版本會提高一般訊號的音量並限制峰值，第一次播放前可以先調低音量。

從專案根目錄執行 `sh apple-app/Scripts/long-media-smoke.sh 300 /Volumes/extSSD/測試目錄`，可在指定的可寫目錄建立五分鐘 MP3，用內嵌播放器原速播放，量測處理後的 PCM 再靜音。加上第三個參數 `compressed` 可測試原格式副本路徑。測試只清除自行建立的暫存目錄。

開啟 MKV 或 WebM 時，App 會把已授權的檔案交給 FFmpeg，優先保留原影像，必要時轉成 H.264 或改用雙聲道 AAC。轉換完成後才開始播放，長片需要較多時間與暫存空間。

Spotify 與 Netflix 各自使用暫存 WebView，分別保存於 `spotify.sealed` 與 `netflix.sealed`。各 AgenticOS 安裝環境在自己的 `Streaming` 目錄中保存加密的 HTTPS 持久 Cookie 和本機金鑰。此目錄使用擁有者專屬權限，與 Linux 憑證金庫分開。能讀取整個目錄的使用者也能取得金鑰，請勿分享該目錄。播放器不記錄登入密碼。網站登出、Cookie 到期或伺服器撤銷授權後，需要重新登入。

## 建置與使用

安裝與更新驗證共用一個 SHA-256 計算流程，分段讀取時使用 64 KiB 緩衝區。新環境的 AgenticFS 資料卷仍為 2 MiB。安裝時只寫入檔頭，其餘區域讀取時為零。支援稀疏檔案的磁碟可在實際寫入時才配置空間。既有資料卷維持原樣。Mac 安裝程序在啟動外部工具前註冊結束通知，先讀完工具輸出，再確認程序已結束並核對退出狀態。

### 多套環境的系統檔案

Mac 與 iPad 的內附套件在支援寫入時複製的磁碟上，可以沿用同一工作區中內容相符的系統檔案。每個環境都有獨立的檔案識別碼，未變更的區塊由 APFS 共享。寫入時只有變更的區塊需要額外空間。資料卷、家目錄、機器識別、偏好、對話和其他客體新增的資料各自保留。第一次安裝照常解包，不額外保存一套解開的範本。既有環境不會因開啟選單而重寫。

建置時，`Scripts/installation_catalog.py` 依 Mac 的已驗章 APK 解包內容或 iPad 的內附資料包產生 `installation-files.json`，將清單的 SHA-256 寫入輸出 App 的 `linux-release.json`。安裝時仍會檢查 APK 簽章或資料包雜湊。檔案和目錄以 App 內的清單為準，只讀取候選環境中的同名一般檔案。複製前後檢查型別、權限、檔案大小及修改時間，對實際複本逐檔核對 SHA-256，整批重用同一份讀取緩衝區。符號連結最後依清單另行建立。

任一檔案不合、來源路徑含符號連結、磁碟不支援複製或索引缺失時，都可以改用已驗證的原套件解包。套件本身未通過驗證時會中止安裝。同版內附套件更新會排除即將移除的舊環境。自選 ISO 和下載的 OTA 保留原解包流程。

在 `apple-app/` 執行 `sh Scripts/installation-storage-smoke.sh "$app"`，其中 `app` 指向已建置的 Mac App。測試先驗證簽章，再於獨立暫存目錄核對資料卷、重開與寫入。支援共享時另核對每個檔案的複製識別碼、獨占區塊、修改隔離、同版更新和解包回退。結束時移除測試環境。一般檔案的 `st_blocks` 可能在每個環境重複計入共享區塊，不能用兩套環境的目錄大小相加推算實際磁碟占用。

在已建置的 macOS App 執行 `python3 Scripts/fork-memory-smoke.py <AgenticOS.app>`，可核對多層子程序的私有頁、共用頁、頁面權限及 4 KiB 頁尾。

Mac 建置另需可用的 Cargo 與 Rust 1.97 或更新版本，最低版本以根目錄的 `Cargo.toml` 為準。建置階段依專案的 `Cargo.lock` 封裝原生工具。使用已封裝的 App 不需要另裝 Rust。

Mac 封裝腳本預設讓 Cargo 保留編譯外掛的符號，避免動態庫的連結資料未對齊。App 以獨立程序執行 `agenticos-apple-tools`，封裝時只對它在 App 內的副本使用 `--standalone`。如需除錯，請保留相同 UUID 的 `target/release/agenticos-apple-tools`。若日後需要載入使用主程式符號的外掛，請先撤下該選項。

準備 Xcode、Zig 以及 ARM64 發行套件的 APK 和公鑰。Xcode 首次建置時會取得鎖定版本的 llama.cpp XCFramework 並核對套件雜湊。若簽出後缺少原型所需的桌面資源，先在專案根目錄執行 `scripts/prepare-source-assets.sh`，再執行 `cargo run --locked --release --bin image-build -- --resources`。進入 `apple-app/` 後執行以下指令。

```sh
sh Scripts/prepare-arm64-userland.sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
  ARCHS=arm64 CODE_SIGN_IDENTITY=- build
open .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

準備腳本預設使用 `VERSION` 所指向的 OTA ARM64 發行目錄與 `build/host/installer/trust/package.rsa.pub`。可用 `AGENTICOS_ARM64_REPOSITORY` 和 `AGENTICOS_APK_TRUST` 指定目錄。腳本會在本機準備 Unicorn，以及使用 Meson、Ninja、OpenSSL 和 zstd 建置的 `apk-tools`。macOS App 會連結建置所用 Xcode 內的 Python3 framework，並在同一程序載入隨附的使用者空間執行層。若 Zig 位於自訂路徑，可在 Xcode 設定 `AGENTICOS_ZIG`。

在 macOS 啟動選單按「安裝」，選取 AgenticOS ARM64 的 `.iso`。標準開機 ISO 依 SHA-256 對應至已簽章的發行索引。多個發行版共用同一張開機 ISO 時，使用索引中對應的最新發行版。含已簽章桌面與字型 APK 的套件 ISO 可離線安裝。每次安裝建立獨立環境，從清單按「啟動」即可進入桌面。`F9` 可開啟 AgenticOS 主控台。最低部署版本為 iPadOS 17、macOS 14。

啟動選單和設定使用 App 內附的 WebView 介面。右上角的齒輪可開啟「設定」，在「介面」調整語言與配色。「自動」依裝置的語言偏好選擇，配色預設為「明亮」。設定會保留在這部裝置。「關於」顯示建置時從專案 `VERSION` 讀取的版本，格式為 `0.YY.MMDD build HHmm`。

### 檢視本機套件資訊

在 Mac 按 **⇧⌘K** 開啟「本機工具」，按左下方「檢視套件資訊」並選擇一個 `.aosapp` 檔案。視窗會顯示目前語言的名稱、識別碼、版次、檔名、類別、位元組數及可複製的 SHA-256。此操作只讀取套件，不安裝或執行內容。雜湊可用來比對檔案是否相同，無法證明發布者身分。

Agent 也能直接呼叫 Mac App，取得相同欄位及各語言的名稱。以下命令可用於一般 Mac 組建，`APP` 為應用程式套件的完整路徑。

```sh
"$APP/Contents/MacOS/AgenticOS" --app-info apps/mahjong.aosapp
```

這個命令會輸出 JSON，沿用 Linux 檔案總管的套件檢查，拒絕格式錯誤或超過 64 MiB 的檔案。Mac 的純計算 MCP 不會取得主機的套件讀檔權限。

### 用本機 Mac App 預覽網頁型套件

從專案根目錄執行 `apple-app/Scripts/app-preview.py`，可直接啟動內建網頁應用程式，或從本機匯入一份 `.aosapp` 再安裝並開啟。每次都使用暫存目錄中的獨立 ARM64 桌面。測試會開啟 Mac 視窗，離開時清除該次的客體與設定。請使用可信任的本機套件。

建置時沿用上方的 Mac Debug 設定，另指定 `AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.local-desktop-smoke` 和獨立的 `-derivedDataPath`。以下範例的 `APP` 指向該組建的 `AgenticOS.app`，每次執行請使用新的輸出目錄。

```sh
python3 -B apple-app/Scripts/app-preview.py --app "$APP" \
  --id office.calendar --output build/calendar-preview
python3 -B apple-app/Scripts/app-preview.py --app "$APP" \
  --package apps/mahjong.aosapp --play --output build/mahjong-play
```

`--id` 使用 App 所附發行版的套件庫。`--package` 走和檔案選擇器相同的匯入通道，檔案上限 64 MiB。客體會檢查套件格式、版次與欄位相容性。測試另核對已安裝的識別碼、版次與完整內容，避免匯入失敗時把同名的舊程式當作成功。預設擷取首頁，`--resolution` 可選 720p、1080p、1440p 或 2160p。`--play` 會操作全民打麻將的教學、代打、詳解、續局與巔峰模式，並儲存四張畫面。

Agent 可從標準輸出或輸出目錄的 `report.json` 取得程式識別碼、實際版次、系統版本、套件來源和 PNG 路徑。本機匯入另附檔案的 SHA-256。失敗時命令回傳非零結束碼，標準錯誤輸出包含 JSON 訊息。

匯入套件時，Mac 和 iPad 會在短標頭中標示 UTF-8 位元組數，接著直接傳送套件內容，不必先將整份套件轉義成另一層 JSON。接收端仍支援既有的逐行 JSON 指令。Mac 預覽會先透過 `--app-info` 檢查原始檔案，在實際讀取時核對 SHA-256，省去一份暫存套件。

匯入大型套件時，Mac 控制管線與 ARM64 客體的應用程式庫會保留後續指令的排隊空間。寫出部分資料後同步扣除已傳輸長度。可執行 `sh apple-app/Scripts/desktop-control-smoke.sh` 與 `python3 -B apple-app/Scripts/app-library-frame-smoke.py` 核對傳輸順序、分段讀寫、超限拒絕與斷線處理。

### 桌面繪圖加速與歷史版本

Mac 建置與 Waydroid 隔離測試會從已驗章後解開的目錄讀取桌面程式和字型，省去打包與重讀暫存的 `rootfs.tar.gz`。iPad 沿用完整封存檔，依檔案順序讀取。兩種來源都逐塊核對字型，並在處理歷代桌面前釋放現行執行檔。可用 `python3 -B apple-app/Scripts/desktop-profile-inputs-smoke.py` 檢查兩種來源的結果。若已有相同內容的解包目錄與封存檔，可在指令後依序加上兩個路徑比對。

`OrbBlitter.json` 包含現行加速資料、繪圖指令範本及歷史版本的摘要與長度。歷史索引分別存放在同目錄的 `OrbBlitter.zip`。建置時會比較一般壓縮與使用現行索引作為字典的大小，逐份選用較小的結果。載入時只解開符合執行檔 SHA-256 的項目。測試時請一併複製同次建置的兩個檔案。舊版單檔索引與原有 ZIP 格式仍可讀取。

若桌面已獨立更新、找不到完整索引，或歷史封存檔損壞，載入器會在同一份私有檔案快照上重新核對主桌面的唯讀指令區段。無法建立唯讀映射時仍可讀進記憶體核對。這個步驟會檢查圖層重繪、填色、字型、圖示及桌布混色等操作。程式碼、分支或向量常數不符時，相關工作交回客體處理。逐項核對不會開啟需要完整版本索引的非同步快照。其他客體程式也不會使用主桌面的重新辨識流程。

在 Mac 建置或收錄別的桌面版本時，`.build/previous-desktops` 裡每份 ELF 都保留原來的路徑和內容。建置腳本會嘗試檔案系統透明壓縮，只在 SHA-256 相同且實際配置的磁碟區塊減少時採用。可用 `du -sk apple-app/.build/previous-desktops` 檢查實際占用，或以 `python3 -B apple-app/Scripts/desktop-update-smoke.py 桌面執行檔 OrbBlitter.json` 核對加速與回退。

若要比對所有已收錄桌面的重新辨識結果，在上述測試命令加上 `--history apple-app/.build/previous-desktops`。測試會逐份核對 ELF 長度和摘要，再把每個重新辨識的繪圖項目與完整索引比對。

## iPadOS 實機

從 `apple-app/` 執行 `sh Scripts/prepare-ipad-userland.sh`。腳本會準備鎖定版本的嵌入式 Python、只包含 AArch64 CPU 的 Unicorn 解譯器，以及已驗證的 ARM64 Linux 資料包。iPad 版引擎在連結時使用 ThinLTO，讓編譯器能跨原始檔最佳化解譯器與原生輔助函式。使用已登記且開啟開發者模式的 iPad，將下列指令中的 DEVICE_ID 與 TEAM_ID 替換為裝置及開發團隊識別碼。 準備新版套件時，腳本會在本機保留先前已驗證的桌面 ELF。App 依執行檔的 SHA-256 選用對應的原生加速資料，因此既有環境可以繼續使用原先的桌面版本。

```sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=iOS,id=DEVICE_ID' -derivedDataPath .build/ipad-arm64 \
  DEVELOPMENT_TEAM=TEAM_ID -allowProvisioningUpdates build
```

也可以在 Xcode 選取這台 iPad，按 Run 安裝並開啟 App。接著安裝一套 ARM64 環境並啟動。桌面預設全螢幕，五指同時放在桌面並向內抓握會顯示工具列。按工具列的「全螢幕」可再次隱藏工具列。若五指抓握被 iPadOS 用於返回主畫面，可到「設定 → 多工處理與手勢」關閉四指與五指 App 切換。視窗大小由 iPadOS 的多工設定管理。[Apple iPad 手勢設定](https://support.apple.com/guide/ipad/change-multitasking-gestures-settings-ipad-ipad2q9j404h2/ipados)

本地模型下載完成後會自動供目前桌面的對話使用。要切換模型，可在「模型設定」選擇已安裝模型，或儲存 Responses API 設定。模型安裝請從 App 工具列進入。Linux 發行套件內的 Alpine 安裝器依賴 APK 與 OpenRC，目前由 App 提供模型下載及推論。

iPad 首次使用語音時，先允許 AgenticOS 使用麥克風並等待語音資源下載。錄音期間會顯示即時轉錄。說話後連續停頓 3 秒會自動結束錄音，也可再次點擊麥克風立即結束。「語音對話」會將辨識文字送給目前選用的模型。全螢幕對話頁會先顯示問題，接著顯示並朗讀模型的回答。桌面文字輸入欄位的聽寫會把辨識文字填回欄位，供使用者編輯。[Apple 裝置端語音資源](https://developer.apple.com/documentation/speech/assetinventory)

「主控台」會送出 Linux `F9`，「鍵盤」讓使用者以 iPad 鍵盤輸入桌面文字。Xcode 的 `AgenticOSUITests/iPadDesktopUITests/testInstallTouchAndRestoreDesktop` 實機測試會寫入 `/ipad-resume.txt`，從客體電源選單關機，確認回到 OS 選單，再重開 App 並讀回檔案。

## 桌面更新率

Mac 和 iPad 執行 Linux 桌面時，可從工具列的速度表圖示調整「桌面更新率」。設定立即生效，App 會記住上次的選擇。

| 選項 | 更新方式 |
| --- | --- |
| 自動（預設） | 平時跟隨螢幕。系統回報熱狀態為 `fair` 時限制在 60 FPS，進入低耗電模式或熱狀態為 `serious`、`critical` 時限制在 30 FPS。狀態恢復後自動調回。 |
| 跟隨螢幕 | 依螢幕更新率調整，保留系統本身的限制。 |
| 最高 60 FPS 或最高 30 FPS | 手動設定上限。螢幕更新率更低時沿用較低值。 |

上限會套用到 Linux 桌面的畫格排程、WebView 快照與 Metal 呈現。即時畫面在等待期間合併更新，逐張呈現的 FIFO 畫格維持順序。首次顯示、視窗恢復與解析度變更會優先重畫。實際畫格率仍取決於工作量與螢幕。

在專案根目錄執行 `apple-app/Scripts/desktop-refresh-smoke.sh` 可檢查模擬的電源與溫度變化、59.94 Hz 顯示模式、手動切換及畫格等待。

### Mac 本機工具

按 ⇧⌘K，在「辦公與表格」選擇「方案評比」。按「套用範例」後用 ⌘↩ 計算，會看到最高合格分數 72.2500 和首選「海灣」。比較其他方案時可從試算表貼上指標，並按相同順序輸入各方案的數值。「複製 MCP 呼叫」可把設定交給本機 Agent。詳見[評分規則、CLI 與模型評比範例](../apps/decision-matrix/README.md)。

在「視窗」選單選「本機工具」或按 ⇧⌘K。也可以按桌面工具列的扳手圖示。無須先安裝或啟動 Linux 環境。搜尋可輸入中文名稱或工具識別碼，例如 `table_query`。選擇「套用範例」後按 ⌘↩ 執行，或直接貼上自己的資料。「重設」會清除目前輸入與結果。切換工具或關閉視窗時也會清除資料。

視窗從 App 內嵌的純計算目錄取得參數與選項，涵蓋辦公表格、日常試算、文字、開發、JSON、系統試算與 Agent 報表。小型表格可直接檢視欄位。複製結果會取得完整的輸出文字，切換至「檢視原始 JSON」則可複製包含欄數和列數等資訊的 JSON。視窗預覽最多 16,000 字，命令列參數上限 256 KiB，各工具另有輸入限制，請查閱「工具說明」。

在「本機工具 → Agent 與分析 → 用量報表」選「分析用量日誌…」，可以逐行讀取 JSONL、SSE 或 gzip 日誌。獨立報表沿用費率、預算與視窗設定，不更動逐筆表單。關閉報表會取消尚未完成的讀取。選檔時檔案直接交給本機程序，無須先匯入或解開到磁碟。終端機可使用 `AgenticOS.app/Contents/MacOS/AgenticOS --usage-report --events '{"group_by":"model"}' < usage.jsonl.gz`。本機 MCP 只接收文字參數，格式與去重方式見[模型用量報表](../apps/usage-report/README.md#匯入用量日誌)。

在「本機工具 → 執行時間軸」貼上同步事件或純計算流程的計時，查看事件自身耗時、群組比較與執行緒活動時間。範例第一筆 Frame 耗時 20,000 微秒，扣除 Paint 後為 7,000 微秒。Mac App 的 `--trace-report`、`--local-tool trace_report` 與本機 MCP 使用相同分析器。圖形時間軸可在客體桌面的「開發」分類開啟。參見[執行時間軸操作說明](../apps/trace-report/README.md)。

在「本機工具 → 日誌查詢」可按小時篩選日誌。按「套用範例」試用 Unix 時間戳，或指定 JSON 時間欄位、起訖時分及地區時區。按圖中的小時可查看該時段，切換時重回第一頁。範例與 Agent 參數見[日誌檢視器](../apps/log-viewer/README.md#依-unix-時間戳排查)。

在「XML 檢視器」貼入 XML，可依元素名稱、屬性或文字搜尋。選「節點文字」、XML 或 JSON 後，填入清單列出的完整路徑，例如 `/orders[1]/item[2]`。留空會讀取根元素。只在本機解析，XML 上限為 32 KiB，拒絕 DTD。XML 清單、日誌與清單比對都可設定每頁筆數，起始索引從 0 算起。按「上一頁」或「下一頁」會直接讀取該頁。

「分批規劃」可用整數分鐘安排會議、用克分裝行李、用 MiB 分卷備份，或用 Token 分配模型上下文。所有欄位須使用相同單位。每批會先扣除預留量。依原順序可保留議程順序，緊密分裝會先放較大的項目。超過可用量的項目會另外列出。可用「複製 MCP 呼叫」取得 `batch_plan` 或 `xml_inspect` 的完整請求。

#### 快速與進階搜尋

按 ⇧⌘K 打開「本機工具」。預設的快速搜尋直接比對顯示名稱、工具 ID 和群組。按搜尋框左側的篩選圖示可切換到「進階搜尋」，從「搜尋範例」選擇條件或直接輸入。例如 `app:表格資料品質` 查詢對應工具，`param:to=csv` 列出可輸出 CSV 的工具，`name:table_*` 依工具名稱篩選。再按一次篩選圖示即可回到快速搜尋。

進階搜尋只把查詢條件送到隨 App 安裝的本機程序。結果沿用原有分類，右下角數字顯示符合筆數。按「複製工具索引」可取得目前篩選結果的 JSON，包含完整識別碼、可呼叫名稱和參數選項。索引不包含填過的資料、路徑或上一次執行結果。「複製 MCP 呼叫」仍包含目前工具的輸入，分享前請確認內容。

#### 命令列與 MCP

在 `apple-app` 目錄直接呼叫 Release 版。以標準輸入傳入資料，工具參數各欄位皆為字串。搜尋的分頁數值使用 JSON 整數。

```sh
app="$PWD/.build/mac-arm64/Build/Products/Release/AgenticOS.app"
bin="$app/Contents/MacOS/AgenticOS"
"$bin" --local-tool --list --names
printf '%s\n' '{"query":"ids: app:表格資料品質","limit":16}' | "$bin" --local-tool --search
"$bin" --local-tool --describe table_tools
printf '%s\n' '{"action":"convert","from":"csv","to":"tsv","text":"品項,金額\n鍵盤,1140\n滑鼠,340"}' |
  "$bin" --local-tool table_tools
```

MCP 用戶端可採用以下設定，請依安裝位置替換執行檔路徑。使用 `--mcp` 即可連線到完整的純計算目錄，「複製 MCP 呼叫」會產生可在初始化後送出的單行 JSON-RPC 請求。若只需要部分工具，可用 [`agenticos/searchTools` 依條件查詢與分頁](../apps/local-tools/README.md#在本機搜尋目前可用的工具)。

```json
{
  "mcpServers": {
    "agenticos-local": {
      "command": "/Applications/AgenticOS.app/Contents/MacOS/AgenticOS",
      "args": ["--mcp"]
    }
  }
}
```

需要節省 Agent 上下文時，可改用 `["--mcp", "--defer-tools"]`，初始只列出 `agenticos.search` 與 `agenticos.call`。可再加 `--allow calculate,table_tools` 縮小範圍。這個服務只計算傳入的內容，無法讀取主機檔案、連網、啟動程式或操作客體桌面。顯示控制仍使用獨立的 `--display-mcp`。命令列和 MCP 都可在主視窗開啟或關閉時執行。

執行 `sh Scripts/local-tools-smoke.sh "$app"` 可核對簽章、權限、CLI 與 MCP 結果、視窗範例及獨立測試剪貼簿。若要輸出原生視圖的離屏預覽，請加上絕對 PNG 路徑與範例識別碼，例如 `sh Scripts/local-tools-smoke.sh "$app" /tmp/agenticos-table.png table_tools`。

### 查詢目前對話的模型用量與工具進度

在 Apple App 中啟動桌面，按 **Option + 空白鍵**，搜尋 `usage` 並按 Enter。開啟「使用量」後，用左右方向鍵切換「最近回覆」與「對話累計」，按 F5 重新讀取。最近回覆包含同一則提問觸發的所有模型請求。例如模型先呼叫一次工具，再根據工具結果作答，這則回覆會計入兩輪。多個工具若在同一輪提出，該輪只計一次。

輸入已包含快取讀取量，輸出已包含推理量。若兩輪分別輸入 50 和 100 個 token，只有第二輪回報快取 40 個，命中率為 40 ÷ 100，也就是 40%。未回報的細項在桌面顯示為「—」。舊對話仍可開啟，沒有紀錄的回覆只計入回覆數。統計只涵蓋成功保存的回覆，無法用來核對取消或中斷請求的帳單。

Mac 可以在終端機直接查詢，或把最後一個指令設為 Agent 的 stdio MCP 服務。

```sh
APP="/Applications/AgenticOS.app/Contents/MacOS/AgenticOS"
"$APP" --conversation-usage
"$APP" --conversation-storage
"$APP" --conversation-turns --limit 8
"$APP" --conversation-turns --filter failed --limit 5
"$APP" --conversation-turns --filter retried --limit 5
"$APP" --conversation-turns --filter tools --min-duration-ms 5000
"$APP" --conversation-mcp
```

此服務公開三個唯讀工具。`apple_conversation_usage` 使用空參數 `{}` 取得下表的統計，`apple_conversation_turns` 可依條件分頁查詢，`apple_conversation_storage` 使用空參數 `{}` 查詢已保存對話的儲存空間。每次查詢都從目前啟動的桌面讀取狀態和數字，不傳出對話文字、工具名稱、參數、模型金鑰或目錄。桌面未就緒、無法讀取存檔或查詢逾時時回傳 `{"available":false}`。查詢不會啟動模型或切換環境。

| 欄位 | 讀法 |
| --- | --- |
| `replies`、`tracked_replies`、`tool_calls` | 回覆總數、有回合紀錄的回覆數、工具呼叫總數 |
| `reply_timing` | 最近回覆與累計的實際等待時間，單位為毫秒。尚無計時紀錄時省略。詳見「逐輪用量」 |
| `model_retry` | 僅在等待重試期間提供，包含第幾次重試 `attempt`、本次預定等待 `delay_ms` 毫秒，以及有 HTTP 錯誤時的 `http_status` |
| `tool_attempt` | 本次提問跨輪累計的工具派送情況。尚未排入任何有效批次時為 `null` |
| `tool_reviews` | 目前環境最多 8 筆工具摘要，最新在前。`recorded_at_ms` 是記錄當下的 Unix 毫秒數，`reviewed` 僅表示使用者已核對，舊紀錄預設為 `false` |
| `tool_reviews_pending` | 尚未核對的紀錄筆數，包含畫面篩選隱藏的項目。一筆紀錄可能包含多次工具操作 |
| `tool_reviews_saved` | 核對紀錄可正常讀寫時為 `true`。若為 `false`，目前的清單可能不完整，或新紀錄尚未存入磁碟 |
| `tool_activity.running` | 正在執行的工具數，已合併重複讀取，不含排隊中的工作 |
| `tool_activity.batch` | 目前批次的即時統計。未執行工具、整批結束或取消後為 `null` |
| `tool_activity.latest`、`tool_activity.total` | 最近一則已保存回覆與整段對話的工具統計。還沒有回覆時，最近一則為 `null` |
| `latest`、`total` | 最近一則回覆與目前環境整段對話的統計。最近一則沒有回合紀錄時，`latest` 為 `null` |
| `rounds`、`input_rounds`、`output_rounds` | 完成的模型請求數、已回報輸入和輸出用量的輪數。重試不增加輪數 |
| `retries`、`retry_delay_ms` | 已保存回覆的模型重試次數與預定等待毫秒合計，包含成功的自動摘要請求。有重試時才會出現在 `latest`、`total` 或逐輪 `usage` |
| `input_tokens`、`output_tokens` | 已回報的輸入與輸出總數，未回報為 `null` |
| `cache_rounds`、`cached_input_tokens`、`cache_base_tokens` | 回報快取的輪數、讀取量、對應的輸入總數 |
| `reasoning_rounds`、`reasoning_output_tokens`、`reasoning_base_tokens` | 回報推理的輪數、推理量、對應的輸出總數 |

桌面狀態列會顯示本批已完成幾項、等候幾項，並列出正在執行的工具。在「工具執行紀錄」按 F7 可查看經過時間。這項設計參考 [Codex App Server 的工具進度事件](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#mcp-task-progress) 和 [LocalAI 的工作狀態](https://localai.io/docs/features/agent-jobs/index.html)。

CLI 與 MCP 的 `tool_activity.batch` 以模型單輪提出的要求為一批。若模型同時要求四次操作，其中兩次是相同讀取，就只排三項工作。下面的範例中，第一項已回傳錯誤，第二項正在執行，第三項是必須依序執行的寫入。

```json
{
  "running": 1,
  "batch": {"total": 3, "completed": 1, "failed": 1, "queued": 1, "coalesced": 1}
}
```

`batch.total` 等於 `batch.completed`、`running` 和 `batch.queued` 的總和。`batch.failed` 計入已完成數。`batch.coalesced` 是本輪合併的重複讀取要求數，與已執行的工作分開計算。等候數包含因資源上限暫緩的工作，也包含必須等前一段工作結束的操作。暫時沒有工具在執行時，仍可從 `batch.queued` 判斷是否在等待派送。

只有成功存檔的回覆才會更新 `tool_activity.latest` 和 `tool_activity.total`。取消不會撤回已送出的操作。

最近回覆與累計的工具統計都包含下列數值。

| 欄位 | 讀法 |
| --- | --- |
| `executions`、`failed` | 實際執行次數，以及其中回傳頂層非空值 `error` 或 `isError=true` 的次數 |
| `reused`、`untracked` | 重用同批結果的次數，以及沒有執行紀錄的舊版呼叫次數 |
| `duration_ms`、`longest_ms` | 各次執行毫秒數的總和與單次最長時間，沒有執行紀錄時為 `null`。並行時間會分別計入，總和可能比實際等待時間長 |

同一段讀取中，工具名稱和參數位元組完全相同的呼叫只執行一次。寫入會分隔前後的讀取，每筆寫入都會獨立執行。例如模型連續查詢兩次相同資料再調整一次顯示設定，會記下 3 次呼叫、2 次執行與 1 次重用。若要對帳，將 `tool_activity.total` 的 `executions`、`reused` 和 `untracked` 相加即為 `tool_calls`。

最近與累計分開呈現的方式參考 [Codex App Server 用量通知](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/json/v2/ThreadTokenUsageUpdatedNotification.json)。連接支援 [LocalAI Open Responses](https://localai.io/docs/models/capabilities/text/text-generation/) 的服務時，每次只讀完成結果的 `usage`。本機 GGUF 與 Neural Engine 直接記錄分詞後的輸入、實際重用的前綴與生成量，排除結束記號。這些計數無法得知下一次提問可用的上下文，桌面的上下文預覽仍會顯示無法取得。

#### 模型忙碌時自動重試

Mac 和 iPad 使用 Responses API 時，如果服務暫時忙碌，會顯示「等待模型重試」、重試次序和本次等待時間。按「停止回覆」即可取消等待。每次模型請求最多重試兩次，分別至少等待 350 毫秒和 1 秒。服務若要求更久，會按 `Retry-After` 指示的秒數或 GMT 日期等候。指示無效或單次需等待超過 5 秒時會直接結束該請求。

- HTTP 408、502、503、504、529 可重試。429 必須有可接受的 `Retry-After`。服務明示額度用盡、錯誤內容超過 64 KiB 或無法解析非空的 429 錯誤時，會停止重試。
- 串流在開始階段明確回報 `server_error` 或 `overloaded_error` 才可重試。收到文字、推理、工具事件或用量後，即使預覽尚未更新，也不會自動重送。單純斷線、串流截斷和驗證錯誤也會停止。
- 每次只重送當前請求的相同內容。例如已執行修改工具，傳回工具結果時遇到 503，只會重新送出包含結果的請求。取消或失敗時，請到「工具核對紀錄」查看已派送的修改。
- 已保存的回覆可在「逐輪用量」選「曾重試模型請求」查看。失敗或取消的對話不列入統計。等待合計不含網路和模型運算時間。數字由 App 記錄，不等同供應商的計費紀錄。

重試條件參考 [LocalAI 的並行限制與載入冷卻](https://github.com/mudler/LocalAI/blob/master/docs/content/reference/cli-reference.md) 及 [Codex 的錯誤分類](https://github.com/openai/codex/blob/main/codex-rs/protocol/src/error.rs)。兩次重試與等待上限沿用本專案 Linux 端的設定。

#### 對話儲存空間

在桌面工具列按「逐輪用量」，再展開「對話儲存空間」。標題右側顯示對話檔大小。色條表示記憶體裡保留的工具文字相對於原文的比例。查詢範圍限目前環境已成功保存的紀錄，傳送中的提問、模型權重、摘要與工具核對檔另計。

Mac 終端機使用 `--conversation-storage`。Agent 透過 `--conversation-mcp` 呼叫 `apple_conversation_storage` 即可取得相同數值。

| 欄位 | 計算方式 |
| --- | --- |
| `entries` | 提問、各次工具輸出與回答合計的訊息筆數 |
| `file_bytes`、`allocated_bytes` | `conversation.json` 的長度和檔案系統配置的位元組。APFS 可能共用區塊，刪除檔案可釋放的空間會有差異 |
| `tool_text_bytes`、`stored_tool_bytes` | 所有工具原文的 UTF-8 位元組與實際保留的文字資料位元組。後者包含未壓縮的短字串及壓縮內容，未計入物件、配置器或其他程序記憶體 |
| `compressed_tools` | 以壓縮形式保留在記憶體的工具輸出筆數 |
| `last_write_bytes`、`incremental` | 最近一次提交時寫入的 JSON 位元組，以及是否只改動檔尾。重新開啟後首次成功儲存前省略這兩欄。實體寫入量另受檔案系統影響 |

工具文字至少 4 KiB 且能節省四分之一以上時，App 在記憶體使用 LZ4，顯示或完整匯出時才還原。對話檔仍為 UTF-8 JSON 陣列，保留文字、工具、識別碼和逐輪統計。新寫入的路徑省去斜線前不必要的跳脫字元。

對於至少 64 KiB、符合陣列邊界的檔案，App 優先在同一目錄以寫入時複製建立暫存檔，將新一輪接到原本結尾，再以原子更名提交。若磁碟無法複製、檔案較小或舊格式需要轉換，則在暫存檔完整編碼。取消、寫入失敗或偵測到外部修改時不提交這一輪。遇到外部修改，請先重新開啟環境並核對工具操作紀錄。

若 [LocalAI 的 stdio 服務](https://localai.io/docs/features/mcp/) 在同一台 Mac、同一使用者的登入工作階段執行，可將下列內容合併至模型設定，依實際安裝位置調整路徑。在請求的 `metadata.mcp_servers` 指定 `apple-history` 即可選取此服務。這個入口提供上述三個唯讀工具。

```yaml
mcp:
  stdio: |
    {"mcpServers":{"apple-history":{
      "command":"/Applications/AgenticOS.app/Contents/MacOS/AgenticOS",
      "args":["--conversation-mcp"]
    }}}
```

僅需儲存統計時，可在 Codex 的 MCP 設定限制工具清單。測試會在獨立暫存設定中執行，不變更既有工作階段。

```toml
[mcp_servers.apple-history]
command = "/Applications/AgenticOS.app/Contents/MacOS/AgenticOS"
args = ["--conversation-mcp"]
enabled_tools = ["apple_conversation_storage"]
```

#### 逐輪用量

在 Apple 桌面工具列按「逐輪用量」，每頁由新到舊列出最多 8 筆已保存回覆。點一下回覆可展開輸入、輸出、快取與推理的回報範圍，以及工具呼叫、實際執行、失敗、重用和耗時。再點一次即可收合。「已保存回覆」顯示整個對話的回覆數。更換篩選條件會回到第一頁。

回覆編號從最早一筆的 1 起算。模型在回答前呼叫工具、接收結果再回答時，這幾輪合併在同一筆回覆裡。例如有兩輪都回報輸入，只有一輪回報輸出，就會顯示輸入回報 2 / 2、輸出回報 1 / 2。輸出只加總已回報的一輪，並標示「用量不完整」。舊版未記錄狀態的工具呼叫計入 `untracked`。

CLI 的 `--conversation-turns` 和 MCP 的 `apple_conversation_turns` 接受相同選項。篩選與分頁參考 [Codex App Server 的回合歷史](https://learn.chatgpt.com/docs/app-server) 與 [LocalAI 的工作紀錄](https://localai.io/docs/features/agent-jobs/index.html)。

| CLI | MCP | 用法 |
| --- | --- | --- |
| `--filter` | `filter` | `all` 全部、`tools` 有工具呼叫、`failed` 有工具回報失敗、`reused` 有重用結果、`retried` 曾重試模型請求、`incomplete` 缺少用量紀錄或輸入、輸出回報不全。只有快取或推理細項缺漏時仍視為完整 |
| `--min-duration-ms` | `min_duration_ms` | 只列出回覆耗時達指定毫秒數的紀錄。接受 1 至 4294967295 的整數，可搭配 `filter` |
| `--limit` | `limit` | 每頁 1 至 20 筆，預設 10 |
| `--cursor` | `cursor` | 原樣傳入上一頁的 `next_cursor`，自動沿用原篩選。收到 `null` 即已讀完 |

例如呼叫 `apple_conversation_turns` 並傳入 `{"filter":"tools","limit":5}`。回傳的 `replies` 是保存總數，`items` 每筆包含 `number`、`usage`、`tool_calls` 和 `tool_activity`。用量格式沿用上表的 `latest`，工具統計沿用 `tool_activity.latest`。並行工具的耗時會各自累加，總和可能大於實際等待時間。

翻頁期間新增回覆不會改變已取得的續頁位置。更換篩選條件、切換環境或重啟桌面時，請省略游標重新查詢。無效參數或失效游標會讓 CLI 回傳非零結束碼，MCP 則回傳 `isError=true`。只有成功寫入對話的回覆才會列入。索引僅在記憶體保留位置和篩選旗標，顯示時才為當頁加總，沒有額外的對話副本。

#### 找出等待較久的回覆

例如要找出呼叫工具且至少等了 5 秒的回覆，在「逐輪用量」選擇「有工具呼叫」與「≥ 5 s」。展開一筆即可查看首段預覽時間和等待時間分布。選「不限耗時」就能再看到尚無計時的舊回覆。MCP 可向 `apple_conversation_turns` 傳入 `{"filter":"tools","min_duration_ms":5000}`。翻頁時只傳 `cursor` 就能沿用兩項條件。

計時使用本機連續時鐘，從接受提問到取得最終回答，不含最後的對話寫檔。只有成功保存的回答才計入統計。逐輪的 `timing` 與 `apple_conversation_usage` 回傳的 `reply_timing.latest` 共用下表格式。沒有計時的舊回覆省略 `timing`，且不列入耗時篩選。若部分歷史有計時、最新回覆沒有，`reply_timing.latest` 為 `null`。

| 欄位 | 涵蓋範圍 |
| --- | --- |
| `duration_ms` | 包含自動摘要、模型請求、網路、重試、工具批次及回覆準備的總等待時間 |
| `first_preview_ms` | 從接受提問到 App 收到最終回答第一段非空白預覽。略過後續被工具輪清除的暫時文字。未預覽時為 `null` |
| `summary_ms` | 自動摘要各批次的處理、檢查和保存，扣除重試等待。沒有啟動摘要時為 0 |
| `retry_wait_ms` | 模型重試的實際等待時間，包含摘要和回答期間的重試。沒有等待時為 0 |
| `tool_wait_ms` | 從排入工具批次到收齊該批結果，逐批累計。多個工具同時執行的區段只計一次 |

例如總等候 6 秒，摘要用 1 秒，兩個工具同時執行 2 秒，沒有重試，圖中的「其餘時間」就占 3 秒。首段預覽是等候途中的時間點，不另加進總時間。既有的 `retry_delay_ms` 表示預定重試等待，請勿重複加總。

`reply_timing.total` 中的 `timed_replies` 為有計時的回覆數。`duration_ms`、`summary_ms`、`retry_wait_ms` 和 `tool_wait_ms` 為累計值，`longest_ms` 和 `average_ms` 為最長與平均回覆耗時。`average_first_preview_ms` 只計入有預覽的 `preview_replies` 筆，沒有預覽時為 `null`。平均值取整毫秒，捨去小數。

設計參考 [Codex App Server 的回合完成通知](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/json/v2/TurnCompletedNotification.json) 與 [LocalAI 的模型延遲統計](https://localai.io/docs/administration/distributed-mode/)。這裡量測的是 App 收到預覽的時間，會受網路與預覽更新頻率影響，無法據此推算推論引擎產生第一個 token 的時間。

#### 中斷後確認工具結果

如果工具已排入批次，提問在中途停止或失敗，桌面會顯示已回覆、其中回報錯誤、結果未確認及未派送的數量。若修改操作沒有收到結果，即使模型已回覆也會提示核對。按「關閉」只會收起提示。

在 Apple 桌面工具列按「模型設定」旁的「工具核對紀錄」。角標顯示目前環境待核對的筆數。「只看待核對」可以和「只看有修改操作的紀錄」一起使用。清單最多保留 8 筆，滿了先移除最舊的已核對項目。若全部仍待核對，才移除最舊的一筆。清單不含對話文字、工具名稱、參數、結果或呼叫識別碼。

核對實際結果後，按該筆的「標為已核對」。要取消標記，在「全部」找到該筆，再按「已核對」。標記只記錄使用者的核對進度，失敗、中斷及修改未確認數仍保留。重新開啟時，已核對的中斷紀錄不會再彈出提醒。標記與回合結果分開的設計參考 [Codex App Server 的讀取狀態](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md#thread-read-state-experimental)。本機 CLI 和 MCP 僅提供查詢。

等回覆停止後才能更改標記或清除紀錄。「清除紀錄」可選「清除已核對」或「清除全部紀錄」，兩者皆包含篩選後隱藏且符合清除範圍的項目。操作不會刪除對話、重設用量、撤回或重送工作。

紀錄放在環境目錄的 `tool-reviews.json`，與 `conversation.json` 分開。修改操作送出或收到回覆時會原子更新檢查點，下一次啟動若仍有檢查點，會以 `interrupted` 標示最後一次保存的進度。此後的工具活動可能尚未記錄。唯讀操作不會逐次寫入檢查點。正常完成且修改都有回覆時會移除檢查點，不占用歷史名額。遇到損毀的核對檔時，App 會保留原檔並顯示警告，仍可使用對話，清除核對紀錄後即可重新建立。

目前提問的 `tool_attempt` 保留到下一次提問或環境關閉。另存的 `tool_reviews` 不會隨下一個問題消失，重開後即使 `tool_attempt` 為 `null` 也能查閱。工具狀態的區分參考 [Codex App Server 的回合結果](https://developers.openai.com/siwc/token-sharing-open-source/codex-app-server) 與 [LocalAI 的工作歷史](https://localai.io/docs/features/agent-jobs/)。保留筆數與以下欄位為 AgenticOS 的本機設計。

| 欄位 | 讀法 |
| --- | --- |
| `status` | 整次提問處於 `running`、`completed`、`cancelled` 或 `failed`。回覆完成仍可能有工具回報錯誤。歷史另有 `interrupted`，表示恢復自上次修改的檢查點 |
| `planned`、`coalesced` | 去重後排入的工作數，以及合併的重複讀取數 |
| `sent`、`not_sent` | 已交給本機處理程序或客體通道接受的工作數，以及尚未送出的數量。後者等於 `planned - sent`，執行期間包含排隊中的工作 |
| `replied`、`failed` | 已回覆的工作數，以及其中回報錯誤的數量。通訊中斷時主機提供給模型的替代訊息不算工具回覆 |
| `unconfirmed` | 等於 `sent - replied`。執行期間包含仍在等候回覆的工作 |
| `writes`、`unconfirmed_writes` | 已派送的修改操作及其中尚未收到結果的數量。包含調整顯示、背景開啟應用程式或群組。送出不保證變更成功 |

例如，使用者取消時查詢已回報錯誤，背景開啟操作已送出但沒有回覆，最後一項仍在排隊。此時應先檢查工作區，避免重複開啟。

```json
{"status":"cancelled","planned":3,"coalesced":1,"sent":2,"replied":1,"failed":1,"not_sent":1,"unconfirmed":1,"writes":1,"unconfirmed_writes":1}
```

在已建置的隔離 Mac Debug App，用 `python3 apple-app/Scripts/conversation-usage-smoke.py --app "$APP_BUNDLE" --root "$TEST_ROOT"` 核對兩個頁籤的截圖、逐輪用量寬窄版、執行中的工具、CLI 和同一條 MCP 連線。逐輪查詢會檢查六種篩選、修改工具完成後遇到 503 的等待狀態與重試次數、存檔前後的續頁及重啟後的舊游標。測試會在本機啟動暫時的模擬模型，涵蓋重複讀取、錯誤回覆、派送後取消、遲到的回覆及模型中斷，並核對未完成的提問沒有改寫歷史。請使用全新的測試目錄，內含單一已安裝的測試環境 `Environments/<識別碼>/manifest.json`，測試會拒絕覆寫現有的對話與核對紀錄。測試會在模擬修改送出後強制結束獨立的測試程序，以同一環境重新啟動，核對恢復與清除前後的統計及原始對話。另用 `responses-stream-smoke.py` 測試工具來回、串流與還原。

### Mac 原生桌面快照

使用原生備援桌面時，開機動畫每次換幀及全畫面繪製會標記整個畫面。單獨移動游標時，只比對清除舊游標及畫出新游標的列，重疊區間合併處理。沒有繪圖時略過像素比對。桌面執行緒會將變動列合併為連續區間並記錄各列最後更新的版本。視窗讀取時只補上該版本以後變更的列，初次顯示與截圖會取得完整畫面。AppKit 重繪範圍取自變更列的上下界。此機制只涵蓋桌面快照與視窗緩衝區，建立 Core Graphics 影像仍使用完整像素資料。Linux 桌面與 iPadOS 沿用 Metal 呈現流程。

視窗有新畫格或待讀訊息才會收到更新通知。主執行緒忙碌時會合併通知，若三個影像槽都還在使用或一次未讀完訊息，桌面執行緒會在下一輪重試。沒有訊息時不配置訊息接收緩衝區。核心排程器仍會定期檢查輸入和動畫。

準備好桌面建置用的標頭後，可在專案根目錄執行以下測試。

```sh
clang -O2 -Ibuild -Wl,-dead_strip apple-app/Scripts/desktop-snapshot-smoke.c -o build/desktop-snapshot-smoke
build/desktop-snapshot-smoke
sh apple-app/Scripts/desktop-provider-smoke.sh
```

在 Apple Silicon Mac 建置 App 後，可另執行 `sh apple-app/Scripts/desktop-wakeup-smoke.sh "$obj"`。將 `obj` 設成該次 Xcode 建置中含有 `DesktopBridge.o` 的 `Objects-normal/arm64` 目錄。測試會連結 App 的原生物件，用暫存磁碟啟動桌面，驗證開機畫格、就緒訊息和游標像素。

### 查看桌面效能

在 Linux 桌面工具列打開「桌面更新率」，勾選「顯示效能浮窗」。桌面取得鍵盤焦點後，也可以按 **Control + Option + Shift + F** 切換。iPad 可用外接鍵盤。每次啟動預設隱藏，浮窗不攔截觸控或滑鼠操作。「複製效能報告」會將當下的顯示偏好與一份統計快照以 JSON 放進系統剪貼簿。

- **上屏與發布** 分別以綠色實線、藍色虛線顯示。上屏是最近一秒 Metal 確認呈現的畫格數，發布是最近一秒 framebuffer 發布的不同序號數。畫面靜止時可降至零。排隊中的畫格也會造成差距，兩者相減不能直接當成掉幀數。
- **30 秒趨勢** 僅在浮窗及桌面可見時每秒取樣一次。關閉、遮蔽或更換畫面緩衝區時清除趨勢。浮窗只保留數值，不保留畫面或逐幀日誌。
- **上屏間隔** 顯示最近一秒相鄰兩次上屏的間隔，單位為毫秒。P95 顯示區間上界，超過 100 毫秒顯示 `>100`，不足兩張顯示 `—`。靜態桌面的兩次更新可能相隔很久。
- **桌面 GPU** 顯示最近一秒桌面繪製的第 95 百分位（P95）和最長時間（MAX），單位為微秒（µs）。這列涵蓋讀取桌面貼圖、縮放及寫入輸出畫面。上屏間隔很長時，可對照這列判斷繪製本身是否也變慢。
- **WebView GPU** 顯示同一桌面所有內嵌網頁的快照轉換與差異比對耗時。即使內容沒有變化，GPU 完成比對也會計入。小視窗走 CPU 路徑時，不會產生 GPU 樣本。
- **桌面 GPU 累計失敗** 和 **WebView GPU 累計失敗** 只在各自的 Metal 指令執行失敗時出現。前者在更換畫格佇列後歸零，後者累計至桌面工作階段結束。快照比對失敗時會重新讀取原圖交給 CPU。沒有計時資料或略過重複畫格不算失敗。
- **App 記憶體** 是 Apple 系統回報給本程序的實體記憶體用量（phys_footprint）。**Metal 配置** 是目前繪圖裝置為本程序配置的資源量。兩者可能重疊，請勿相加。各項以 MiB 顯示。
- **Metal 輸出** 顯示目前圖層的繪圖尺寸，單位為像素。右上角顯示客體解析度，縮小視窗時兩者可能不同。**閒置縮減次數** 記錄目前圖層因隱藏而縮小輸出的次數。
- **顯示緩衝區** 顯示目前已配置的畫格容量。**省下的畫格容量** 是兩張完整畫格的容量扣除目前配置量。兩者都不含客體來源畫布與輸出圖層。**擴充／回收次數** 記錄為讀寫重疊或排隊而配置另一張畫格的次數，以及釋放備用畫格的次數。切換解析度後重新計數。
- **快照 GPU／CPU** 分列由 Metal 與 CPU 完成的桌面快照次數，內容未變也會計入。次數無法換算成 GPU 使用率或上屏幀率。
- **WebView 快照** 顯示目前桌面所有內嵌網頁的快照緩衝區容量。**快照中的 Metal** 顯示其中使用共享 Metal 緩衝區的部分，已計入快照總量。這兩項不包含 WebKit 程序、網頁內容和客體畫布。
- **靜止快照** 顯示已縮減的快照基準占用量，包含在 WebView 快照總量中。**較原圖減少** 顯示這些基準相對於未壓縮像素的節省量。沒有已縮減的基準時會隱藏這一列。
- **累計發布／上屏** 涵蓋整個桌面。游標、動畫及背景刷新都可能更新畫面。同一序號重畫不重複計數。切換至新解析度並更換緩衝區後重新計數。

桌面啟動時先配置一張畫格。讀寫重疊或 FIFO 排隊需要第二張時才配置備用畫格。即使視窗保持可見，連續至少三秒沒有這些需求後，App 也會在讀寫和排隊都完成時回收備用畫格。若仍忙碌，三秒後再檢查。只剩一張時停止檢查。無法建立 Metal 快照資源時，CPU 備援仍保留兩張畫格。

Mac 視窗完全被遮住或縮到 Dock，或 iPad 場景失去作用時，桌面會暫停繪圖。若持續一秒，App 會等進行中的繪圖完成，再將 Metal 輸出縮至 1 × 1，並嘗試釋放閒置的備用畫格。客體解析度、來源畫布及最後發布的畫格保持不變。重新顯示時會依最新視窗大小恢復輸出並重畫。短暫切換視窗不會觸發縮減。系統發出記憶體警告時也會嘗試釋放備用畫格，這項操作不改變可見視窗的輸出尺寸。

兩列 GPU 耗時都在指令完成後讀取[硬體起訖時間](https://developer.apple.com/documentation/metal/mtlcommandbuffer/gpustarttime)，各自保留最近一秒內最多 256 筆有效樣本。沒有有效樣本時顯示 `—`。網頁快照和桌面輸出各自執行，不能相加推算單張畫格耗時、整機 GPU 使用率或掉幀數。讀取舊版桌面時，新增欄位可能省略。

在 Apple App 內的 Linux 終端機執行 `cat /proc/agenticos-framebuffer` 可取得唯讀 JSON，每次開檔取得一份畫格統計，包含顯示緩衝區、桌面快照、GPU 耗時和 FIFO 資料。App 記憶體、Metal 配置總量與 WebView 統計由 Apple 端另行提供。在 Mac 也能直接查詢 App，無須啟動新視窗或開啟浮窗。

```sh
"/Applications/AgenticOS.app/Contents/MacOS/AgenticOS" --display-status
```

Mac 命令列、獨立 MCP 和內建對話的 `apple_display_settings` 共用同一份快照格式。桌面執行中會在 `framebuffer` 物件回傳下列資料。

| 欄位 | 說明 |
|---|---|
| `width`、`height` | 畫面緩衝區寬高，單位為像素 |
| `drawable_width`、`drawable_height` | Metal 輸出圖層的繪圖寬高，單位為像素。閒置縮減時均為 1 |
| `drawable_trims` | 目前圖層累計的閒置縮減次數。重新掛接新圖層時歸零。尚未掛接或查詢舊版時，省略此欄及輸出尺寸 |
| `published_1s`、`presented_1s` | 最近一秒發布與上屏數 |
| `published`、`presented` | 目前畫面緩衝區的累計發布與上屏數 |
| `p95_ms`、`longest_ms` | 最近一秒上屏間隔的 P95 上界與最大值。P95 超過 100 毫秒回傳 -1，不足兩張回傳 0 |
| `app_footprint_bytes` | App 記憶體，系統無法提供時省略 |
| `metal_allocated_bytes` | Metal 配置量，單位為位元組 |
| `gpu_samples_1s` | 最近一秒收到成功完成的 Metal 桌面繪製指令緩衝區回呼，且有有效計時的筆數，最多保留最近 256 筆。同一畫格因視窗縮放重畫時會再計一次 |
| `gpu_p95_us`、`gpu_max_us` | 前述取樣的 P95 和最大耗時，單位為微秒。逐筆四捨五入，正值最少為 1。沒有樣本時兩欄回傳 0 |
| `gpu_failures` | 目前畫格佇列累計執行失敗次數。失敗的指令不納入耗時統計 |
| `framebuffer_slots`、`framebuffer_row_bytes` | 顯示緩衝區最多可用的槽數與每列位元組數，含每列對齊空間 |
| `framebuffer_bytes` | 保留原有的完整容量，等於 `framebuffer_slots × framebuffer_row_bytes × height` |
| `framebuffer_active_bytes` | 目前配置的畫格位元組數。完整容量扣除此值即為省下的容量。讀取舊版桌面時可用完整容量估算上限 |
| `framebuffer_expansions`、`framebuffer_trims` | 目前畫格佇列累計擴充與回收備用畫格的次數。讀取舊版桌面時可能省略 |
| `metal_snapshots`、`cpu_snapshots` | Metal 與 CPU 累計完成的桌面快照次數，含內容相同的快照。Metal 包含成功的共享快照 |
| `fifo_depth`、`fifo_peak` | 先進先出佇列目前與歷來最多的待呈現畫格數 |
| `fifo_presented`、`fifo_waits` | 先進先出畫格累計上屏次數與寫入端等待次數。同一張畫格可能等待多次 |
| `webview_buffers` | 仍在配置中的快照緩衝區數，包含快取和傳輸中仍有引用的緩衝區 |
| `webview_buffer_bytes` | 快照緩衝區配置總量，含預留空間與差異遮罩，單位為位元組 |
| `webview_metal_bytes` | 快照總量中的 Metal 共享緩衝區長度，單位為位元組 |
| `webview_packed_count` | 目前已縮減且仍在使用的靜止快照數 |
| `webview_packed_bytes` | 這批快照的索引與原色資料大小，已包含在 `webview_buffer_bytes` |
| `webview_original_bytes` | 同一批快照以每像素 4 位元組計算的原圖大小，不含暫存、遮罩與對齊空間 |
| `webview_reused_bytes` | 重複的非單色區塊省去的原色資料量，未扣除索引成本，不另外加到節省量 |
| `webview_metal_frames` | 本次桌面工作階段成功完成的 GPU 快照比對次數。內容未變也計入，不能當作上屏畫格數 |
| `webview_gpu_samples_1s` | 最近一秒成功完成且有有效計時的 WebView GPU 快照比對筆數，最多 256 筆 |
| `webview_gpu_p95_us`、`webview_gpu_max_us` | 這些比對的 P95 和最長耗時，單位為微秒。逐筆四捨五入，正值最少為 1。沒有樣本時兩欄回傳 0 |
| `webview_gpu_failures` | 本次桌面工作階段中，已提交的 WebView GPU 快照比對指令執行失敗的次數。未提交就改用 CPU 的比對不計入 |

Mac 命令列及 MCP 每次查詢都經由同一使用者的本機訊息埠取得即時數值。埠號識別碼每次啟動重新產生，存於 App 原有的單一實例鎖檔。這個通道只回傳統計數字，不傳輸像素，也沒有修改設定的操作。若桌面尚未就緒、已結束或本機查詢逾時，回覆保留顯示偏好與政策，省略 `framebuffer`。數值不會沿用前一次結果。

## 讓 Agent 查詢與調整桌面顯示

Mac 和 iPad 的 Linux 桌面使用 Responses 對話時，Agent 預設可查詢顯示偏好與畫格統計。要允許修改，請在工具列的更新率選單開啟「允許對話 Agent 調整顯示」。關閉後，後續寫入會被拒絕。

Mac 也提供獨立的本機 MCP 服務，僅提供 Apple App 顯示工具。請依實際安裝位置調整執行檔路徑。

```json
{
  "mcpServers": {
    "agenticos-display": {
      "command": "/Applications/AgenticOS.app/Contents/MacOS/AgenticOS",
      "args": ["--display-mcp"]
    }
  }
}
```

此服務預設唯讀，與對話權限分開控制。要允許寫入，將 `args` 改為 `["--display-mcp", "--allow-write"]` 並重新啟動服務。

- 使用 `apple_display_settings` 搭配 `{}` 查詢。回傳的 `policy_max_fps` 表示更新率政策上限，實際畫面更新率仍受螢幕與負載影響。
- 使用 `apple_set_display` 搭配 `{"refresh":"limit30","scaling":"keep"}` 可將上限設為 30 FPS，保留原有縮放。兩欄皆必填。`refresh` 可用 `automatic`、`display`、`limit60`、`limit30` 或 `keep`，`scaling` 可用 `smooth`、`pixel`、`antialias` 或 `keep`。

執行端對端測試時，請將 `APP` 指向以 `AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.local-desktop-smoke` 建置的 Mac Debug App。在 Apple Silicon Mac 的 `apple-app` 目錄執行 `python3 -B Scripts/display-monitor-smoke.py --app "$APP"`。測試會在獨立桌面最大化日曆，驗證短暫遮蔽、長時間隱藏、隱藏期間調整尺寸、恢復上屏及 WebView 快照回收。測試也會核對快捷鍵、浮窗取樣、CLI、內建對話及同一條 MCP 連線的回覆。測試目錄內的 `display-monitor.png` 使用實際取樣繪製。

測試視窗需能實際上屏。加上 `--guest-visibility` 可在完整流程中再驗證客體的視窗可見通知。若主機視窗會被其他程式遮住，使用 `--guest-only` 單獨測試客體畫格發布、顯示桌面及日曆與天氣視窗的快照回收。這個模式無法用來判斷主機的實際上屏時間。

預設解析度為 1080p。可用 `--resolution` 選擇 720p、1080p、1440p 或 2160p。720p 畫面小於 WebView 的 Metal 比對門檻，測試會核對 CPU 路徑。其他三種解析度會檢查最大化日曆後是否有新的 GPU 比對紀錄。桌面本身仍由 Metal 繪製。

若 App 已封裝支援 `WEB_VISIBILITY_SUPPORT` 的 Linux 桌面，可再加上 `--guest-visibility`。測試會保持 Mac 視窗可見，切換客體的「顯示桌面」，再將日曆靠左排列並開啟天氣。天氣最大化並完全覆蓋日曆時，應只保留前景視窗的快照。還原視窗後，兩個應用程式都應恢復更新。

服務與 App 共用偏好。若已開啟的 App 尚未同步外部變更，可重新開啟 App。開發時透過 `Scripts/inference-budget-smoke.sh` 執行顯示工具測試，測試程式使用獨立的暫存偏好。

## 桌面像素縮放

在 Mac 和 iPad 的 Linux 桌面工具列點選九宮格，從「桌面縮放」選擇顯示方式。App 會記住選擇，舊版的像素縮放偏好也會保留。

| 模式 | MCP 的 `scaling` | 適用情境 |
| --- | --- | --- |
| 平滑縮放 | `smooth` | 預設使用線性取樣，一般閱讀與縮放 |
| 像素縮放 | `pixel` | 取最近的來源像素，適合檢查點陣圖。縮小時可能略過細線 |
| 縮小抗鋸齒 | `antialias` | 高解析度桌面縮到小視窗時，減少表格線條消失和文字筆畫閃爍 |

當來源寬或高超過輸出對應尺寸的兩倍時，抗鋸齒模式以 Metal 在每個輸出像素的四個區域分別做線性取樣再平均。這會增加 GPU 取樣工作，無須建立中繼貼圖。其他比例沿用平滑縮放。三種模式在原尺寸都使用最近像素取樣，客體解析度、指標座標和原始截圖維持不變。

例如在允許寫入的顯示 MCP 服務呼叫 `apple_set_display` 並傳入 `{"refresh":"keep","scaling":"antialias"}`，即可保留更新率並開啟縮小抗鋸齒。

Mac 也可在 App 關閉時使用下列指令設定下次啟動的模式。像素縮放的優先順序較高，兩項都設成 `false` 即可恢復預設。

```sh
defaults write dev.agenticos.apple desktopPixelScaling -bool false
defaults write dev.agenticos.apple desktopAntialiasScaling -bool true
```

## ARM64 開機動畫

Apple App 與 Linux 桌面使用相同的開機素材時，桌面透過 fbdev 傳送畫格編號與素材摘要，Apple 端直接在 Metal 共享緩衝區繪製。桌面仍負責計時與翻頁。摘要包含色盤、畫格範圍、時序及壓縮資料的 SHA-256。舊版 App、不同素材、旋轉面板或無法使用共享緩衝區時，桌面會自行繪製。一般 Linux PC 不會發出此請求。

更新素材後先重新產生資源，再建置兩端。可在 Mac 從專案根目錄執行以下像素比對，涵蓋拒絕加速時的回退、完整播放與跳幀。

```sh
cargo run --quiet --release --locked --bin image-build -- --resources
cc -std=c11 -Wall -Wextra -Werror -O2 -DAGENTICOS_LINUX -iquote build \
  apple-app/Scripts/boot-frame-smoke.c kernel/boot-splash.c -o build/boot-frame-smoke
build/boot-frame-smoke
```

## ARM64 桌面圖層轉換

Apple 相容層在封裝時比對桌面 ELF 的混合圖層迴圈，執行時核對程式碼和記憶體範圍。符合條件時，Apple CPU 可批次處理同一列的一般色值與圖層索引，最後一個像素交回客體處理。遇到指令變更、記憶體重疊、存取範圍不足或啟用記憶體觀測時，沿用客體原有流程。

在已準備好相容層的 Apple Silicon Mac 上，可從 `apple-app` 目錄執行以下測試。將 `$desktop` 設為該版本解包後的 ARM64 `agenticos-desktop` 路徑。設定 `AGENTICOS_INTERPRETED_MIXED_LAYER=1` 可在啟動 App 時停用這項最佳化，供效能對照。

```sh
export LIBUNICORN_PATH="$PWD/.build/unicorn-tci-mac"
.build/linux-arm64-python/bin/python -B Scripts/mixed-layer-row-smoke.py "$desktop"
.build/linux-arm64-python/bin/python -B Scripts/layer-color-row-smoke.py "$desktop"
```

## 連續拖曳與換幀

支援宿主全螢幕協定時，桌面會觀察按住指標期間的輸入間隔。若連續兩段間隔接近螢幕更新週期、上一筆已提交，而且下一筆預計落在換幀附近，桌面會短暫等候輸入。額外等待不超過四分之一幀，最長 3 毫秒。到達原定換幀時間後，有新輸入就可以繪製。放開、取消或更新率改變都會清除預測。原生 Linux 沿用原來的換幀時間。

可執行 `tests/pointer_frame_smoke.c` 核對不同更新率的等待上限。實機測量時，請讓每次縮放輸入至少跨越一個邏輯像素，並分別記錄 Metal 呈現時間、視窗邊角位置和 WebView 快照送出次數。動態桌布即使在視窗沒有移動時也會更新。

## 視窗陰影混色

支援宿主全螢幕協定的桌面會將圓角附近的短陰影列合併為四塊透明度遮罩。快取只保留形狀與透明度。移動、縮放或切換底圖時，混色器使用當前背景，拖曳結束時也會重新核對原始遮罩。若混色器無法一次處理整塊，桌面會逐列繪製。未啟用宿主協定的 Linux 桌面沿用原本的陰影路徑。

左右直邊每批最多處理 128 列。上下陰影中央寬度介於 32 至 4096 像素且能分開繪製圓角時，各以一塊遮罩提交。快取依每列實際透明度更新，涵蓋拖曳開始、放開及硬體遮罩切換。超出範圍或無法批次混色時，沿用逐列繪製。測試時要分別記錄桌面呈現率與視窗實際移動的位置數，因為動態桌布也會產生畫格。

更新時須一併重建 ARM64 桌面及其加速資訊。可在專案根目錄使用 `tests/theme_shadow_smoke.c` 比對逐點、逐列和整塊繪製。量測拖曳時，請對照 `desktop.log` 中的 `video_blend_row`、`video_blend_bitmap`、實際呈現時間與 App CPU 用量。

## 桌面專注番茄鐘

在 ARM64 桌面加入「專注番茄鐘」卡片，點「單次」切到「四輪」。前三輪專注後各休息 5 分鐘，第四輪後休息 15 分鐘，整組完成後停止。可在專注或休息時暫停，也能跳過當次休息。詳見[桌面操作、CLI 和本機 MCP](../TECHNICAL.md#四輪專注與休息)。

Mac 測試階段 `focus-cycle-a` 使用隔離環境，在 1280 × 720 桌面以滑鼠切換模式、開始、暫停、重設並切回單次，比對按鈕和輪次的像素變化。測試環境必須尚未建立自訂主題與卡片位置。完整循環另以 Linux 測試用時鐘驗證。

## 桌面小工具的線段混色

在 Apple App 內拖曳視窗時，桌面會重畫被遮住或重新露出的小工具。支援此功能的 ARM64 桌面會把縮放握把的三條斜線合成一張遮罩，並逐段快取網路流量圖的覆蓋率。折線端點仍依原順序混色，換主題時重新取得色彩。遇到過大的線段或無法批次混色的區域，桌面會逐點繪製。一般 Linux PC 沿用逐點繪製。

從 `apple-app` 執行 `sh Scripts/widget-line-smoke.sh` 可比對兩條繪圖路徑。更新此功能需重新封裝 ARM64 桌面，已安裝的舊桌面仍使用原本的繪圖程式。

## Metal 繪圖傳輸區的閒置回收

ARM64 桌面在停止送出繪圖工作約兩秒後，或關閉客體螢幕時，會清除可重用的面板輸入並要求回收整段傳輸區。Mac 與 iPad 的相容層會核對映射範圍和寫入權限。若映射不完整、仍有待收取的 GPU 回覆，或 Metal 仍持有緩衝區，就保留原資料。

回收時保留客體和宿主位址，將整段換成按需配置的空白頁。桌面可直接寫入下一筆輸入，首次送件時才重新綁定 Metal，之後連續繪圖沿用同一個緩衝區。這項回收不會清空目前顯示的畫格、WebView 快照或桌布。

在環境的 `desktop.log` 查看 `mac_metal_transfer_idle` 或 `ipad_metal_transfer_idle`。`discards` 記錄成功回收次數，`rebinds` 記錄重新綁定次數。`range_bytes` 累計處理的映射長度。實際省下的實體記憶體取決於已使用的頁數，同一段映射也可能多次回收。

在 Mac 的專案根目錄執行 `sh apple-app/Scripts/metal-transfer-idle-smoke.sh` 量測程序的實體記憶體占用，並核對回收前後的 GPU 讀寫。使用已安裝 Unicorn 的 Python 執行 `apple-app/Scripts/graphics-transfer-smoke.py`，可檢查客體權限、部分映射與非同步送件。

## Metal 場景與動畫的暫存回收

Mac 與 iPad 會分別記錄 3D 場景、光帶和光球遮罩暫存的使用時間。某一類暫存停用兩秒後，下一次桌面繪圖會回收該類資源。其他視窗或動畫仍在更新時也能回收。若整個桌面已閒置或關閉螢幕，客體成功釋放傳輸區後就一併清理，無須設定背景計時器。

場景的色彩、深度和頂點暫存可在下次繪製時重建。光帶的精細像素保留到客體開始新畫格或釋放傳輸區，確保延遲讀取時仍可使用。回收不改動已顯示的畫格、桌布、特效輸入與已編譯的 Metal 管線。

在環境的 `desktop.log` 查看 `mac_metal_scratch_idle` 或 `ipad_metal_scratch_idle`。`scenes`、`ribbons` 和 `masks` 分別記錄三類暫存的回收次數。晶片內深度附件也計入場景回收次數，不能藉此推算實體記憶體用量。Mac 原生測試 `scene-idle-a` 會開啟 3D 檢視器，等候三秒後旋轉模型，並比對轉回原位的輪廓。

## Metal 三角形場景

Mac 與 iPad 的 `GFX_SCENE` 在支援的 Apple GPU 上，若頂點後的輸出起點和每列位元組數符合裝置對齊要求，就建立暫時的 Metal 紋理視圖，直接繪入共享輸出區。小型場景由編碼器內嵌頂點，超過 4 KiB 時重用最多 24 KiB 的頂點緩衝區。每次同步提交完成即釋放視圖，不保留客體傳輸區。一般桌面合成使用另一條路徑。

不符合對齊要求或無法建立視圖時，沿用私有色彩紋理與複製流程，只快取最近尺寸。切回直接輸出即釋放私有色彩紋理。支援的裝置使用晶片內暫存深度，若配置失敗則改用私有深度紋理。每幀先清除附件，完成後允許系統回收私有紋理內容。圖形服務日誌的 `direct_scenes` 統計成功直接輸出的幀數，`direct_scene_bytes` 累計省去的整幀複製位元組數，不能當作常駐記憶體降幅。

在有 Metal 工具鏈的 Mac 上，從專案根目錄執行 `sh apple-app/Scripts/metal-scene-smoke.sh`。附加本機 `.app` 路徑可使用已封裝的著色器，例如 `MTL_DEBUG_LAYER=1 sh apple-app/Scripts/metal-scene-smoke.sh /Applications/AgenticOS.app`。測試涵蓋對齊與未對齊的列寬、切換傳輸區、頂點上限、輸出邊界、深度遮擋、附件重用、三類暫存獨立回收、桌布保留與重繪後的像素比對。另執行 `sh apple-app/Scripts/desktop-snapshot-native-smoke.sh` 檢查桌面三槽輪替。

## 內建動態桌布的 Metal 合成

Apple 面板更新動態桌布時，桌面會分開記錄 GPU 圖層更新和 CPU 畫布變動。若只有桌布換幀，仍會重新合成桌布區域，但可略過未變動的畫布掃描。上次完整面板提交成功、來源與尺寸相同，且共享緩衝區仍保留該次輸入時，也能省去整張索引畫面的複製。游標、視窗或狀態列變更仍依畫布變動區域處理。

在 Mac 上從 `apple-app` 執行 `sh Scripts/panel-input-smoke.sh`，可檢查面板輸入重用、共享區覆寫、部分畫面提交、變更尺寸與錯誤回退。這項測試替換了 Linux 的傳輸介面，實際顯示仍需在裝置上驗證。

直接輸出至面板時，若來源寬高各自不超過對應輸出軸的 90%，且畫面未疊加光球或光帶，Metal 可讓同一組 16 × 16 個像素共用桌布、磨砂及狀態列的取樣結果。這條路徑保留雙線性插值，浮點捨入可能造成一個色階的差異。裝置不支援此核心或不符合上述條件時沿用原有合成方式。

可在 `desktop.log` 對照 `metal_wallpaper_scaled` 的畫格數與 `metal_wallpaper` 的 `direct` 次數。`metal_composition` 內的 `gpu_ms` 除以 `frames` 是該次執行中每次合成平均占用 GPU 的毫秒數，包含其他類型的合成。這個數字無法單獨推算螢幕更新率。

桌面和 Apple 圖形服務都支援 `GFX_THEME_SHARE_BYTE` 時，內建動態桌布依顯示器的垂直同步時間排程。桌面只傳送尺寸、主題、色彩和動畫相位。Metal 將圖案畫入私有緩衝區，磨砂與桌面合成直接讀取同一份像素。開啟玻璃效果時，即使視窗遮住半個桌面，背景仍會更新。若圖形服務沒有宣告支援、共享圖層已讓給 WebView，或需要 CPU 讀取像素，桌面會沿用原本的繪製流程。

在 `desktop.log` 核對 `metal_wallpaper_shared`、`metal_wallpaper` 的上傳像素與直接合成次數。這些計數包含影片桌布。測試內建主題時應單獨啟用該主題。離屏畫格通知只能量測產出速率，確認螢幕 FPS 需在前景檢查 Metal 的 `presentedTime`。

### 桌布特效的同步與記憶體

Mac 和 iPad 收到新的混色與磨砂配置時，會檢查各道特效的輸入索引。若某道特效要讀取尚未同步的先前輸出，Metal 會在該道開始前同步緩衝區。同一份配置可跨幀重用同步位置。結束桌面後可在 `desktop.log` 查看 `mac_metal_effect_sync` 或 `ipad_metal_effect_sync`。`barriers` 是實際加入的同步次數，`skipped` 是相較於每兩道特效之間都同步所省下的次數。兩者無法直接換算為畫格率。

特效輸入與輸出緩衝區分別依需求調整。現有容量超過需求四倍且可回收至少 1 MiB 時才縮小，減少小幅變動造成的重新配置。若縮小失敗會沿用原緩衝區，清空特效時則釋放兩者。此處的配置量不包含桌布、顯示畫格、應用程式或系統其他記憶體。

在 `apple-app` 執行 `sh Scripts/metal-effects-smoke.sh` 可用本機 Metal 裝置檢查互不相依、逐道相依與混合相依的特效，逐像素比對完整同步結果，並驗證縮容、清空及無效請求處理。

### 核對 Metal 實際呈現率

結束桌面後，可在該環境的 `desktop.log` 查看 `ipad_frame_timing` 或 `mac_frame_timing`。一般執行時只在記憶體累計，無須開啟逐幀追蹤。相同畫格序號、時間為零、重複或倒序的呈現時間都不會增加樣本數。少於兩筆有效樣本時不輸出這一行，可先查 `frame_transfer` 的 `presented`。

`samples` 是有效時間戳數量，`span_ms` 是第一筆至最後一筆的時間。`fps` 以樣本數減一除以這段秒數，包含靜止與暫停期間，範圍限於同一個畫格佇列。`longest_ms` 是最長間隔，`p95_upper_ms` 以 0.1 毫秒為單位向上取整，超過 100 毫秒以 -1 表示。動態桌布也會產生新畫格。評估視窗拖曳時，還需要比對視窗位置與輸入事件。

## GIF 桌布的重複畫格

macOS 和 iPadOS 會比對縮放、裁切後的像素。相鄰畫格內容相同時，下一輪合併等待時間，保留原本的顯示時長。首尾相同也能跨循環合併。因解碼或刷新率限制略過的畫格，必須實際比對後才能合併。

如果整個循環已確認只含同一張畫面，客體會保留該畫面，播放器會結束解碼工作並釋放快取。切換桌布或結束桌面時，連線事件會觸發清理。這套流程適用於 Metal 共享緩衝區、差異傳輸與完整像素傳輸。

短 GIF 在 8 MiB 預算內快取整輪畫格。每一格都已解碼並存入快取後，播放器會放開 ImageIO 來源和繪圖工作區，依原來的時間表繼續播放。若播放途中曾跳格，會保留來源直到補齊缺格。超過快取預算的 GIF 會按需解碼。

無法使用 Metal 共享時，短 GIF 會直接以快取的像素比對上一格。需要比對的影片、SVG 和未快取的 GIF 會輪用兩個像素緩衝區，整個封包送完才交換。即使只送了局部變動，也可把本次重繪的整張圖作為下一次的比對基準。內容相同或傳送失敗時，原基準會保留。

在 Apple Silicon Mac 的 `apple-app` 目錄執行 `sh Scripts/wallpaper-gif-smoke.sh`，會以 ImageIO 產生測試檔，檢查快取上限內外的播放時序、靜止時停止取樣、解碼來源和工作區釋放，以及關閉連線後釋放播放器。測試也會重建接收端的畫面，核對首尾像素、跨區段變動、緩衝區輪替與傳送失敗。另可傳入修改前的 `GuestWallpaper.swift` 絕對路徑，輸出舊版取樣次數供比較。這是離屏測試，取樣次數只代表 GIF 播放迴圈的工作量。

## SVG 桌布的 Metal 共享

在「顯示」中選取本機 SVG 動態桌布，或執行 `agenticos --wallpaper video /home/agenticos/loop.svg fill`。使用 `fit` 可保留完整構圖。WebKit 負責排版與取圖，播放器將結果繪入 Metal 共享緩衝區。GIF 與 SVG 都會比對像素，內容相同時不傳送畫格。未快取的畫格按需輪用最多兩個緩衝區。短 GIF 仍可保留整輪快取，配置預算為 8 MiB。

主機宣告 `AGENTICOS_METAL_SVG` 且桌面可用 Metal 共享時，每個更新畫格透過播放器連線傳送 16 位元組的通知，收到 1 位元組確認後才繼續。較舊的主機及需要讀取像素的桌面仍可使用差異傳輸。開啟玻璃效果時，視窗下方可見的桌布會繼續播放。關閉玻璃效果且視窗遮住大半桌面時，合成器會保留最後一格並停止播放器，回到桌面後再啟動。

在 `apple-app` 目錄執行 `sh Scripts/wallpaper-gif-smoke.sh` 可檢查共享像素、輪替與斷線處理。使用本次建置的 Mac App 及相同版本的 ARM64 測試環境，執行 `python3 Scripts/wallpaper-svg-smoke.py --app "$APP" --environment "$ENVIRONMENT"`。其中 `APP` 指向 .app，`ENVIRONMENT` 指向包含 `manifest.json` 的環境目錄。測試使用臨時副本，驗證暫停、恢復、首格停留十二秒後播放及玻璃合成，並核對 `desktop.log` 的共享畫格與上傳像素數。

## 影片桌布的 Metal 轉換

macOS 和 iPadOS 的影片播放器使用兩個輪替的輸出緩衝區，一個顯示、一個準備。當 BGRA 每列位元組數符合裝置的 Metal 對齊要求，且兩個緩衝區都能建立紋理時，Core Image 會直接寫入輸出緩衝區，省下一次逐幀複製。其他尺寸沿用中間紋理與複製流程，保持原本的畫面比例和像素排列。

影片、GIF 和 SVG 共用相同的交付流程。合成器會等讀取桌布的 GPU 命令完成，換上新畫格後才記錄接收編號。播放器收到客體回覆，並核對播放世代及接收編號後，才能覆寫前一格。中斷連線、回覆無效或編號不符都會停止該次播放。合成器只讀取播放器交付的畫格。切換至一般上傳或主題繪製時，合成器會另行配置可寫入的緩衝區。局部上傳會保留未覆蓋的像素。

在 Apple M4 Pro 上，以 `MTLBuffer.allocatedSize` 加總 640 × 360 影片輸出緩衝區的配置量，從三格的 2,801,664 位元組降至兩格的 1,867,776 位元組。此數據只計影片輸出，未計入解碼、額外紋理和其他桌面資源。可執行 `sh Scripts/metal-effects-smoke.sh` 檢查切換時原始畫格是否保持完整，以及舊的播放世代是否失效。

使用 Metal 共享桌布時，GPU 在同一個命令緩衝區內逐像素比對轉換結果與上次送出的畫格。完全相同時仍依影片時間戳等待，但沿用目前畫面，省下傳送通知、等待回覆與桌面重繪。影片仍會解碼和轉換，每格都不同的影片會多出比對成本。若無法建立比對管線或共享旗標，則照常逐格送出。

在 Mac 的 `apple-app` 目錄執行 `sh Scripts/wallpaper-metal-smoke.sh`，可用實體 GPU 驗證五種尺寸的像素、方向及緩衝區輪替。測試也會連續重送四次相同畫格，再檢查只改一個色彩位元時能否偵測變化，涵蓋跨步邊界與最後一個像素。這是離屏測試。桌面 FPS 需另在 App 進入前景後量測實際呈現時間。

桌面和輸出方向對應後尺寸一致時，Metal 可直接用整數座標合成動態桌布。原尺寸桌布與玻璃效果使用獨立的合成管線，讓一般視窗維持原本的繪圖路徑。直寫面板時保留完整列寬與局部更新的起點，無須增加中間畫格。透光狀態列仍會取樣背景，色彩濾鏡和其他像素格式仍依面板設定轉換。面板旋轉 90° 或 270° 時，寬高交換後再判斷是否符合原尺寸或放大條件。180° 只需反向讀取兩軸。語音動畫沿用既有的合成方式。

在 Mac 或 iPad 的系統桌面上，旋轉後成功使用專用管線的單區更新會累計在 `desktop.log` 的 `mac_metal_rotated` 或 `ipad_metal_rotated`。其中 `native` 記錄原尺寸，`scaled` 記錄放大，均包含視窗與動態桌布。批次更新另有統計。遊戲內的旋轉鍵只旋轉網頁，與桌面方向分開計算。

在裝有全民打麻將的隔離 Debug 環境中，指定 `AGENTICOS_NATIVE_SMOKE_PHASE=mahjong-preview-a` 和該環境的 `AGENTICOS_NATIVE_SMOKE_ROOT`，即可核對首頁是否置中、完整顯示，並擷取 WebKit 預覽與客體面板。將隔離客體的 `/etc/tablet-rotation` 設成 90 或 270，測試程式會交換虛擬面板的寬高，保留桌面邏輯方向。前景互動另用 `mahjong-a` 測試。

可在 `desktop.log` 查看 `mac_metal_wallpaper_native frames` 或 `ipad_metal_wallpaper_native frames`。這項數字計算成功的原尺寸桌布合成次數，局部更新也會計入，無法直接換算成螢幕 FPS。在 `apple-app` 目錄執行 `sh Scripts/metal-wallpaper-composition-smoke.sh > 合成耗時.csv` 可逐像素比對一般與原尺寸管線，檢查局部更新邊界，並在三種解析度各量測三組輸出設定。每組先暖機四輪，再交替記錄 31 對 GPU 命令耗時，單位為微秒。

## Metal 桌面快照

macOS 與 iPadOS 的桌面保留來源畫布及最多兩張顯示畫格。支援 Metal 快照時，起初只配置第一張。若呈現器正在讀取而客體要寫入，或第二張 FIFO 畫格需要排隊，才建立另一個緩衝區與對應的貼圖。若裝置無法建立快照核心，仍沿用兩個固定的共享緩衝區，由 CPU 同步。

呈現器同時只讀一張畫面。取得可繪製表面後，呈現器會選取最新的普通畫格，並確認是否切換到 FIFO。FIFO 依序呈現，最多排入兩張。快照寫入、呈現器讀取或 FIFO 排隊時，系統不會釋放已配置的畫格。釋放備用畫格時會同步清除像素有效標記，讓重建後的第一幀能補齊沒有變動的區塊。只有備用畫格配置失敗時，普通翻頁才會等候呈現器釋放目前畫格，最多 100 毫秒。逾時會略過該次更新，避免卡住客體。FIFO 維持原有的喚醒重試流程。

從 `--display-status` 的 `framebuffer` 讀取目前與完整容量。下表依 M4 Pro 的實際列距計算。App 實體記憶體用量還會受其他配置影響，須分別量測。

| 桌面解析度 | 雙畫格完整容量（位元組） | 單畫格配置量（位元組） | 減少量 |
|---|---:|---:|---:|
| 1280 × 720 | 7,372,800 | 3,686,400 | 3.52 MiB |
| 1920 × 1080 | 16,588,800 | 8,294,400 | 7.91 MiB |
| 2560 × 1440 | 29,491,200 | 14,745,600 | 14.06 MiB |
| 3840 × 2160 | 66,355,200 | 33,177,600 | 31.64 MiB |

驗證時可對照 Mac 的 `--display-status`、`--display-mcp` 提供的 `apple_display_settings` 以及客體的 `/proc/agenticos-framebuffer`。最後一項只提供畫格佇列相關的資料。三個入口皆為讀取，查詢本身不會要求重畫。

在專案根目錄驗證佇列與 Metal 快照。最後兩項測試的 `app` 變數須指向隔離的 `dev.agenticos.apple.local-desktop-smoke` Debug App。

```sh
sh apple-app/Scripts/desktop-frame-queue-smoke.sh
sh apple-app/Scripts/desktop-frame-queue-smoke.sh -fsanitize=thread
MTL_DEBUG_LAYER=1 sh apple-app/Scripts/desktop-snapshot-native-smoke.sh
python3 -B apple-app/Scripts/display-monitor-smoke.py --app "$app" --resolution 2160p
AGENTICOS_CPU_FRAME_SYNC=1 python3 -B apple-app/Scripts/display-monitor-smoke.py --app "$app" --resolution 1080p
```

### 匯出與分享桌面截圖

Mac 和 iPad 的原生桌面截圖會擷取最新已發布的完整畫格。即使視窗縮小，PNG 仍維持客體的原始解析度、每色 8 位元與 sRGB。這個流程也用於分享預覽，分享服務收到的是原尺寸 PNG。直接分享剪貼簿中的 PNG 時仍沿用原始資料。

截圖直接將桌面的 BGRX 複製為 RGB，略過列尾填充和未使用的第四個位元組。ARM64 每次處理 16 個像素，尾端按實際寬度處理。原生備援桌面也共用這項轉換。以 3840 × 2160 為例，單張截圖的像素暫存由 31.64 MiB 降至 23.73 MiB。這個數字不含 PNG 編碼器、輸出資料和其他畫格。

複製結束就釋放畫格鎖。ImageIO 從不同高度取連續列，合計不超過畫面的 1/16，比較直接壓縮和使用 Up、Paeth 濾波的結果。完整畫面只編碼一次。樣本太小或試算失敗時使用系統預設值。兩條路徑皆為無損壓縮，檔案大小受畫面內容影響，個別檔案可能略大。

在專案根目錄執行以下測試。前兩項核對備援桌面和分享內容，後兩項核對列距、容量不足、同步與非同步畫格、回收後重建，以及每個像素的 RGB。

```sh
clang -O2 -Ibuild -Wl,-dead_strip apple-app/Scripts/desktop-snapshot-smoke.c -o build/desktop-snapshot-smoke-c
build/desktop-snapshot-smoke-c
sh apple-app/Scripts/desktop-share-smoke.sh
sh apple-app/Scripts/desktop-frame-queue-smoke.sh
MTL_DEBUG_LAYER=1 sh apple-app/Scripts/desktop-snapshot-native-smoke.sh
```

### 同步遮罩與取樣

每列依 SIMD 群組分段，每段有四批像素。同步記錄用一個位元組的低四位和高四位分別追蹤前後半段，各用三個位元標示已同步的緩衝區。以 32 個執行緒的 SIMD 群組和 3840 × 2160 畫面計算，同步遮罩占 64,800 位元組，回填單位從 128 個像素縮小到 64 個。

GPU 用每半段的起點與中點來提早確認變動。每個像素先乘以 `0x01030507`，取低 32 位元的最高八位。起點值加上兩倍中點值後保留低八位，再將高四位與低四位作互斥或。前後半段各占四位，合計一個位元組。這些取樣來自同一條執行緒已讀取的像素，不需額外讀取來源。所有取樣緊接在遮罩區後方，僅在整個緩衝區末端作四位元組對齊。

首次顯示與 FIFO 畫格會完整寫入並使舊取樣失效。CPU 接手或快照失敗時會清除同步記錄。遮罩最高位標記取樣有效，`0x08` 標記本次變動。GPU 在第一張重複畫格清除此位元，CPU 每次合併檢查 64 個區段，尾端只檢查有效遮罩。

輪替時，若須回填的半段取樣已變動，可直接覆寫該半段。已同步的區段，包含原位更新，只有在上次有變動且本次兩半取樣都改變時才整段覆寫。其餘情形逐像素比對，讓單點與窄條維持局部更新。取樣相同或失效時仍須實際比較像素。列尾不足四批時逐像素檢查邊界。

在 Apple M4 Pro 的 3840 × 2160 畫面上，取樣從 129,600 減至 64,800 位元組。狀態緩衝區長度從 194,400 減至 129,600 位元組。Metal 回報的實際配置在 4K 從 192 降至 128 KiB，在 1080p 從 48 降至 32 KiB，720p 維持 32 KiB。這些數字只計入同步遮罩和取樣。

與同樣每段四批、每半段八位元取樣的版本交替比較九組。每組預熱十幀，再取六十幀 GPU 命令耗時的中位數。十八種 4K 情境中有十七種的配對耗時變化中位數下降，原位全畫面下降 17.49%，輪替拖曳下降 4.92%，刻意讓折疊取樣碰撞的原位測試增加 1.04%。這些離屏結果不涵蓋上屏時間與輸入延遲。

### 分半判斷的歷次比較

以改動前同樣每段四批的版本為基準，在 Apple M4 Pro 上交替測量三輪 3840 × 2160 離屏快照。每輪略過前 10 張，取後 60 張 GPU 命令耗時中位數。下表分別列出三輪耗時及配對變化率的中位數。拖曳測試讓半寬視窗每幀水平移動 17 像素，視窗內含固定色帶。結果只涵蓋快照命令，未量測 iPad 實機或整體畫面更新率。

| 更新內容 | 原本（微秒） | 分半判斷（微秒） | 耗時變化 |
| --- | ---: | ---: | ---: |
| 模擬視窗拖曳 | 333.29 | 324.12 | −3.39% |
| 窄條落在前半段起點 | 298.92 | 272.13 | −8.96% |
| 窄條落在後半段起點 | 298.96 | 273.75 | −9.02% |
| 全畫面 | 328.87 | 321.25 | −1.63% |
| 原位單點 | 265.12 | 269.75 | +0.08% |

### 雙點取樣的離屏量測

在 Apple M4 Pro 上以相同的 3840 × 2160 畫面比較單點與雙點取樣。執行三次測試，每次交替測量三組，每組略過前 10 張，再取 60 張 GPU 快照耗時的中位數。前兩欄分別取九組耗時的中位數，末欄取九組各自變化率的中位數，因此不一定等於前兩欄相除的結果。負值表示耗時減少。

| 更新內容 | 單點（微秒） | 雙點（微秒） | 配對耗時變化 |
| --- | ---: | ---: | ---: |
| 輪替單點 | 257.33 | 256.33 | -0.36% |
| 輪替視窗 | 271.25 | 270.88 | -0.08% |
| 模擬視窗拖曳 | 313.37 | 302.04 | -3.17% |
| 窄條落在後半段起點 | 264.08 | 263.88 | -0.38% |
| 前半段起點更新 32 像素 | 258.71 | 258.25 | +0.19% |
| 前半段起點更新 8 像素 | 263.38 | 263.96 | +0.25% |
| 窄條落在前半段中點 | 289.54 | 263.46 | -9.10% |
| 窄條落在下一段起點 | 263.13 | 263.38 | -0.14% |
| 窄條跨區段移動 | 301.29 | 302.75 | +0.83% |
| 紅綠通道 | 321.25 | 322.38 | +0.19% |
| 輪替全畫面 | 317.00 | 316.62 | -0.01% |
| 原位單點 | 241.13 | 238.50 | +0.51% |

拖曳圖案沿用每幀水平位移 17 像素的半寬色帶視窗。中點窄條的寬度為 8 像素。兩點同時改變也可能產生相同取樣，因此測試另以起點與中點交替輸入 `(2, 0)` 和 `(0, 1)`，逐像素驗證輪替結果、同步遮罩及變動旗標。當時每輪涵蓋 11 種尺寸、15 種圖案，共 14,850 張快照。上述時間僅涵蓋離屏 GPU 命令，未測量 iPad 實機更新率或輸入延遲。

比較 4K 快照耗時時，可執行 `build/desktop-snapshot-smoke 基準檔.metal --baseline-four`。若基準檔採用舊版每段八批的配置，請省略 `--baseline-four`。

目前的測試涵蓋 11 種尺寸、18 種圖案、原位及輪替兩種路徑，各 90 幀，共 35,640 張快照。在專案根目錄執行下列指令，可用 Mac 實體 GPU 核對像素、每段變動旗標、列尾填充與同步記錄。測試涵蓋靜止、游標移動、折疊碰撞、單點、中央視窗、水平拖曳、單側取樣碰撞、全畫面、僅紅綠通道改變、混合取樣相同但像素不同、前後兩半交錯寫入、整批前緣、分段起點、前半段、後半段與跨界移動的窄條，也會模擬 CPU 接手後清除同步記錄。窄條測試分別依舊版與新版的遮罩規則計算需回填的像素位元組，未計入逐像素差異寫入，實際記憶體頻寬需另行量測。

在執行檔後加上每段八批像素的舊版 `iPadDesktop.metal` 路徑，可交替測量兩版在 3840 × 2160 解析度下的輪替單點、視窗、窄條、紅綠通道變色、全畫面與原位單點更新。每輪略過前 10 張，取後 60 張 GPU 命令耗時的中位數。離屏測試不涵蓋桌面合成或螢幕呈現時間。

以下為先前在 Apple M4 Pro 上以每段八批像素的版本為基準、改為每段四批時所做的九輪 4K 配對測試。下表列出各版耗時中位數，百分比取每輪耗時變化的中位數。固定窄條位於每 256 個像素中的第 33 至 40 個像素。其餘六種情境的變化均在 1% 以內。尚未在 iPad 實機驗證。

| 更新內容 | 舊版（微秒） | 新版（微秒） | 耗時變化 |
| --- | ---: | ---: | ---: |
| 固定窄條 | 341.25 | 296.37 | −13.79% |
| 移動窄條 | 342.67 | 309.29 | −10.03% |
| 全畫面紅綠通道 | 329.08 | 337.50 | +2.69% |
| 全畫面 | 326.96 | 336.75 | +3.18% |

首張與 FIFO 畫格一定會發布。當來源與顯示緩衝區的列距都等於可見寬度乘以四時，Metal 會用一次連續複製傳送整張畫面，並在同一個命令緩衝區重設同步遮罩。任一側有列尾填充時，仍由運算核心逐列複製可見像素。一般即時畫格維持逐段比對。

在 Apple M4 Pro 上以相同的緊密排列畫面交錯測量兩種完整複製路徑。每種解析度測七輪，每輪各執行 100 次，捨棄前 10 次後取 GPU 耗時中位數。下表列出七輪的中位數及逐輪變化率的中位數。數據僅涵蓋快照命令，不含客體繪圖與螢幕呈現。iPadOS 已通過 ARM64 編譯，尚未量測實機耗時。

| 解析度 | 運算核心（微秒） | 直接複製（微秒） | 耗時變化 |
| --- | ---: | ---: | ---: |
| 1280 × 720 | 17.00 | 12.88 | −24.24% |
| 1920 × 1080 | 45.50 | 40.00 | −13.01% |
| 2560 × 1440 | 116.17 | 110.33 | −5.00% |
| 3200 × 1800 | 198.08 | 187.54 | −4.40% |
| 3840 × 2160 | 297.00 | 289.13 | −2.40% |

原生介面測試另用五種寬度、兩種目標列距，以 1,080 張畫面核對同步與非同步發布、重複畫格、取樣碰撞、CPU 接手後的重新同步，以及 Venus 共享緩衝區的非零偏移和不同來源列距。另逐段改變單一像素，再連續重讀兩次，核對變動位的設定與清除。

```sh
mkdir -p build
swiftc -O apple-app/Scripts/desktop-snapshot-smoke.swift -o build/desktop-snapshot-smoke
build/desktop-snapshot-smoke
sh apple-app/Scripts/desktop-snapshot-native-smoke.sh
```

Metal 會先判斷整段是否落在畫面內，只有列尾不足一段時才需要逐一檢查像素座標。CPU 接手時，若首次寫入的緩衝區沒有列尾填充，就整張複製。後續更新以 1024 位元組為單位略過相同區塊。變動密集時會連續複製整段，判斷時除了首、中、尾，還會檢查靠近首尾的相鄰區段，降低等距條紋造成整列複製的機會。分散更新時，ARM64 透過 NEON 每次比較 64 位元組，有差異才將已載入的來源向量寫回。列尾不足 64 位元組時只處理剩餘部分。取樣只用來選擇複製方式。

符合來源列加速條件的 ARM64 桌面也會用同一套比對方式把光帶來源送進共享緩衝區。日誌中 `native_source_transfer` 的 `written_bytes` 與 `reused_bytes` 分別統計實際寫入和省下的位元組。最後一列沿用客體指令，不計入這兩個數字。

在 ARM64 Mac 使用 Clang `-O3` 測量已初始化的 3840 × 2160 畫面，每像素 4 位元組，無列尾填充。每輪交替新舊版順序，各暖機兩次並核對整幀像素，再計時 30 幀，取 14 輪每幀平均耗時的中位數。[逐輪量測資料](../docs/frame-sync-arm64.csv)

| 合成場景 | 每幀寫入 B（前 → 後） | 每幀微秒（前 → 後） |
| --- | ---: | ---: |
| 靜止畫面 | 0 → 0 | 900.6 → 918.8 |
| 每列一個像素 | 138,240 → 138,240 | 967.5 → 869.1 |
| 每列兩段 16 B | 276,480 → 276,480 | 1,056.4 → 903.2 |
| 每隔 256 B 改動 16 B | 8,294,400 → 8,294,400 | 1,331.9 → 1,180.7 |
| 每列連續改動 3,200 B | 7,050,240 → 7,050,240 | 1,044.7 → 998.5 |
| 全幅更新 | 33,177,600 → 33,177,600 | 1,039.9 → 985.5 |
| 每列首、中、尾各 16 B | 33,177,600 → 414,720 | 1,012.3 → 1,163.3 |
| 每個 1 KiB 區塊三個單點 | 6,220,800 → 6,220,800 | 1,146.3 → 1,114.6 |
| 每個 1 KiB 區塊首、中、尾各 16 B | 33,177,600 → 6,220,800 | 1,044.5 → 1,278.0 |

當等距色帶命中舊版的三個取樣點，新版省下寫入量，但額外比較也會增加耗時。這些數據只涵蓋 CPU 同步函式，不能推算 iPad 更新率、整體桌面延遲或 GPU 耗時。


在 Mac 的專案 Python 環境中使用配套的 Unicorn TCI 函式庫，執行 `python3 apple-app/Scripts/source-rows-smoke.py 桌面執行檔 OrbBlitter.json --native`，即可將正式的 `FrameSync.h` 編譯成測試用函式庫，核對分散更新、列尾寫入量、客體記憶體與暫存器。執行檔須與設定檔內的 SHA-256 相符。

以下測試涵蓋未對齊的來源與目標、8193 種列尾長度及 522 組寬度與列距，核對首次寫入、靜止畫面、單點、分散及全幅更新。

```sh
mkdir -p build
clang -O2 -Wall -Wextra -Werror -fsanitize=address,undefined apple-app/Scripts/frame-sync-smoke.c -o build/frame-sync-smoke
build/frame-sync-smoke
```

## 內嵌 WebView 快照

macOS 和 iPadOS 在主執行緒向 WKWebView 取得快照，再由背景工作讀取像素、轉換色彩、判斷變更範圍和組裝差分封包。每個頁面同時只處理一張快照。主執行緒會先核對頁面、可見狀態與尺寸變更序號，才會替換差分基準、送出畫面。拖曳視窗時，即使尺寸變更後又回到原值，先前尚未送出的快照也會被捨棄。

每頁最多快取兩個點陣圖緩衝區，容量以 256 KiB 為單位。優先重用能容納新畫面的最小閒置緩衝區。尺寸變更的第一張畫格沿用現有空間，除非緩衝區容量已達新需求的兩倍，而且能省下至少 1 MiB。後續取得相同尺寸的畫格時，單頁自用的緩衝區若能省下至少 1 MiB，就可換成較小的配置。低頻探測時借來的共用暫存仍保留同組較大視窗所需的空間。

若新基準與上一張畫格逐像素相同，主機會直接保留已轉換好的較小緩衝區，省去複製及重送。若有任何像素變動，仍依協商的格式傳送差分或完整畫格。差分比對或傳輸仍在使用的緩衝區不會被覆寫，傳送時只包含目前畫格的像素。

頁面持續靜止半秒後，每秒最多探測四次。同一桌面的靜止頁面各自保留上一張畫面，容量接近時可輪流使用同一個暫存緩衝區。小於 1 MiB 的快照依原容量分組，從 1 MiB 起每 1 MiB 一組，從 Metal 配置門檻 5 MiB 起每 2 MiB 一組。每組保留實際用過且已無人讀取的最大暫存，不會預先配滿上限。若另一頁正使用暫存，當前頁面會直接使用自己的緩衝區。畫面有變化就立即送出，仍靜止時才將下一次探測錯開最多約 16.7 毫秒，避免兩頁持續同時取圖。最後一頁離開這組容量後，共用暫存即可釋放。此機制同時適用於 CPU 點陣圖與 Metal 共享記憶體。

同組頁面會各自登記所需容量。較大的視窗縮小、離開或關閉後，靜止滿 1.5 秒且目前需要最多空間的頁面可在下次探測時收回多餘的暫存。若另一個視窗還需要原尺寸，則繼續使用既有配置，避免反覆擴充。

靜止達 1.5 秒後，若最近一張已送達的畫面有至少 1 MiB，背景工作會先估算所需空間。以連續 16 個像素為一組，同色且完全不透明的組只記錄一個顏色值。文字、漸層、透明區和不完整的尾組保留各像素原值。索引加上原色若超過原圖的四分之三，就繼續保留原圖，該次靜止期間不重複嘗試。換成較小的基準無須重送畫面。

同一張快照內若有重複的字形、表格邊框或紋理，完整比對每組 64 位元組後，可以讓多個位置共用同一份原色。建立索引時使用 8 KiB 的暫存表，查得的資料若有任何差異就另存。不完整的尾組單獨保存。暫存表不跨快照、視窗或桌面保留。

「桌面效能」中的「較原圖減少」等於 `webview_original_bytes - webview_packed_bytes`。隱藏後釋放基準，數字就會隨之下降。舊版桌面可能未提供這組欄位，Agent 應先檢查欄位是否存在。

Metal 直接讀取索引，將新快照與基準逐像素比對。CPU 在轉換白底色彩時同步核對，畫面相同就跳過寫回。若使用 Core Graphics 或內容有變化，CPU 可從索引直接產生差異遮罩。收到輸入或重新顯示時仍能傳送局部差分，下一張有變化的畫面會成為新的完整基準。

可從 `--display-status` 或本機 MCP 的 `apple_display_settings` 讀取 `framebuffer.webview_buffers` 和 `framebuffer.webview_buffer_bytes`。例如 3 MiB 和 3.5 MiB 的兩個視窗共用一個 3.5 MiB 暫存，兩張原始基準加上暫存共占 10 MiB。縮減後改計索引與保留的原色，緩衝區數量可以維持相同。這些計數只涵蓋快照，不代表整個 App 的記憶體用量。

Mac 視窗被完全遮住或 iPad App 進入背景時會暫停快照。主機透過 `WEB_READY` 宣告 `WEB_VISIBILITY_SUPPORT` 後，支援此功能的 Linux 桌面也會在個別視窗可見狀態改變時送出 `WEB_VISIBILITY`。只有主機與客體視窗都可見時才會取圖。與舊版搭配時仍沿用原有的接收確認機制。

持續隱藏 750 毫秒後釋放快取與差分基準。短暫切換視窗可以沿用原基準，恢復時仍能送差分。若基準已釋放，第一張會重新傳送完整畫格。傳送佇列保留尚未送完的資料，主機也會等上一張畫格收到 `WEB_ACK` 才啟動下一張。

Apple Silicon 上，符合尺寸、預乘透明度及 sRGB 格式的快照，會經由 Accelerate 的 vImage 直接讀入緩衝區。當快照至少有 1,310,720 個像素、同尺寸的前一張已送出，而且兩張圖都使用 Metal 共享記憶體時，GPU 會在原地完成通道重排、白底合成與差異比對。轉換暫存每 32 個像素會額外占用 4 位元組來記錄哪些像素有變化。背景工作讀取這份遮罩，依接收端支援的格式及資料量選擇單段、多段或完整畫格。內容相同時不會重送。

Metal 快照比對時，每條執行緒一次處理四個像素。如果四個像素都是不透明的 BGRA，就直接和舊畫格比對，省去白底合成與寫回。每八條執行緒合併成一個 32 位元遮罩。末組不足四個像素時，緩衝區仍預留完整的 16 位元組，填充部分不計入差異或傳輸。

Apple Silicon 的背景工作使用 NEON 一次檢查 16 個遮罩，能略過連續 512 個未變的像素。若畫面首尾兩組都有變化，就直接定位範圍。靜止頁面再次比對相同時，會沿用原有基準，省去建立傳輸用的 `Data` 和釋放回呼。

較小的快照、首張畫面或缺少相容 Metal 管線時，沿用 CPU 的 NEON 轉換。若 GPU 執行失敗，會從原始影像重新讀入像素，避免把部分轉換的結果當作新畫面。其他格式則交給 Core Graphics。

若縮放前最近兩次快照相同，App 會在拖曳期間保留這個判斷。每個新尺寸的第一張快照仍按螢幕更新節拍取得，後續同尺寸的探測間隔至少為 80 毫秒。新的尺寸或輸入會取消等待。偵測到同尺寸的內容變動後，取圖會恢復螢幕更新節拍。

視窗尺寸改變後，WebView 會傳送完整畫格以建立新基準。每邊最多 2,048 像素，總量依 `linux/webview/protocol.h` 的 `web_size` 和 `WEB_MAX_PIXELS` 最多 2,304,000 像素。支援 `WEB_NATIVE_SIZE_SUPPORT` 的版本可傳送 1920 × 1200，完整像素占 9,216,000 位元組。Linux 用戶端連到未宣告此能力的舊服務時，仍會把畫面限制在 786,432 像素。App 優先請求可容納整張畫面及表頭的傳送緩衝區，若系統拒絕則逐級降低要求並分段續傳。下一張畫格仍須等客體確認接收。

在 `apple-app` 目錄以本機測試專用的 Mac Debug App 執行 `python3 -B Scripts/display-monitor-smoke.py --app "$APP" --web-idle`。測試會並排開啟日曆及規格遷移測試，比對 App、CLI 與本機 MCP 讀到的快照配置，接著隱藏並恢復視窗。測試用 App 的識別碼為 `dev.agenticos.apple.local-desktop-smoke`。

在 Apple Silicon Mac 的 `apple-app` 目錄執行 `sh Scripts/web-snapshot-smoke.sh`，可核對完整及分段傳輸、CPU 與 Metal 像素、差異遮罩、靜止判斷、邊界及緩衝區保留。四頁測試涵蓋等寬等高與不同高度的視窗，也會占用共用暫存，核對其他頁面可獨立更新、釋放多餘配置，並逐一比對同步更新前後的畫格。登入圖形桌面後可加上 `--webkit`，以獨立的 WKWebView 載入本機頁面，經過實際通訊端還原畫面。測試會將視窗從 1920 × 1080 逐步縮至 960 × 704，核對每次穩定後的 CPU 和 Metal 快照配置量、畫格傳送數、基準內容、短暫隱藏時的差分更新、持續隱藏後的快取釋放，以及傳送途中隱藏再還原時的畫格完整性。

## 本機選配的 Linux ARM64 Chrome

Apple 版的桌面可在開啟 Chrome 時啟動同一環境專用的 X11 顯示服務。只使用客體內部的 Unix 通訊端，不對外開放 X11 或 RFB 的 TCP 連接埠。桌面直接連到顯示服務。每個環境都有獨立的 `Browser/home/browser/Profile`，瀏覽器不會自動繼承桌面的外接磁碟授權。這條路徑和內嵌網頁使用的 WKWebView 分開運作。

瀏覽器執行檔和相依庫須自行提供，請僅使用有權使用且已核對來源的精簡 ARM64 根目錄。需包含 `opt/google/chrome`、`usr/bin` 下的 Xtigervnc、xkbcomp、dash、sh、glibc 載入器及相依庫、XKB 資料、字型和精簡的系統帳號設定。連結請使用根目錄內的相對路徑。請勿使用含個人帳號或敏感資料的根目錄。

在 `apple-app` 下執行以下命令，再建置實機版。封裝工具拒絕覆蓋現有檔案。

```sh
mkdir -p .build
python3 Scripts/package-browser-runtime.py "$BROWSER_ROOT" .build/BrowserRuntime.tar.gz
```

封裝工具使用固定的 gzip 標頭時間與第 6 級壓縮。Mac 建置沿用 APK 解包工具所附的 `libzstd.1.dylib`，分塊打包選配的瀏覽器和 Mesa 驅動。內附的 `BrowserRuntime.tar.zst` 與 `mesa-runtime.tar.zst` 都使用單一 [Zstandard 資料流](https://github.com/meta/zstd/blob/v1.5.7/lib/zstd.h)及 512 KiB 滑動視窗，解壓時直接讀入 tar，不需要先寫出另一份未壓縮檔。若建置時沒有適用的函式庫或省下的空間不超過 4 KiB，沿用 gzip 流程。iPad 仍使用 gzip。來源檔案保持原狀，建置前不需要安裝其他壓縮工具。

建置時會逐塊比對原始內容，包含重用前次建置的封裝。第一次重新壓縮會增加建置時間。轉檔後的 `BrowserRuntime.sha256` 和 `mesa-runtime.sha256` 依序記錄內附檔案和原始檔案的 SHA-256，隨 App 簽署。安裝前核對內附檔案，原始摘要用於辨識已安裝版本。只改壓縮方式不會重建安裝目錄。舊瀏覽器封裝若沒有對照檔，仍以原檔摘要辨識。Mesa 也接受原版 gzip 的單摘要格式。

同一程序內重新開啟瀏覽器時，若裝置、檔案編號、長度、修改時間和狀態變更時間都未改變，可以沿用上次的封裝摘要。替換檔案或重新啟動 App 後會重新計算。可在 `apple-app` 目錄執行 `python3 -B Scripts/browser-archive-smoke.py` 和 `/usr/bin/python3 -B Scripts/runtime-archive-smoke.py /path/to/AgenticOS.app`，檢查舊版相容性、重建、解壓與損毀處理。

首次準備 Chrome 或 Mesa 時，會先核對 App 內的封裝。在支援寫入時複製的 APFS 上，桌面和瀏覽器可以共用同一版本的 Mesa 檔案區塊。同一工作區內以 UUID 命名的其他環境也可提供同版的 Chrome 與 Mesa。每份檔案仍各有自己的檔案編號，修改後只有改動的區塊需要另存。使用者的瀏覽器設定、帳號、暫存與額外檔案都不會帶到新環境。既有安裝不會自動重寫或刪除。

建置時，`Scripts/runtime_inventory.py` 從實際封裝產生 `BrowserRuntime.files` 和 `mesa-runtime.files`，和程式一起簽署。安裝時僅按清單建立目錄和連結。複製一般檔案時禁止跟隨來源連結，以 64 KiB 緩衝區分段核對複本的 SHA-256。整份核對完成後才將暫存目錄移到正式位置。找不到可用的完整副本、清單不符或磁碟不支援時，仍會從封裝解開，因此需預留完整安裝空間。

Chrome 會在完整視窗中開啟 `Browser/home/browser/index.html`。沒有這個檔案時會開啟空白頁。兩種情況都保留分頁列和網址列。為了讓第一個網頁先取得渲染程序，啟動時會停用工具列 WebUI 預載與網址列建議的 WebUI 版本。同時停用帶有背景頁的內建擴充功能，依賴這些元件的功能可能無法使用。Chrome 主程序沿用引擎預設的 64 MiB 位元碼快取，配置失敗時逐次減半重試。顯示服務與一般子程序各使用 16 MiB。Chrome 的 zygote 衍生程序各使用 32 MiB，以減少重複排版與繪圖時重新轉譯指令的次數。

Chrome 使用既有的 Linux 使用者空間相容層和沙箱。大型唯讀程式區段可由同一次工作階段的子程序共用。桌面仍由 Metal 呈現，Chrome 自身的 GPU 繪圖目前停用。外部網站、下載及長時間瀏覽仍需另行驗證。

Chrome 主程式中可共用且不可寫、至少 8 MiB 的獨立 ELF 載入區段，在支援檔案複製的 APFS 卷宗上會先建立私人快照。開啟後隨即移除暫存檔名，再用私人映射按需要讀取頁面。即使原始執行檔被覆蓋或截短，既有映射仍可讀取。區段外的頁首與頁尾保留零值。無法建立快照或區段需要額外零填頁時，會沿用匿名記憶體載入方式。工作階段結束即釋放快取，仍有映射的程序會持有資料到解除映射為止。

同一工作階段會為以唯讀描述符開啟的系統函式庫與 Chrome 內建資源保留最多 96 MiB 的檔案映像。映射長度至少 64 KiB，並以裝置、檔案編號、檔案長度、修改時間、狀態變更時間、偏移和映射長度識別。若長度至少為 1 MiB、偏移符合宿主配置單位且尾端補零不超過 256 KiB，會嘗試以已解除連結的 APFS 快照提供各自的私有映射。尾端補零只延伸快照。其餘情況使用匿名頁及 Darwin 的 `vm_copy`。快取滿時先釋放最久未使用的映像，瀏覽器關閉時全部清除，既有映射仍可繼續使用。無法複製時直接讀取檔案。`file-views-smoke.py` 會核對獨立寫入、檔尾補零、變更後重新載入、淘汰與回退行為。

瀏覽器程序透過 `/dev/shm` 共用暫存資料。只有客體內已解除連結的一般檔案，且初次建立映射的描述符可讀寫、大小與偏移均已通過檢查，才會直接使用 Darwin 的共享映射，省去 Python 建立檔案映射前的磁碟同步。各程序仍依自己的描述符權限存取。最後一個引用釋放前禁止截短檔案。原生映射不可用時沿用 Python 映射，一般檔案及外接磁碟仍走既有流程。

在 Mac 建置後可用以下命令測試。請將 `APP` 指向建置完成的 macOS App，並確定 Zig 已安裝。`--tabs` 會在獨立暫存環境執行 ARM64 Chrome，透過桌面使用的顯示連線驗證點擊、按鍵、開啟第二個分頁及切回第一頁後的畫面。省略此選項可只測試啟動、隔離及資料保留。

在 APFS 暫存區可驗證兩套環境的檔案、共享區塊、個別寫入、來源異常與完整解包。下列第一行需要已建好的 Linux ARM64 圖形測試程式，省略 `--mesa-elf` 即可跳過 GPU 讀回。第二行的 `--shared-runtime` 會在第二套環境禁止重新解包，實跑 Chrome 並核對設定隔離。

```sh
/usr/bin/python3 -B Scripts/runtime-sharing-smoke.py "$APP" --mesa-elf .build/mesa-metal/mesa-smoke
/usr/bin/python3 -B Scripts/browser-session-smoke.py --app "$APP" --shared-runtime --tabs --rounds 2 --full-frame
```

使用 `--tabs --rounds 6 --incremental` 可連續執行六輪點擊與按鍵，再測試分頁切換。測試端點先讀取一個像素，之後比照桌面送出 RFB 增量更新請求，等顯示服務通知顏色變化。省略 `--incremental` 和 `--full-frame` 時沿用每次取樣後等待 250 毫秒的方式，等待時間也計入結果。比較新舊版時請採用相同的取樣方式和輪數。

使用 `--tabs --full-frame` 時，測試端會接收 960 × 520 視窗的增量更新，依桌面順序協商 CopyRect、Hextile、RRE 與原始像素，並沿用桌面的 Hextile 和 RRE 解碼器。指定 `--full-frame raw` 可只協商原始像素。每次操作的 `AOS_RFB` 會記錄收到的矩形數、採用 Hextile 的矩形數、解碼後的像素位元組數及實際畫面訊息位元組數。兩者均包含重複更新的區域，訊息大小包含 RFB 標頭。

每筆 `AOS_COST` 以毫秒記錄兩次畫面標記之間的經過時間、宿主 CPU 時間，以及各程序在相容層內累計的 CPU 時間。macOS 另記錄整個測試程序至今的常駐記憶體峰值（MiB），首次顯示網頁時會列出各程序的位元碼快取容量（MiB）。這些容量是預留的空間，實際常駐量可能較小。宿主 CPU 數值已包含各程序的成本，請勿相加。比較時請分開看首次操作及後五輪的中位數、最大值。單像素模式量到顯示服務回傳取樣點為止。完整視窗模式量到包含目標顏色的畫面訊息解碼完成為止。兩者都不涵蓋桌面最後合成、實體螢幕更新或外部網站的網路延遲。

```sh
python3 -B Scripts/browser-session-smoke.py --app "$APP" --tabs --rounds 6 --incremental
python3 -B Scripts/browser-session-smoke.py --app "$APP" --tabs --rounds 6 --full-frame
```

以 `--gpu-probe` 在暫存環境切換測試程序的 Chrome 繪圖參數，保留沙箱及原本的 App 設定。兩種模式都會執行分頁互動與 WebGL 像素讀回，輸出 JSON。使用 `angle` 時須在 WebGL 或 WebGL 2 讀回指定的 RGBA。使用 `vulkan` 時停用 GL，要求 Vulkan 有繪圖指令。兩者都需要 MoltenVK 建立裝置、送出佇列工作且沒有 GPU 程序初始化失敗。回傳碼 0 代表通過，2 代表互動成功但未能證實硬體繪圖，1 代表測試程序失敗。診斷追蹤會影響時間，請分開測速。

```sh
python3 -B Scripts/browser-session-smoke.py --app "$APP" --tabs --full-frame --gpu-probe angle
python3 -B Scripts/browser-session-smoke.py --app "$APP" --tabs --full-frame --gpu-probe vulkan
```

`--app` 會一起載入指定 App 的 Python 模組、ARM64 引擎與瀏覽器封裝，並核對實際使用的動態函式庫。若要測試工作區的程式碼，可沿用封裝檔路徑作為位置參數，另設定 `LIBUNICORN_PATH` 和 `PYTHONPATH`。

## 顯示與效能診斷

Apple 晶片和 Linux ARM64 使用相同的指令集。目前 Apple 版透過 Unicorn TCI 把客體指令區塊轉成位元碼並直譯執行。已接到 Apple 原生函式或 Metal 的工作才走對應的加速路徑。例如，桌面由 Metal 呈現，並不表示 Chrome 內部的排版、JavaScript 和繪圖能直接交給 GPU。

產生指令區塊時，若範圍從頁首起算且只涵蓋一至兩頁，Apple 版依虛擬頁號查找位址轉譯快取（TLB）主表，再核對標籤。其他範圍仍沿用完整搜尋。兩條路徑都會檢查備用表。執行 `python3 -B Scripts/tlb-pages-smoke.py` 前應設定和上方 Chrome 測試相同的 `LIBUNICORN_PATH` 與 `PYTHONPATH`，並使用已套用補丁的新建置。測試會讓客體重寫指令，核對跨頁、頁尾與相同索引的快取一致性。

「設定 → 環境 → 解析度」預設為「自動」。macOS 和 iPadOS 會依桌面可用區域的實體像素設定 framebuffer，並在視窗尺寸變更後請支援的 AgenticOS 桌面重新配置 framebuffer、版面和輸入座標。較舊的桌面沿用啟動時的解析度。選取 4K、1440p、1080p 或 720p 後，下一次啟動的 Linux 桌面會維持所選的固定解析度，App 依視窗等比例縮放畫面。ARM64 與 X64 PC 使用 Linux framebuffer 回報的面板模式。iPad 的開機動畫及 Metal 輸出使用視窗所在螢幕的 `nativeScale`。

iPad 全螢幕會從中心等比例放大以填滿可用畫面。長寬比不同時，五指向內抓握即可顯示工具列並查看完整桌面。macOS 的「自動」模式也會在等待新解析度時沿用等比例填滿，調整完成後使用新的 Linux 畫面尺寸。

Mac 和 iPad App 都會將目前螢幕的更新率轉交給 `fbdev`，並由 Metal 呈現畫格。對仍以固定 30 Hz 排程的發行版，相容層會比對套件 ELF 和已驗證的排程指令，再依螢幕更新率排定對話光帶下一幀。符合寫入函式特徵的 ELF 也會使用 Apple CPU 的原生光帶像素寫入。兩項最佳化皆從已簽署的 App 提供，已安裝的 Linux ELF 保留原始內容。

光帶的亮線在 Apple Metal 與 PC Vulkan 路徑按面板像素取樣，以次像素混色減輕斜線與曲線的鋸齒。Apple CPU 在 Linux 端的遮罩緩衝區容量足夠時重建光帶遮罩，並保留 Linux 的視窗遮蔽。`native_orb_mask` 記錄遮罩重建耗時，`ipad_native_orb_blit` 的 `ribbon_frames` 記錄逐像素呈現的畫格數。 Apple App 的 Metal 著色器讓同一邏輯欄的像素共用光帶相位與色彩，每個面板像素仍以兩個子像素樣本混色。

需要重繪整個桌面時，符合發行版指令與記憶體範圍檢查的光帶遮罩填色由 Apple CPU 整列寫入。`native_bulk_memory operation=glow_fill` 記錄處理次數與位元組數。可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_GLOW_FILL=1` 只關閉這段加速，對照相同解析度及動畫時間的更新節奏。編譯器產生的跨列向量填色迴圈也能由 Apple CPU 批次執行。`vector_rows_0` 等計數器記錄各區段的呼叫次數與處理位元組數，可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` 一併關閉矩形與向量填色加速。

發行套件內的 `memcpy` 與 `memset` 通過指令特徵比對後，符合記憶體權限及區域範圍的大塊操作由 Apple CPU 執行。`desktop.log` 的 `native_bulk_memory` 記錄呼叫與位元組數。桌面等待觸控或鍵盤時會在輸入可用後喚醒，並遵守 Linux 的等待期限。Linux 直接寫入 Metal 的共享記憶體。每次 fbdev 翻頁時，GPU 比對像素並更新可用的顯示緩衝區，重複的畫面不會送交呈現。Metal 快照無法使用時，CPU 會接手。啟用桌面效能診斷後，`ipad_frame_snapshot` 記錄 GPU 快照次數、處理總耗時與提交及完成處理的 CPU 時間，`ipad_frame_transfer` 的 `bytes` 只計算 CPU 複製的位元組。 Linux 圖形工作程序的共享映射直接使用 Metal 緩衝區。客體可重複送件，直到最後一段映射解除。 `ipad_metal_transfer` 記錄配置數、共用次數及暫時綁定次數。

在已核對發行檔的 ARM64 桌面上，翻頁執行緒等待 Metal 完成快照期間，桌面的其他執行緒可以繼續工作。GPU 完成後透過可重複使用的通知描述符喚醒翻頁執行緒，並發布對應畫格。`ipad_frame_snapshot` 的 `async_calls` 記錄非同步快照數。設定 `AGENTICOS_SYNC_FRAME_SNAPSHOT=1` 可對照同步路徑。[Metal 的 CPU 與 GPU 同步](https://developer.apple.com/documentation/metal/synchronizing-cpu-and-gpu-work)

Apple 相容層在查詢客體根目錄內的路徑時，使用 Darwin 的 `O_NOFOLLOW_ANY` 檢查父目錄，再透過目錄描述符檢查最後一層。遇到符號連結、上層目錄參照或無法完成檢查時，沿用完整路徑解析和根目錄範圍驗證。每次查詢都重新檢查，外接磁碟仍由授權的目錄描述符處理。可從 `apple-app` 執行 `LIBUNICORN_PATH="$PWD/.build/unicorn-tci-mac" .build/linux-arm64-python/bin/python -B Scripts/guest-path-smoke.py` 核對連結替換、隔離及描述符釋放。

一般檔案的私有 `mmap` 會由 Darwin 直接讀入客體使用的匿名記憶體，供動態載入器映射共享函式庫。關閉檔案描述符後映射仍然有效，`fork()` 後保留父子程序的寫入隔離。相容層會對通過雜湊驗證的內建字型沿用原有載入流程。設定 `AGENTICOS_PROFILE_FILE_MAPPING=1` 可在 `desktop.log` 查看映射次數及讀取位元組數。加上 `AGENTICOS_COPIED_FILE_MAPPING=1` 可對照原有的緩衝區複製路徑。[映射測試](Guest/private-mmap-smoke.c)

符合發行版指令與記憶體範圍檢查的矩形填色，由 Apple CPU 批次寫入像素列。Linux 先完成裁切與反鋸齒資料更新。`native_bulk_memory operation=rectangle_fill` 記錄實際處理的填色範圍。可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` 執行相同的拖曳測試，比較關閉矩形與向量填色加速後的結果。

反鋸齒的單像素、四象限混色和狀態列填色通過發行版指令比對後，交給 Apple CPU 處理。Linux 負責裁切、圖層取色及邊緣索引的配置。`native_bulk_memory` 會記錄 `coverage_pixel`、`coverage_quadrants` 和 `status_fill` 的執行次數。使用 `TEST_RUNNER_AGENTICOS_INTERPRETED_DESKTOP_BLEND=1` 可關閉這三個路徑，用相同的拖曳測試比對。

ARM64 上的 NEON 會平行計算四個象限的覆蓋率與各色彩通道，保留原始的整數捨入。可將 App 內的 `LinuxUserland/OrbBlitter.json` 傳給[四象限測試](Scripts/coverage-quadrants-smoke.py)，逐像素核對發行版的 ARM64 指令結果。

字型繪製沿用 Linux 桌面的裁切和色序。通過指令與記憶體檢查的字型列，由 Apple CPU 的 NEON 指令一次混合八個像素。需要讀取底層圖層時，整列沿用桌面的取色流程。用 `TEST_RUNNER_AGENTICOS_INTERPRETED_GLYPH_ROW=1` 重跑拖曳測試，即可與原始路徑比較。`desktop.log` 的 `operation=glyph_row`、`operation=bold_glyph_row` 記錄實際處理的列數和涵蓋的位元組數。粗體筆畫重疊時，Apple CPU 依客體順序混色兩次，並保留每一步的捨入。需要更新邊緣圖磚或查詢影像圖層時由客體處理。

遇到首次出現的字形，通過發行版指令及記憶體檢查的輪廓由 Apple CPU 點陣化，Linux 繼續負責字型解析與快取。`desktop.log` 的 `operation=font_raster` 記錄執行次數。將 `AGENTICOS_INTERPRETED_FONT_RASTER` 設為 `1` 可用原有路徑比對。

對 App 隨附的 TrueType 字型，相容層會核對客體的字形索引、輪廓及複合字形的子輪廓，再將輪廓解析和點陣化一起交給 Apple CPU。`operation=font_bitmap` 記錄處理次數。使用 `AGENTICOS_INTERPRETED_FONT_BITMAP=1` 可比較只加速點陣化的結果。

圖示筆畫可由 Apple CPU 更新 Linux 的 8 × 8 覆蓋遮罩。圓角和圖示共用的反鋸齒索引可由 Apple CPU 查找，圖磚配置和更新仍由 Linux 處理。`desktop.log` 的 `operation=icon_stroke` 和 `operation=edge_slot` 記錄使用次數。兩項可分別用 `AGENTICOS_INTERPRETED_ICON_STROKE=1` 和 `AGENTICOS_INTERPRETED_EDGE_SLOT=1` 切回原有路徑。

已通過指令比對的主像素與四象限可以在同一次 Apple CPU 呼叫中混色。已有圖磚和紀錄容量足夠時使用此路徑，需要配置時按 Linux 的既有流程處理。`desktop.log` 的 `operation=coverage_tail` 記錄成功次數。使用 `AGENTICOS_INTERPRETED_COVERAGE_TAIL=1` 可單獨關閉合併路徑。

清除已配置的反鋸齒邊緣資料時，Apple CPU 可批次處理通過記憶體權限與範圍檢查的區塊。可在 `desktop.log` 查看 `operation=edge_clear`，並用 `TEST_RUNNER_AGENTICOS_INTERPRETED_EDGE_CLEAR=1` 比對解譯路徑。

初次切換傳統桌面或變更解析度時，Linux 會配置畫面歷史資料，並建立每列像素所引用的圖層索引。若 ARM64 套件包含 `layerRowEntry`，且函式指令、向量常數與可讀範圍通過檢查，Apple CPU 就能直接執行同一份索引計算。舊版套件或無法驗證的列沿用原有執行路徑。`desktop.log` 的 `native_layer_row` 會列出成功次數與回呼內耗時，這個數字不含進出相容層的成本。

指令與記憶體配置通過比對時，未使用外部圖層的桌面可在 Apple CPU 上執行畫面變更比對。尺寸、格式或圖層改變時，由 Linux 管理畫格記憶體。`native_damage` 記錄原生比對次數和處理時間。`testDesktopWindowDragging` 在實機拖動桌面視窗並擷取畫面，可用 `TEST_RUNNER_AGENTICOS_INTERPRETED_DAMAGE=1` 切換至解譯路徑做對照。拖曳樣本的畫格間隔包含 Linux 重繪、變更比對及觸控事件處理，可搭配 `present_ms` 和 `ipad_drawable_presented` 分辨每幀處理時間和實際上螢幕時間。 設定 `TEST_RUNNER_AGENTICOS_DRAG_REPETITIONS=10` 可在同一次實機測試連續來回拖曳十次。

`testConversationFramePacing` 會切到對話模式並擷取光帶畫面。關機後可從該環境的 `desktop.log` 讀取 `ipad_drawable_presented` 的實際上螢幕時間與 Metal 合成統計。`TEST_RUNNER_AGENTICOS_PACING_SECONDS=65` 可延長動畫量測至 65 秒。可用 `TEST_RUNNER_AGENTICOS_SOFTWARE_GRAPHICS=1` 重跑軟體合成基準。Linux 的既有圖形診斷仍用 `renderer=vulkan` 標示工作程序，實際後端由 `Apple Metal` 裝置名稱和 `ipad_metal_composition` 確認。

Mac 與 iPad 的 Metal 工作程序可將 Linux 送來的 2 至 4 個重繪區域合併為一次 GPU 派送。一般批次將每區切成 8 × 8 的執行緒群組，略過區域之間的空白。當整批至少有 8,192 個輸出像素，而且按像素連續排列可以減少至少四分之一的工作群組時，Metal 改用每組 64 個執行緒的線性派送。相鄰區域可共用同一工作群組，最後一組只派送剩餘像素。若線性管線不可用，仍可沿用方形群組。重疊的來源像素可共用，各區輸出仍獨立，無須額外建立整張桌面的紋理。光帶、主題特效或裝置不支援合併時，仍在同一個命令緩衝區逐區派送。若批次無法完成，Linux 會逐區重試。

在 `desktop.log` 查看 `mac_metal_batch` 或 `ipad_metal_batch`，其中 `batches` 是批次數，`regions` 是重繪區域總數，`shared` 是共用來源的批次數，`dispatches` 是批次實際派送總數。`linear` 統計採用線性派送的批次，`groups_saved` 是相對於方形派送少用的工作群組累計數。設 `AGENTICOS_METAL_SINGLE_TILE=1` 可比較逐區提交。可在 Mac 執行 [Metal 區域合成測試](Scripts/metal-regions-smoke.sh) 比對逐區與合併結果，另有 [Linux 批次像素測試](Guest/metal-batch-smoke.c)。

iPad 的 64 位元 TCI 解譯器以連續暫存器將參數傳給原生輔助函式，並保留呼叫後仍要使用的暫存器值。若連續載入常數後緊接著呼叫輔助函式或寫入記憶體，解譯器會合併處理這些指令。若呼叫的所有參數在轉譯時已知，解譯器會將它們對齊存入位元碼，供 Apple CPU 直接讀取。解譯器也直接扣除區塊的指令數，並在時間片用盡時精確續跑。Linux 系統呼叫會一次讀取呼叫編號與六個參數，繪圖回呼也重複使用各自的暫存器緩衝區。開發時可用安裝了 Unicorn Python 綁定的 macOS Python 執行測試，將 `LIBUNICORN_PATH` 指向相同原始碼建置的 macOS ARM64 TCI 函式庫目錄。測試會比對 SIMD 查表、減法回呼、跨時間片的運算結果，以及記憶體例外後的續跑位置。[原生函式呼叫測試](Scripts/tci-call-smoke.py)

ARM64 解譯器直接寫入符合 Linux 權限的普通資料頁。每次快速寫入都會核對現行區域與權限。跨頁、唯讀、可執行映射、快照與受監看的寫入則交由完整的記憶體處理流程。[資料頁測試](Scripts/tci-ram-smoke.py)

iPadOS 的 ARM64 執行層可以直接用 Apple 系統時鐘處理桌面常用的 `clock_gettime` 與 `gettimeofday`。可直接寫入的客體資料頁由原生程式填入。跨映射或需要額外處理的請求沿用相容層，唯讀輸出會依 Linux ABI 回報 `EFAULT`。設 `AGENTICOS_PROFILE_CLOCK=1` 可在 `desktop.log` 查看 `linux_native_clock` 的呼叫數。加上 `AGENTICOS_PYTHON_CLOCK=1` 可與 Python 路徑比較。[Linux 時鐘介面](https://man7.org/linux/man-pages/man2/clock_gettime.2.html) · [時鐘測試程式](Guest/clock-smoke.c)

iPad 繪圖回呼直接讀取目前的 ARM64 一般暫存器。原生記憶體操作每次核對 SCTLR_EL1 的位址轉譯與對齊設定，切換設定或還原執行狀態會立即生效。

64 位元解譯器可用一個內部操作執行條件選擇、帶符號及無符號位元欄位擷取，以及反相後的 AND 或 OR。這些整數運算由 Apple CPU 執行。 在 Apple ARM64 上，發行版解譯器透過唯讀跳躍表選取指令處理函式，並直接測試 32 與 64 位元暫存器是否為零。[ARM64 運算測試](Scripts/tci-alu-smoke.py)

對於會更新條件旗標的 ARM64 立即數與位移暫存器加減法，解譯器以單一內部操作更新結果與 NZCV。相鄰的 CPU 狀態存取也可合併執行，保留單步、分支與時間片的原始指令位置。

一般記憶體同一頁內對齊的 ARM64 成對讀寫可由 Apple CPU 一次處理。裝置記憶體、跨頁存取與快照沿用原有處理流程。 相鄰的成對指令若沿同一頁連續遞增或遞減，可共用一次記憶體檢查，每組最多八對。 [成對讀寫測試](Scripts/tci-pair-smoke.py)

連續寫入時依每個元素的寬度（4 或 8 位元組）檢查對齊，並用整批長度檢查是否超出頁面或記憶體映射。測試涵蓋每批 1、3、5、8 對，兩個方向與頁尾位置，並比對整頁內容，確認相鄰資料不變。

在 Mac M4 Pro 用 ARM64 解譯器執行同一個寫入迴圈，交錯量測新舊版七輪。每輪執行六批，每批 80,000 次，略過第一批後取 CPU 時間中位數。起始位址偏移 8 位元組時，連續八對 64 位元寫入每輪迴圈耗時中位數由 198.57 降至 15.86 奈秒。起始位址位於頁首時由 15.35 變為 15.59 奈秒。這項測量只涵蓋特定指令序列，無法推算 iPad 拖曳視窗的幀率。

Apple ARM64 版在轉譯時記錄每個指令區塊引用的全域暫存器。分析哪些值仍需保留時，直接定址的區塊只同步這份清單。間接定址可能在後續分析中引入其他暫存器，仍會掃描完整清單。這項調整影響首次轉譯及快取失效後的重建成本。

[暫存器測試](Scripts/tci-globals-smoke.py) 每輪比較 8,192 個短區塊與 2,048 個長區塊，分別計時首次執行及兩次快取重用。每次執行後都以獨立計算的結果核對 X0 到 X30。執行前請按下方離散記憶體映射測試設定 `PYTHONPATH` 與 `LIBUNICORN_PATH`，再執行 `python3 -B Scripts/tci-globals-smoke.py`。輸出的時間單位為 CPU 奈秒。

每個 Apple TCI 解譯器預設預留 64 MiB 的位元碼空間。位址空間不足時會縮小預設配置，若仍然失敗則回傳記憶體不足，App 可繼續執行。 [多執行個體測試](Scripts/tci-buffer-smoke.py)

### 事件查詢效能測試

客體同時等候管線、通訊端與 `eventfd` 或 `SOCK_SEQPACKET` 時，排程器會保留監看清單。只有宿主通知相關描述符、客體事件狀態或監看項目改變，或等待逾時，才重新檢查。其他仍須主動查詢的裝置沿用原本的檢查方式。瀏覽器寫入記憶體與設定寫入權限時，會依位址查找唯讀區間。資料用量上限也用相同方式排除共用頁。可用 `python3 Scripts/sparse-mapping-smoke.py` 驗證邊界、局部覆蓋和 fork 後的保護。

以 `python3 Scripts/event-poll-smoke.py` 檢查混合等待、跨程序喚醒、逾時、跨頁存取、權限變動和訊號遮罩。桌面經由標準輸出通知 App 已可互動，測試會驗證管線塞滿時停止回報可寫，讀端清空後原描述符和副本都能恢復傳送。若要比較兩版 App 的查詢成本，先在 `apple-app` 編譯一次測試程式，再用相同的 ELF 交錯測試兩版。測試使用暫存客體目錄，不會開啟既有環境。

```sh
zig cc -target aarch64-linux-musl -O2 -static Scripts/pselect-bench.c -o .build/pselect-bench.elf
python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app .build/pselect-bench.elf
```

`PSELECT_BENCH` 的 `ns_per_call` 是建立 192 段映射後，連續 4,000 次查詢已就緒描述符的平均經過時間。這項測試不包含網頁渲染或螢幕呈現。

### Agent 取樣調度

在活動監視器的「記憶體」頁查看 Agent 並行上限。終端機可用 `agenticos-monitor pressure --json`，本機 MCP 可呼叫 `system_pressure`。主機記憶體吃緊時，下一批獨立讀取會減少同時執行的項目，詳見[調度規則](../docs/agent-resource-dispatch.md)。

在 macOS 進入 `apple-app` 目錄，使用下節的 `PYTHONPATH` 與 `LIBUNICORN_PATH`。將 Linux ARM64 版 `agenticos` 與 `agenticos-monitor` 放在同一目錄，再執行 `python3 Scripts/agent-pressure-smoke.py /路徑/agenticos-monitor`。測試使用 Zig 建立四個等待回覆的工作，讀取主機快照，再模擬不同記憶體壓力以核對監視器和 MCP 回覆。

### 桌面與 Agent 整合回歸測試

在 Mac 上使用前述 ARM64 執行檔，設定好 `PYTHONPATH` 和 `LIBUNICORN_PATH`，從 `apple-app` 目錄執行下列指令。可用 `PYTHON` 指定載入 Unicorn 的 Python 直譯器。測試需要 Zig、Xcode、Metal 工具鏈與實體 GPU。安裝 FFmpeg 後會一併驗證影音檔案。

```sh
sh Scripts/desktop-agent-smoke.sh /路徑/ARM64執行檔目錄 /路徑/llama.xcframework
```

這組測試會逐一呼叫客體工具，再以模擬的記憶體壓力檢查長篇文字比對與短查詢的回覆順序，並在比對途中解除壓力，驗證排隊工作可以提前執行。測試以模擬的 Responses 服務驗證對話往返，再檢查資源調度、桌面輸入、Widget、Metal 桌布與內嵌播放器。某項失敗時仍會繼續檢查其他項目，結束時回傳非零狀態。第三個參數可指定外接磁碟的可寫入目錄，例如 `/Volumes/extSSD`，以 FFmpeg 產生五分鐘 MP3 並原速播放，完成後清除測試檔案。

### 本機推論回歸測試

原生 GGUF 推論會依記憶體壓力、溫度與低耗電模式調整每次送入的工作量。記憶體警告時閒置權重立即釋放，使用中的權重等最後一項工作結束再釋放。已儲存的對話會保留。詳細門檻見[本機推論調度](../docs/agent-resource-dispatch.md#apple-app-本機推論)。

在 macOS 使用已解析的專案依賴執行 `sh Scripts/inference-budget-smoke.sh /絕對路徑/llama.xcframework`。測試會核對原有溫度、低耗電與閒置策略，以及記憶體警告、微批次和多項工作交錯使用權重的行為，並以 iOS SDK 型別檢查推論程式碼。這項測試不會下載或執行模型。

### 離散記憶體映射測試

Apple 版執行層會先檢查記憶體區段是否各自獨立。符合條件時批次排序，遇到重疊、巢狀或需要裁切的區段時，依原有優先順序處理。Linux 程式在同一段保留空間內呼叫 `mprotect` 時，相容層只切分該保留區。跨區要求仍會核對整個範圍和權限。

ARM64 直譯器依內部 RAM 位址排列區段。第一次釋放前直接從尾端配置，之後單次走訪串列尋找可用的最小空隙。快照還原時，先清除各區段在快照之後寫入的副本，再移除新區段，避免重建的位址表引用已釋放的頁面。寫入時複製所使用的容器保留原始的客體位址與權限。

`memory-regions-smoke.py` 會分四批重建 128、512、1,024 個不等長區段，核對每個區段的首尾內容，並測試快照還原與重疊映射。重建計時包含區段配置、解除、初始化及新頁檢查，不含每批結束後的全表內容核對。`descriptor-rights-smoke.py` 會檢查跨程序傳遞描述符、偏移映射、關閉描述符後的存取，以及最後一個映射釋放後的清理。

Apple ARM64 相容層在程序結束時，先將所有子區段移出位址空間，再一次更新映射表，最後依原本的順序釋放各區段。程序執行期間的單次解除映射仍立即生效。`memory-regions-smoke.py` 會以 0、1、128、512、1,024 個區段各測五次，列出關閉引擎的 CPU 奈秒數，並核對另一個引擎仍可讀取共用頁面。這段時間不含建立映射、瀏覽器繪圖或分頁切換。

在 `apple-app` 執行以下指令時，請將 `app` 設為要測量的 Mac App 路徑。比較不同版本時，分別指定各自的動態函式庫，避免載入同一個本機引擎。

```sh
app=/path/to/AgenticOS.app
export PYTHONPATH="$app/Contents/Resources/Arm64Userland"
export LIBUNICORN_PATH="$PYTHONPATH/unicorn/lib"
python3 Scripts/memory-regions-smoke.py
python3 Scripts/descriptor-rights-smoke.py
python3 Scripts/file-views-smoke.py
zig cc -target aarch64-linux-musl -O2 -static Scripts/region-map-bench.c -o .build/region-map-bench.elf
python3 Scripts/mesa-smoke.py "$app" .build/region-map-bench.elf
```

測試用 ARM64 指令驗證讀寫、唯讀保護、映射空洞及重新配置後的初始值。`AOS_MAP` 的 `ns` 是在已保留的空間內啟用並首次存取 1,024 頁的總經過時間。三輪共用同一程序，每輪結束後解除映射。比較時應保留各輪數據和中位數，並另外量測應用程式的互動延遲。

### ARM64 動態函式庫的記憶體操作

相容層會在私有、可讀且可執行的 `libc.so.6` 映射中搜尋已核對的 AArch64 複製、填值與比對函式。入口特徵只用於搜尋，完整指令的 SHA-256 必須相符才會註冊。子程序繼承映射時會重新比對指令。原生引擎在每次呼叫前再檢查程式碼、範圍和權限。複製與填值至少需要 256 位元組。跨映射、重疊複製或不支援的函式仍由原路徑處理。

`memcmp` 的長區塊入口適用於至少 160 位元組且前 16 位元組相同的資料。Apple CPU 比對剩餘內容，依原函式回傳完全一致的 32 位元結果。`native_bulk_memory operation=memcmp` 的位元組數不含前 16 位元組。快照、讀寫追蹤、指令變更、區段界線與權限不符時沿用直譯。撤銷讀取權限時會清除位址轉譯快取，不可讀頁在重新填入快取後仍須逐次檢查權限。`tci-ram-smoke.py` 驗證撤銷、重試與恢復讀取。

在 `apple-app` 使用前節的 Mac App 和 `LIBUNICORN_PATH`，將 `libc` 設為待驗證的 ARM64 glibc 檔案路徑，再執行下列測試。此測試要求三種函式都符合已核對的實作。

```sh
PYTHONPATH="$app/Contents/Resources/Arm64Userland" python3 -B Scripts/libc-bulk-smoke.py "$libc"
```

測試會比對原始指令及加速結果，涵蓋未對齊、區段邊界、重疊、指令變更及唯讀頁。可設定 `AGENTICOS_INTERPRETED_MEMORY=1` 停用批次記憶體加速，以便診斷。

### ARM64 子程序的系統呼叫過濾

Apple 相容層只快取由架構與系統呼叫編號即可確定的 seccomp 結果。執行緒切換到不同的過濾鏈時會清空快取。涉及參數或指令位址的規則仍逐次判定。每個程序最多快取 512 個編號。

使用含有相同相容層的 Mac App，沿用上節的 `app` 和 `LIBUNICORN_PATH`，在 `apple-app` 執行下列測試。

```sh
PYTHONPATH="$app/Contents/Resources/Arm64Userland" python3 -B Scripts/seccomp-smoke.py
zig cc -target aarch64-linux-musl -O2 -static -Wall -Wextra -Werror Scripts/seccomp-clock-bench.c -o .build/seccomp-clock-bench.elf
python3 -B Scripts/mesa-smoke.py "$app" .build/seccomp-clock-bench.elf
```

`AOS_RULE` 依序列出模式、輪次、呼叫次數和總經過奈秒。模式 0 測固定規則，模式 1 新增依時鐘參數拒絕的規則，驗證先前的允許結果不會沿用。測試只涵蓋子程序的系統呼叫，Chrome 互動延遲需另外量測。

## Linux 圖形 API 與 Metal

ARM64 glibc 程式可透過標準 Linux Vulkan loader 載入 Mesa Venus。App 在同一程序解碼 Vulkan 指令，由 MoltenVK 送到 Metal。EGL 可建立離屏 pbuffer，桌面 OpenGL 由 Mesa Zink 轉為 Vulkan。客體與 GPU 的可見緩衝區透過共享記憶體交換。既有桌面合成器仍使用自己的 Metal 管線。

Venus 的 GPU 完成通知會透過原生管線喚醒 Linux 排程器。等待 GPU 的客體執行緒可以用 `poll` 休眠，期間其他客體執行緒可繼續執行。完成順序按各 GPU 佇列分開追蹤。`AGENTICOS_PROFILE_VENUS_FENCES=1` 會在 `desktop.log` 記錄提交數、完成數及等待回收的峰值。可用 `AGENTICOS_SYNC_VENUS_FENCES=1` 比對逐筆等待。編譯下方 Mesa 煙霧測試時加上 `-DAGENTICOS_VENUS_FENCE_SMOKE -rdynamic`，可在同一 Linux Vulkan 工作階段送出八筆 GPU 完成標記，驗證等任一筆、等全部以及逾時。[Mesa Venus](https://docs.mesa3d.org/drivers/venus.html)

準備腳本需要 CMake、Ninja、Zig、`pkg-config` 及可建立虛擬環境的 Python 3。已有執行層的開發環境可在 `apple-app` 執行 `sh Scripts/prepare-mesa-metal.sh macosx` 或 `sh Scripts/prepare-mesa-metal.sh iphoneos`。腳本核對鎖定的相依套件及 Mesa 原始碼雜湊，再交叉編譯並打包 Linux ARM64 Venus 驅動。Linux 環境首次使用新版時會把函式庫解開到該環境。

使用 ARM64 Linux glibc 工具鏈及 EGL、GL、Vulkan 開發套件編譯 `Guest/mesa-smoke.c`，連結 `-lEGL -lGL -lvulkan`。在 Mac 使用 `python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app /path/to/mesa-smoke` 測試。iPad 實機測試先將 ELF 複製到 App 容器的 `tmp/agenticos-mesa-smoke.elf`，再以 `TEST_RUNNER_AGENTICOS_MESA_SMOKE=1` 執行 `testDesktopWindowDragging`。檢查 `desktop.log` 的 GPU 名稱、讀回結果及 `mesa_smoke status=0`。

若要測試 OpenGL ES，編譯同一檔案時加上 `-DAGENTICOS_MESA_GLES_SMOKE=2` 或 `=3`，改連結 `-lEGL -lGLESv2 -lvulkan`。測試會列出兩個版本符合 RGBA8 離屏需求的 EGL 設定數。所選版本沒有相符設定時會回傳 3。成功時應同時看到 Apple GPU 名稱、`OpenGL ES GPU readback 16/16` 和 `GLSL ES GPU readback 16/16`。`GPU_CAPS` 分別列出 `provokingVertexExt` 和 `provokingVertexLast`，用來辨識驅動是否公開擴充並提供對應功能。Chrome 的 ANGLE 還須另外驗證瀏覽器繪圖環境和網頁內容。

EGL pbuffer、OpenGL 與 Vulkan 的離屏繪圖均已驗證。ARM64 Vulkan 程式可用標準 `VK_KHR_display` 列舉 AgenticOS 面板，再透過 `VK_KHR_swapchain` 全螢幕呈現。Mesa 等待 Vulkan 佇列完成後，將 GPU 複製到 Venus 共享緩衝區的畫格交給既有 fbdev 呈現路徑。使用 ARM64 glibc 工具鏈編譯 [Vulkan 顯示測試](Guest/vulkan-display-smoke.c) 並連結 `-lvulkan`，可將四色畫格呈現到面板。X11、Wayland 與 musl 版 Mesa 的呈現仍待整合。Zink 在這組後端回報缺少邏輯運算、自訂邊框色及深度裁切控制，使用這些功能的程式可能有繪圖差異。

Vulkan 客體也可透過專案的 `AGENTICOS_FBIO_PRESENT` ioctl 顯示全螢幕畫面。程式先把 XRGB8888 像素寫入已映射的 Venus 緩衝區並等待 Vulkan 佇列完成，再提交指標、解析度與列距。macOS 與 iPadOS 的 Metal 快照均直接讀取同一份共享記憶體並更新顯示緩衝區。呼叫返回後可重用來源緩衝區。介面宣告在 [agenticos-fb-present.h](Guest/agenticos-fb-present.h)，可用 [四色情境測試](Guest/vulkan-present-smoke.c) 驗證實體解析度、非緊密列距與非零偏移。iPad 的 `desktop.log` 會記錄 `ipad_venus_frames`，設定 `AGENTICOS_PROFILE_DESKTOP=1` 可查看實際呈現的序號。[Metal 共享緩衝區](https://developer.apple.com/documentation/metal/mtldevice/makebuffer%28bytesnocopy%3Alength%3Aoptions%3Adeallocator%3A%29)

使用 ARM64 glibc 工具鏈編譯 `Guest/vulkan-present-smoke.c` 並連結 `-lvulkan`。在客體執行測試程式時加上 `--paced`，會按 60 Hz 提交 120 張畫格。iPad 可從 `ipad_drawable_presented` 的時間戳計算實際更新率。

iPad 的 Vulkan FIFO 交換鏈會按螢幕更新週期排程，最多同時保留兩張待呈現畫格。Metal 確認實際上屏後，相容層喚醒等候緩衝區的 Linux 執行緒。`vulkan-display-smoke --burst` 會連續提交 120 張含相鄰重複內容的畫格。啟用 `AGENTICOS_PROFILE_DESKTOP=1` 後，可從 `desktop.log` 的 `ipad_drawable_presented` 量測上屏間隔。[Vulkan FIFO 呈現規格](https://github.com/KhronosGroup/Vulkan-Docs/blob/main/chapters/VK_KHR_surface/wsi.adoc)

## macOS Smoke 測試

`clipboard-pause-a` 階段在隔離的 ARM64 桌面以鍵盤開啟剪貼簿記錄。核對啟用、手動暫停、切換至 15 分鐘、關閉再開啟和恢復後的畫格。測試不複製或讀取主機的剪貼簿文字。使用者也可從桌面終端機執行[剪貼簿記錄指令與 MCP 工具](../docs/clipboard-merge.md#暫停新增記錄)。

原生桌面與顯示監測測試（`native-desktop-smoke.py` 和 `display-monitor-smoke.py`）成功後自動移除本次測試解開的 `Environments/*/linux-root`。診斷日誌、截圖、JSON 報告與安裝清單會保留。失敗時會留下完整測試環境。需要在測試成功後重用這些安裝時，請加上 `--keep-environment`。

Linux 桌面測試會在隔離的測試目錄中驗證並安裝兩套 ARM64 AgenticOS APK，核對原始桌面 ELF 的 SHA-256。測試用 AppKit 滑鼠事件操作桌面，按 F9 開啟主控台，輸入指令後按 Return，在兩套環境的同一路徑寫入不同資料。關閉 App 後分別再啟動兩套環境，確認內容保留並能返回啟動選單。JSON 結果和 Metal 畫格存放於 `.build/native-smoke/`。若操作失敗，請查看報告中的階段和對應的 `*-failure.png`。

```sh
python3 Scripts/native-desktop-smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

在 Apple Silicon 上，客體透過 `MADV_DONTNEED` 清除私有匿名記憶體時，相容層用 `vm_copy` 將至少三個完整且可寫的宿主頁換成未觸碰的匿名頁。兩端未對齊的部分、小範圍或無法取得直接存取權的區段由引擎清零。`mincore` 依宿主頁的常駐位元回報可讀取的私有頁，共用同一宿主頁的客體頁會一起計入。畫布測試的第四欄為實際回收位元組數，可與第三欄的畫布大小比較。

在 `apple-app` 目錄執行以下測試。需先建置 Mac 版並備妥 Zig。原生 Linux 測試保留客體頁大小的預設值，只有在 Mac 相容層才傳入宿主頁大小。

```sh
(
  set -eu
  app="$PWD/.build/mac-arm64/Build/Products/Release/AgenticOS.app"
  runtime="$app/Contents/Resources/Arm64Userland"
  export PYTHONPATH="$runtime" LIBUNICORN_PATH="$runtime/unicorn/lib"
  /usr/bin/python3 -B Scripts/sparse-mapping-smoke.py
  /usr/bin/python3 -B Scripts/rootfs-links-smoke.py
  /usr/bin/python3 -B Scripts/event-poll-smoke.py
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT
  zig cc -target aarch64-linux-musl -static -std=c11 -O2 -fno-builtin -Wall -Wextra -Werror \
    -DIDLE_HOST_PAGE_BYTES="$(/usr/bin/python3 -c 'import mmap; print(mmap.PAGESIZE)')" \
    ../tests/idle_canvas_smoke.c -o "$work/idle-canvas"
  /usr/bin/python3 -B Scripts/mesa-smoke.py "$app" "$work/idle-canvas"
)
```

共用對話流程另有 smoke 測試。它讓模型自動呼叫 Linux 工具，取得客體輸出並回答，再重開 App 核對訊息內容、順序和 ID。

```sh
python3 Scripts/smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app \
  --base-url http://127.0.0.1:8080/v1 --model qwen3-local
```

在上面的指令加上 `--stream` 可檢查串流預覽。要離線重現服務中斷與資料不一致的情況，可將 `APP` 指向識別碼為 `dev.agenticos.apple.local-desktop-smoke` 的 Mac Debug App，在 `apple-app` 目錄執行下列測試。測試服務只監聽本機，送出部分文字後會等 App 回報預覽再繼續，並核對取消、工具執行、一般 JSON 回覆及重新啟動後的歷史紀錄。另以 429、503、串流錯誤等情境核對等待指示、取消與不可重送的條件。測試使用暫存目錄，結束後會自動移除。

```sh
python3 -B Scripts/responses-stream-smoke.py --app "$APP"
```

模型清單和回覆以網路區塊接收，串流只累積當前事件的資料欄。心跳、註解和未知欄位也計入 8 MiB 上限。收到完整的完成事件後即可結束，不必等待斷線。主執行緒繁忙時最多保留兩則待處理的預覽或結果。清單仍限制為 2 MiB，HTTP 429 的錯誤內容限制為 64 KiB。這些回覆不另存入 URL 快取。相容性測試參考 [LocalAI 的 Open Responses 實作](https://github.com/mudler/LocalAI/blob/master/core/http/endpoints/openresponses/responses.go)及 [Codex 的 Responses 事件處理](https://github.com/openai/codex/blob/main/codex-rs/codex-api/src/sse/responses.rs)。

在 Mac 的 `apple-app` 目錄可用下列指令重現量測。先讓 Xcode 解析專案的 llama 套件。省略 `--before` 只測目前版本。輸出路徑須為新檔案。兩個版本使用同一份 Swift 測試程式及相同的 llama.framework。請將其他效能測試和 Mac App 啟動測試分開執行。

```sh
python3 -B Scripts/responses-profile.py "$TMPDIR/模型通訊-$$.csv" --rounds 25 --before "$OLD_APPLE_APP"
```

`OLD_APPLE_APP` 指向對照版的 `apple-app` 目錄。測試使用本機回環服務和合成資料，每種情境先暖機，再交替執行兩版，核對輸出摘要。耗時計入收發、解碼及處理，程序峰值與指令數來自 `/usr/bin/time -l`，含程序啟動與輸出核對。這些數字不包括實際推論、模型權重或視窗繪製。

前面的 `Scripts/smoke.py` 需連接支援 Responses API 及工具呼叫的模型服務。若服務需要驗證，可將金鑰設為 `AGENTICOS_SMOKE_KEY` 環境變數。本機驗證使用 llama.cpp 和 Qwen3 0.6B，模型服務獨立於 App。[llama.cpp 伺服器文件](https://github.com/ggml-org/llama.cpp/tree/master/tools/server) · [Qwen3 0.6B](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF)

## macOS 介面測試

這個測試透過視窗填寫模型設定、輸入訊息、送出，並檢查重新開啟視窗後的工具輸出與回覆。使用測試專用的 App 識別碼和資料夾。測試需使用無金鑰的本機 Responses API。

```sh
TEST_RUNNER_AGENTICOS_UI_TEST_BASE_URL=http://127.0.0.1:8080/v1 \
TEST_RUNNER_AGENTICOS_UI_TEST_MODEL=qwen3-local \
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-ui \
  -parallel-testing-enabled NO ARCHS=arm64 CODE_SIGN_IDENTITY=- \
  AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.uitesthost test
```

### 本機時段投票

在「本機工具」的「辦公與表格」選擇「時段投票」，每行輸入一個候選時段。每位成員依時段順序填寫回覆，例如 `Y?N-` 代表可以、待定、不能、未回覆。從試算表貼上時，依序提供姓名、回覆與選填的必到欄（true 或 false），用 Tab 分隔，不含標題列。可先按「套用範例」查看推薦結果。工具只在本機計算，[CLI 與 MCP 使用說明](../apps/meeting-poll/README.md)列出完整格式與排序規則。

### 推論報表與相對效能門檻

在「本機工具」的「Agent 與分析」開啟「推論報表」。可貼上基準測速 JSON，再填本次工作負載、輸出上限與各筆測速。未設門檻時，比較表列出基準、本次與百分比變化。設定任一門檻後，表格改列實測值、門檻與判定。相對門檻的負值表示改善，破折號表示缺少可比較的量測。可按「複製 MCP 呼叫」讓 Agent 重算相同資料。完整格式與自動化範例見[推論效能報表](../apps/inference-report/README.md)。

### 本機排程試算

從「本機工具」的「系統與網路」開啟「排程預覽」。輸入五欄 cron 規則或從「常用規則」選擇範本。預設以本機現在的鐘面時間為起點，往後查詢 8 筆。可改為往前，每頁 1 至 32 筆。起點本身不計入，下一頁從本頁最後一筆繼續。改動條件會清除翻頁紀錄。

| 操作 | 本機 MCP | 用途 |
|---|---|---|
| 排程預覽 | `cron_preview` | 列出一條規則的啟動時刻 |
| 同時啟動 | `cron_overlap` | 找出兩條規則在同一分鐘啟動的時刻 |
| 執行重疊 | `cron_windows` | 各指定 1 至 1440 分鐘，列出兩個啟動時刻、重疊起點與重疊分鐘 |

例如排程 A 用 `55 23 * * *` 持續 15 分鐘，排程 B 用 `0 0 * * *` 持續 20 分鐘。兩者不會同時啟動，但每天午夜會重疊 10 分鐘。模式切換會保留共用欄位，「複製 MCP 呼叫」只帶入目前模式需要的參數。「複製本頁」可直接貼到試算表。

這些工具只推算時間，不建立、讀取或執行系統工作，也不調整夏令時間。詳細規則與命令列範例見[排程預覽](../apps/cron-preview/README.md)。

### 收支、預算、帳齡與對帳

Mac 的「本機工具」中，從「辦公與表格」選擇報表。每次使用同一幣別，不含標題列。從試算表複製時選 TSV，貼上逗號分隔資料時選 CSV。日期請用 YYYY-MM-DD，金額最多兩位小數。按「套用範例」可先查看欄位順序。

| 工具 | 每列輸入 | 本機 MCP |
|---|---|---|
| [收支報表](../apps/reports/README.md) | 日期、分類、金額、選填備註。收入填正值，支出填負值。可按分類或月份彙整，起訖日期含當日 | `cashflow_report` |
| [預算執行](../apps/budget/README.md) | 項目、預算、實支、選填已承諾未付。使用率包含已承諾未付金額，零預算時以破折號表示 | `budget_report` |
| [帳齡分析](../apps/aging/README.md) | 往來對象、單號、到期日、原額、選填已結清額。填寫基準日期後可依對象或單號查看，當日到期仍屬未逾期 | `aging_report` |
| [雙表對帳](../apps/reconcile/README.md) | 帳本、對帳單分別貼入單號與金額。兩邊採同一正負方向，差額為帳本減對帳單 | `reconcile_report` |

「查看單號明細」可追查本頁單號在兩張表中的列號。列號從 1 起算，破折號代表該側未配對。「總額相同但明細不同」代表逐筆配對仍有差異，例如兩筆 60 和 40 對上一筆 100。「回到全部單號」會清除單號與狀態篩選。

預算、帳齡與對帳的摘要涵蓋全表。帳齡長條顯示各區間未結清額占全表未結清額的比例。每頁預設 20 筆，最多 50 筆。可複製明細到試算表，或用「複製 MCP 呼叫」取得含輸入資料的完整本機請求。

### 在 Mac 檢查 Agent 輸出

開啟「本機工具」的「Agent 與分析」。這兩種工具會在本機核對已取得的輸出，不會啟動模型或執行待測工具。可按「套用範例」試用。若需把相同資料交給 Agent，按「複製 MCP 呼叫」會連同測試資料一起複製。

- **結構化輸出檢查**（`output_check`）可直接指定 JSON Schema，或用每行一份 JSON 的參考樣本推導規格。待驗值可以是物件、陣列、字串、數字、布林值或 null。按「查看推導規格」檢視草稿，再用「套用推導規格」切換到可編輯的規格。推導只反映參考樣本的結構，請核對所需限制。規格包含欄位名稱，分享前請先確認。結果表的 `""` 表示根節點，最多列出前 32 個問題。
- **Agent 回歸測試**（`output_eval`）按案例 ID 配對本次與基準輸出。輸出齊全才可用「本次輸出設為基準」，此操作會替換表單中的基準。案例狀態可選退步、修復或持續未通過，點選原因可進一步縮小範圍。修復案例以基準失敗原因篩選。摘要通過率依全部案例計算。每次列出每個案例在兩版各自的第一個失敗條件，`case 1 [2]` 代表個別案例的第一條條件在陣列第二項失敗。介面從 1 起算，原始 JSON 的索引從 0 起算。

完整格式、支援的規格關鍵字與 CLI 範例見[結構化輸出檢查](../apps/output-check/README.md)及[Agent 回歸測試](../apps/output-eval/README.md)。

### 環境設定比對

按 ⇧⌘K，在「本機工具」的「文字與開發」選擇「環境設定比對」。輸入基準和目標兩份設定，選「待檢查」可查看差異、重複和目標空值。點「複製 MCP 範例」只會複製內建示範資料。報表不帶設定值，輸入欄和送往工具的請求仍含明文。

Mac App 執行檔也支援 `--env-compare --files .env.example .env`、`--local-tool env_compare` 和 `--mcp --allow env_compare`。檔案比對只開放給明確指定路徑的命令列。詳見[環境設定比對](../apps/env-compare/README.md)。


### Mac 重複檔案

按 ⇧⌘K 開啟「本機工具」，在「檔案容量分布」選「重複檔案」，選取要檢查的資料夾。每頁最多 16 組，翻頁時會重新掃描資料夾。「複製 JSON」包含本頁的相對路徑，「複製摘要」只包含統計及掃描狀態。掃描器不會刪除檔案。重複容量依檔案長度計算，實際可釋放的磁碟空間可能較少。詳見[掃描限制與命令列用法](../docs/directory-storage.md)。

預設按「重複容量」排序。想找出占用額外磁碟區塊的複本，可切換到「額外獨占」再按「開始掃描」。例如三份 1 MiB 檔案中有兩份完全共享區塊，第三份單獨配置，重複容量為 2 MiB，額外獨占為 1 MiB。共享數字在每份檔案分別計入，無法判定的區塊不當成獨占。各組都假設至少保留一份。快照及檔案系統配置會影響實際可釋放量。

命令列可執行 `"$bin" --storage-report --duplicates "$HOME/Downloads" --private --summary`。省略 `--summary` 會顯示相對路徑和個別檔案的配置。詳見[額外獨占空間](../docs/directory-storage.md#額外獨占空間)。

### Mac 檔案容量分布

按 ⇧⌘K 開啟「本機工具」，在「系統與網路」選「檔案容量分布」。按「選取資料夾」匯入一般檔案的相對路徑與邏輯大小。掃描會略過符號連結，不讀取檔案內容。硬連結依路徑逐筆計算，合計可能與磁碟實際占用量不同。也可以直接貼上無標題列的 TSV 或 CSV，每列依序填寫位元組數與路徑。

在「分組方式」選「檔案類別」，可以按類別名稱查看檔案排行，再按「回類別總覽」比較各類別。操作參考 [Mac 的儲存空間設定](https://support.apple.com/zh-tw/guide/mac-help/mchl3d437fbc/27/mac/27)，類別依 AgenticOS 的副檔名規則判斷。將「類別篩選」和單檔大小搭配使用，能找出大型影片或模型權重。比較兩份清單時，點已移除的類別也能查到原本的檔案。詳見[類別代碼與 MCP 範例](../apps/reports/README.md#找出占用空間最多的檔案類別)。

「逐層瀏覽」可點選資料夾進入下一層。瀏覽與篩選都沿用已匯入的清單，若檔案有異動，請重新選取資料夾。可改按副檔名、直屬資料夾分組或查看檔案排行。單檔大小可填 `>=10MiB` 或 `1KB..2MiB`。長條以目前範圍通過篩選的全部位元組為分母，跨頁維持相同比例。「複製表格」保留本頁的整數位元組。

產生報表後按「設為基準」，再次選取同一資料夾或貼上新清單，即可查看容量增減。前後可選不同的資料格式。按「還原清單」能取回基準，已有新資料時按「移除基準」會保留新清單。比較時長條表示變化幅度，前後兩次容量差絕對值最大的項目會顯示滿格。掃描失敗會保留原本表單。關閉視窗前若需保存清單，可使用下方的命令列。

每份清單最多 4096 筆，兩份合計的 JSON 請求上限 64 KiB，單次匯入時預留 1 KiB 給篩選和分頁。超出時可改選子目錄，或直接在終端機使用 App 的唯讀掃描指令。以下沿用「Mac 本機工具」的 `bin` 設定。

```sh
"$bin" --storage-report --directory "$HOME/Downloads" category
"$bin" --storage-report --directory "$HOME/Downloads" file --category video --size '>=10MiB'
"$bin" --storage-report --directory "$HOME/Downloads" tree --size '>=10MiB'
"$bin" --storage-report --inventory "$HOME/Downloads"
```

前三行直接彙總目錄並回報略過的筆數。第四行輸出可供本機工具使用的清單。MCP 的 `storage_report` 只接受清單計算，將清單 JSON 編碼成字串放入 `request` 即可。「複製 MCP 呼叫」會包含完整清單，分享前請確認相對路徑是否適合揭露。

要保留兩次掃描的比較基準，請將輸出放在目標目錄以外。比較前後兩個現有資料夾時，可將第二行的 `-` 換成基準目錄，並去掉輸入重導。完整欄位和限制見[容量變化說明](../apps/reports/README.md#比較兩次清單的容量變化)。

```sh
"$bin" --storage-report --inventory "$HOME/Downloads" > "$HOME/Downloads-baseline.json"
"$bin" --storage-report --compare - "$HOME/Downloads" tree < "$HOME/Downloads-baseline.json"
```

### 磁碟空間分析

按 ⇧⌘K 開啟「本機工具」，在「系統與網路」選「檔案容量分布」，按「磁碟空間分析」後選取資料夾。視窗列出第一層項目，資料夾數字包含其下所有一般檔案。點資料夾可往下看，點檔案可在 Finder 顯示。掃描只讀取檔案屬性，可隨時停止。

- 「磁碟占用」按檔案系統已配置的區塊排序。
- 「檔案大小」按檔案的邏輯長度排序。
- 「大小差距」依兩欄差值的絕對值排序，適合找出稀疏磁碟映像或大量小檔案。長條以本頁最大值為準。
- 在支援的磁碟上，選「獨占」或「共享」會改為比較這兩種配置。兩份 2 MiB 的完整 APFS 複本，若仍共享所有區塊，每份會顯示 0 B 獨占及 2 MiB 共享。摘要按檔案相加，會顯示 4 MiB 共享。改寫其中一份後，重新掃描可看到已分開配置的部分。
- 遇到不支援的檔案系統或屬性不完整，畫面會列出未判定的檔案數與容量。破折號表示該欄沒有足夠資料，`≥` 表示只確認了部分用量。快照、其他硬連結和檔案系統的處理方式都會影響可釋放的容量。

直接掃描最多接受十萬個項目，無須先匯入文字清單。每頁 32 筆，切換排序、範圍或頁碼會重新讀取。Mac 會批次讀取目前這一層的一般檔案屬性。磁碟不支援時會改用逐筆讀取，深入子目錄時也保留逐筆檢查。翻到後段時，掃描程式會從排名尾端保留候選，減少暫存檔名。硬連結只算一次。「複製 JSON」只帶出當前範圍的摘要、分頁資訊、相對子目錄和本頁名稱，分享前請檢查檔名。

```sh
"$bin" --storage-report --footprint "$HOME/Downloads" --sort difference --limit 16
"$bin" --storage-report --footprint "$HOME/Downloads" --scope "封存" --sort allocated
"$bin" --storage-report --footprint "$HOME/Downloads" --sort shared --size '>=1MiB'
"$bin" --storage-report --footprint "$HOME/Downloads" --sort private --limit 10
```

只有後兩種排序會額外要求磁碟提供獨占區塊資訊。JSON 中的 `summary.sharing` 和每列的 `sharing` 包含 `private_bytes`、`shared_bytes`、`unclassified_bytes` 及 `unclassified_files`。可用 `sh apple-app/Scripts/local-tools-smoke.sh "$app" /tmp/磁碟分析.png footprint-shared dark` 在 APFS 上驗證共享分析與原生畫面。

要查看久未修改的大檔案，在「檔案大小」填入 `>=100MiB`，在「修改日期」選「早於最近 90 天」，按「篩選」。也可用「磁碟占用」指定單檔的配置範圍，或選「自訂日期」輸入 `2026-01-01..2026-03-31`。日期以執行掃描時的本地日曆為準，範圍包含起訖日。

條件會保留到下一層與下一頁。左側用量與檔案數只計算同時符合所有條件的一般檔案。「條件外檔案」是未符合條件的檔案數，無法讀取或略過的項目另列。編輯條件時，舊結果會變淡，套用後才能複製新版 JSON。按「重設」可回到相同資料夾的完整清單。

```sh
AgenticOS.app/Contents/MacOS/AgenticOS --storage-report --footprint "$HOME/Downloads" \
  --size '>=100MiB' --allocated '>0' --modified '<last90d'
```

Mac 的 Agent 可用這個 CLI 讀取明確指定的目錄。內建純計算 MCP 的 `storage_report` 維持只接受文字清單。Linux 的本機 `directory_footprint`、`directory_footprint_filtered` 工具及欄位見[磁碟占用和檔案大小](../apps/reports/README.md#磁碟占用和檔案大小)。

### Mac 文字比對與差異套用

按 ⇧⌘K 開啟「本機工具」，從「文字與開發」選「文字比對」。將原文和新版貼到左右兩側，或按「套用範例」。可保留前後各 0 到 20 行，按「上一處」和「下一處」查看區塊。減號表示刪除，正號表示新增。「複製結果」包含全部已選區塊與標頭，每個區塊的畫面預覽上限為 16,000 字。

在下列四個比對工具之間切換會保留原文、新版和前後行數。

| 工具 | 本機呼叫名稱 | 用途 |
| --- | --- | --- |
| 文字比對 | `text_diff` | 精確比對並產生統一格式差異 |
| 空白比對 | `text_diff_whitespace` | 另傳 `whitespace`，例如 `trailing` 忽略行尾空白。非精確模式也會忽略 CRLF 與 LF 的差異 |
| 選取差異區塊 | `text_diff_select` | 另傳 `hunks`，例如 `1,3-5` 選取或 `!2` 排除。編號依精確比對和前後行數決定 |
| 變更行號 | `text_diff_ranges` | 只輸出區塊與行號資料。表格每頁 20 筆，複製結果為完整 JSONL |

按「預覽套用結果」將原文和差異帶到「套用差異」(`text_patch`)。按「以結果反向驗證」會把結果和同一份差異交給「還原差異」(`text_patch_reverse`)。按「返回比對」可還原比對時的輸入。可直接提供 `text` 和 `patch`，若行號或內容不符會顯示錯誤。兩個工具都只回傳文字，不會寫入檔案。

Mac App 的 CLI 與 MCP 各欄位皆用字串。每份原文、新版或差異輸入上限各為 32 KiB。若產生的差異超過此限制，可先選取部分區塊再預覽。以下沿用「Mac 本機工具」的 `bin` 設定。

```sh
printf '%s' '{"left":"星期三\n","right":"星期五\n","context":"1"}' | "$bin" --local-tool text_diff
```

MCP 用戶端可將相同參數傳給 `tools/call`。即使只查詢變更行號，「複製 MCP 呼叫」仍會包含兩側全文。分享前請確認輸入內容。

### Mac 多步計算

在 ⇧⌘K 的「Agent 與分析」選「多步計算」，從「套用範例」選「跨時區行程表 · CSV」或「試算表調價 · TSV」。表格編輯器直接接受含欄名的文字。從試算表複製多欄時通常使用 TSV。按「貼上試算表」會取代目前表格並清空選列範圍。按「執行」預檢，再按「執行此流程」。可用「複製表格」把結果貼回試算表，使用「複製 MCP 呼叫」時會包含輸入原文。

「批次設定與計算步驟」可編輯分隔格式、欄位規格、工具及輸出。直接編輯資料後若調整過順序，請核對索引。表格編輯器適用於輸入物件只含一個頂層表格字串的情形。含共用設定或巢狀輸入時，改用原來的 JSON 欄位。命令列與 MCP 可用[同一份範本](../apps/flow-studio/README.md#直接使用試算表)。

開啟「只列失敗」可在驗證成功後釋放每筆結果。要檢查整批，請一併開啟「單筆出錯時繼續」。失敗清單的資料筆次和步驟從 1 起算，原始 JSON 和重跑索引從 0 起算。按「選取失敗列並返回預檢」後，確認資料順序未變，再修正並執行。若要取回所有成功結果，請關閉「只列失敗」並清空索引，再執行整批。詳見[只列失敗的 CLI 與 MCP 介面](../docs/mcp-preflight.md#只列失敗)。

單筆換算也可在「辦公與表格」直接選「時間戳轉換」或「時間戳與時區」，對應本機工具 `timestamp_convert` 與 `timestamp_zoned`。

按 ⇧⌘K 開啟「本機工具」，在「Agent 與分析」選擇「多步計算」。表單預設開啟「只檢查流程」。在「套用範例」選「單筆計算」可查看兩步計算的相依關係與呼叫上限。步驟索引從 0 起算，索引 1 的文字統計會讀取索引 0 的算式結果。

按「執行此流程」會關閉「只檢查流程」並計算。範例將 36 × 8 的結果與字元數分別放進 `total` 和 `digits`。可用「共用輸入」重用資料，以「選取輸出」指定回傳欄位。開啟「執行時計時」可查看各步耗時與呼叫次數。「顯示失敗階段」可協助定位中止原因。

在「套用範例」選「批次計算」，「共用輸入」會填入兩組算式。「批次設定」以 `/rows` 選取資料，以 `/name` 識別各組。預檢通過後按「執行此流程」，表格會依序顯示兩組結果。若兩組名稱相同，預檢會指出重複的那一筆。表單和原始輸入模式皆可套用此範例。詳見[批次流程](../docs/mcp-preflight.md#逐筆套用同一份流程)。

選「批次報價」可在不啟動 Linux 桌面的情況下試用[批次共用設定](../docs/mcp-preflight.md#批次共用設定)。預檢表的「共用設定」欄會標出讀取設定的步驟。在「共用輸入」修改 `rates.rate` 就能調整兩筆報價的百分比。範例預設加計 8%，金額 100 和 250 分別得到 108.00 和 270.00。若只重跑部分列，改動共用值後請清空索引再重算整批。

桌面版「流程工作台」的[批次報價](../apps/flow-studio/README.md#一次計算多筆報價)另有四筆商品，可用表單分別調整共用稅率與各筆折扣。

以下沿用「Mac 本機工具」的 `bin` 設定。使用 [CLI 與 MCP 預檢入口](../docs/mcp-preflight.md#只檢查流程) 可直接檢查原有流程。

```sh
printf '%s' '{"calls":[{"name":"calculate","arguments":{"expression":"36 * 8"}}]}' | "$bin" --local-tool --plan-flow
```

### Mac 樞紐分析

按 ⇧⌘K，選擇「辦公與表格」的「表格查詢」，再切換至「樞紐分析」。按「套用範例」可查看三家門市的月營收。也可貼入自己的表格，指定來源格式並按「執行」或 ⌘↩。開啟「自動試算」後，編輯停頓時會自動更新。若要在原始條件與樞紐分析之間切換，兩者共用資料與來源格式，個別保留查詢設定。

第一列作為欄名，物件格式則使用屬性名稱。從選單指定分組欄、類別欄、統計值及統計方式。超過 128 欄可輸入欄號。交換按鈕會對調分組及類別。選「筆數」時不需指定統計值。勾選每列和每欄總計可在右下角查看全表統計。小表格預覽顯示中文總計標籤，複製結果或 MCP 呼叫保留程式使用的原始欄位。

Mac App 的 `Contents/MacOS/AgenticOS` 也接受 `--table`，可直接從標準輸入或指定檔案讀取。以下沿用「Mac 本機工具」中的 `bin`。多欄分組、同時使用多種統計及分頁方式見[表格工具](../apps/table-tools/README.md#每欄總計與全表統計)。

```sh
printf '門市,月份,營收\n台北,一月,2400\n台北,一月,1800\n台中,一月,3600\n台北,二月,5200\n台中,二月,4600\n高雄,二月,3900\n' |
  "$bin" --table csv tsv --query '{"header":true,"group_by":[1],"pivot":[2],"sum":[3],"pivot_totals":true,"pivot_column_totals":true}'
```

執行 `sh Scripts/local-tools-smoke.sh "$APP" /tmp/樞紐分析.png pivot bright 920` 可驗證原生預覽、CLI、一般與按需 MCP，並擷取本機工具視窗。Agent 也可使用[樞紐分析與總計範本](../apps/agent-workflows/README.md#樞紐分析與總計)。

### Mac 表格資料品質

按 ⇧⌘K 開啟「本機工具」，選擇「辦公與表格」的「表格資料品質」。貼上 CSV、TSV、二維字串陣列、JSON 物件陣列或 JSONL。第一筆是資料時請關閉「首列為欄名」。物件格式使用屬性名稱。

用「新增項目」填入欄號，設定必填、不可重複或格式。欄號和資料列號都從 1 開始，資料列號不含標題。「問題明細」列出每格的問題、重複值首次出現的列號和應有格式。「問題列範圍」合併相鄰的問題列，「僅統計」保留全表總數。後兩者的結果都不含欄名和原始儲存格。未指定規則時顯示「未檢查」。

「複製規則」省略原始資料並回到第一頁。換表後用「貼上規則」套用，請先核對欄位順序。原有資料會保留，欄數不符時仍沿用原設定。「複製 MCP 呼叫」則會包含原始資料，分享統計時請改用結果區的「複製 JSON」。規則可以另存成檔案，使用下方命令重複檢查同格式的資料。

```sh
"$bin" --table-profile --policy 規則.json < 訂單.csv
```

[表格檢查的規則、CLI、MCP 與分頁](../apps/table-profile/README.md)

### Mac 欄位遮蔽

按 ⇧⌘K 開啟「本機工具」，在「辦公與表格」選擇「欄位遮蔽」。貼上表格後按「讀取欄名」。預設遮蔽所有欄位，改用代號可保留同欄重複值的關係。更換來源格式或修改表格時會清除舊規則。重新讀取欄名後再設定。

按「複製規則」可儲存不含資料列的規則，按「複製結果」取得處理後的 CSV 或 TSV。原始輸入仍會留在表單。CLI 與本機 MCP 工具是 `table_mask`，請參考[欄位遮蔽](../apps/table-mask/README.md)。

### Mac 跨時區排程

按 ⇧⌘K 開啟「本機工具」，在「辦公與表格」選擇「跨時區排程」。可按「套用範例」，或輸入含 UTC 時差的起點。每行依序填姓名、城市或 IANA 時區、工作日、當地時段。從試算表貼上時以 Tab 分欄。週一至週五填 12345，午休可寫成 09:00-12:00,13:00-18:00。

每個交集列出最早與最晚開始時間、重疊分鐘和各地開始時間。當地日期與 UTC 相同時省略日期，跨日會顯示完整日期。按「將本頁帶入時段投票」把這頁的所有候選與成員帶到投票表單。初始回覆均為未回覆。按鈕會切換工具，要保留原班表可先複製 MCP 呼叫。

以下沿用「Mac 本機工具」的 `bin` 設定。Mac CLI 與 MCP 的 `meeting_windows` 接受同一份參數，詳見[跨時區排程](../apps/meeting-windows/README.md)。

```sh
printf '%s' '{"request":"{\"at\":\"2026-03-09T08:00:00+08:00\",\"minutes\":30,\"people\":[{\"name\":\"小安\",\"zone\":\"台北\"},{\"name\":\"Sam\",\"zone\":\"倫敦\"}]}"}' | "$bin" --local-tool meeting_windows
```

### 習慣追蹤與今日總覽

從「生產力」開啟「採買清單」。使用尚未建立採買清單的 ARM64 測試環境副本執行 Mac App 的 `shopping-a` 階段，依序建立預算、貼上食譜採買表、記錄部分實付、核對超支並複製清單。[使用說明及本機工具](../apps/shopping/README.md)

「行李清單」可從生產力類別開啟。使用未建立旅程的獨立 ARM64 副本執行 Mac App 的 `packing-a` 階段，會建立週末清單、勾選物品、輸入部分裝箱資料、核對限重，接著複製清單並切回原旅程核對進度。[使用說明及本機工具](../apps/packing/README.md)

「紀念日與倒數」可從生產力類別開啟。使用獨立的 ARM64 環境執行 Mac App 的 `occasions-a` 測試階段，會新增五個日期、核對今日總覽的分享範圍、從總覽重開原程式，再取消一筆分享並核對結果。請使用沒有紀念日紀錄的測試副本。[操作與本機工具](../apps/occasions/README.md)

在隔離的 ARM64 桌面中，使用本機 Mac App 的 `habits-a` 測試階段。這個測試需要建立新帳本的測試副本，會透過 WKWebView 新增四個習慣、指定每週排程、補登上週、回到本週，並只分享其中一筆至總覽。從總覽開啟習慣追蹤並打卡後，再核對未完成排程少了今天的一筆。測試目錄會留下週表、編輯視窗及總覽的截圖。
