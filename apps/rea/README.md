# REA 反組譯工具

在 AgenticOS 的「開發」分類開啟 REA，或在 Mac 執行 `sh apps/rea/build-mac.sh` 建置 `build/rea/REA.app`。Mac App 使用本機簽章，內含 CLI。解碼全程離線，使用 Capstone 和 object，授權文件位於 licenses。

## 使用方式

- 「載入範例」會依指令集載入整數加法範例。也可以貼上十六進位資料，指定十六進位起始位址，按「反組譯」或 Ctrl／⌘ + Enter。
- 「開啟檔案」從 ELF、Mach-O 或 PE／COFF 讀取第一個主要程式碼區段，優先選擇 `.text`。上限 64 MiB。每頁顯示最多 128 條指令。翻頁時重新讀取原檔，請避免同時修改。
- 搜尋只篩選本頁，複製結果會使用定位字元分欄。無法解碼的位元組保留為資料。
- 採用小端序線性解碼，支援 x86、x64、ARM64、ARM 與 Thumb。ARM 檔案預設依 ARM 模式讀取，Thumb 請改用十六進位輸入。混合資料與程式碼的區段可能出現不符合原始意圖的指令。未提供多架構通用檔自動選片、原始碼還原或執行功能。

## CLI 與 MCP

```sh
agenticos --rea --file add.o
agenticos --rea '{"arch":"arm64","hex":"20 00 00 0B C0 03 5F D6","address":"0x1000","limit":1}'
agenticos --find-tools 'app:development.rea' --json
agenticos --mcp --allow rea_disassemble
```

Mac App 內的執行檔位於 `REA.app/Contents/MacOS/agenticos`。本機 MCP 工具 `rea_disassemble` 的 `request` 是上例的 JSON 字串，只接受資料，不接受檔案路徑。預設每頁 64 條，上限 256 條。後續查詢保留輸入及位址，以回傳的 `next_offset` 作為 `offset`，單位是位元組。若為 null 已讀完。
