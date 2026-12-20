# 欄位遮蔽

在應用程式庫的「生產力」開啟「欄位遮蔽」，或在 Mac 的「本機工具」選擇「辦公與表格」中的同名項目。貼上含欄名的資料，選擇來源格式，再按「讀取欄名」。這一步會重設規則，預設遮蔽每一欄。桌面版按「產生結果」，Mac 版按「執行」或使用自動試算。

| 處理方式 | 參數 | 結果 |
|---|---|---|
| 遮蔽 | `mask` | 所有非空值換成 `•••` |
| 改用代號 | `alias` | 同一欄的相同文字沿用同一代號。每次執行從第一列重新編號 |
| 移除 | `drop` | 省略欄名和整欄資料 |
| 保留 | `keep` | 輸出文字，遇到公式起始符號時在前面加單引號 |

輸出依規則順序排列。未列入規則的新欄位自動排除。若原有欄名改名、遺失或重複，會停止處理。每個代號以輸出欄號和出現順序產生，例如 `ID1-001`。若來源使用同樣的代號前綴，會另選前綴。空字串維持空白。代號能反映哪些列有相同值，保留的地區、金額等資料也可能足以辨識個人。分享前請檢查整份輸出。

「複製規則」只包含格式、欄名和動作。「複製結果」取得全部處理後的表格。選擇 TSV 方便貼到試算表。桌面版表格預覽最多顯示 12 筆，按「查看全文」可核對完整內容。桌面剪貼簿上限為 16 KiB。原始內容仍在輸入區，收起後可展開。用完請清除。

## 重用規則

先讀取欄名，調整規則檔後再套用。表格由標準輸入傳入，原文不必出現在命令列參數。

```sh
agenticos --table-mask --inspect csv < orders.csv > rules.json
agenticos --table-mask --policy rules.json < orders.csv > masked.csv
```

也可以直接用以下規則處理含「客戶」和「金額」欄的表格，額外的電話、備註等欄位會一併排除。

```json
{"format":"csv","to":"csv","columns":[{"name":"客戶","action":"alias"},{"name":"金額","action":"keep"}]}
```

`format` 支援 CSV（`csv`）、TSV（`tsv`）、二維字串陣列（`json`）、JSON 物件陣列（`records`）和逐行 JSON 物件（`jsonl`）。後兩種來源使用表格工具的文字規則，依頂層欄名合併，遺漏值及 null 轉為空字串，物件和陣列視為整格文字。數字與相同寫法的字串可能得到相同代號。巢狀欄位若有敏感內容，請移除或遮蔽整欄。

`to` 可為 `csv` 或 `tsv`，省略時輸出 CSV。欄名與保留值若略過開頭空白後以等號、加減號或 @ 起頭，會加上文字前綴，包含全形符號。單純帶正負號的十進位數維持數值寫法。匯入試算表時仍須確認欄位型別，特別是有前導零的編號。

## 本機 Agent 與轉換管線

```sh
agenticos --table-mask - <<'JSON'
{"format":"csv","data":"客戶,金額,電話\n小安,280,分機 101\n小安,120,分機 101","columns":[{"name":"客戶","action":"alias"},{"name":"金額","action":"keep"}]}
JSON

printf '客戶,金額,電話\n小安,280,分機 101\n小安,120,分機 101\n' | agenticos --transform '[{"op":"table_mask","policy":{"format":"csv","columns":[{"name":"客戶","action":"alias"},{"name":"金額","action":"keep"}]}},{"op":"table_query","from":"csv","to":"records","query":{"header":true,"group_by":[1],"sum":[2]}}]'
```

MCP 標準輸入與輸出服務可用 `agenticos --mcp --allow table_mask` 限定可見工具。`table_mask` 和 `--local-tool table_mask` 的 `request` 為上方請求的 JSON 字串。以 `inspect:true` 搭配 `format`、`data` 只取預設規則。一般執行時，`text` 是輸出表格，`fields` 是輸出欄名，`rows` 不含標題列。另有 `removed` 移除欄數、`masked` 遮蔽格數、`aliases` 不同代號數以及 `guarded` 文字前綴格數。加上 `preview:true` 可取得 `sample` 預覽。

JSON 請求和規則檔各限 64 KiB，直接套用規則的表格及輸出各限 256 KiB。最多 128 欄，含欄名共 32,768 格。每個欄名上限 128 位元組，首尾不可含空白。MCP、WebView 及多步流程另有訊息大小限制。

若不希望模型接觸原文，請先在本機 GUI 或 CLI 產出表格，再將結果交給模型。把原文貼入對話後才呼叫工具，無法移除已傳入對話的內容。可在[流程工作台](../flow-studio/README.md)試用「按代號彙總」。工作台的「複製請求」會包含輸入原文。

### Codex 與 LocalAI 限定工具範例

下列兩個範例都只開放 `table_mask`。把 `command` 換成執行服務的系統內可用的 AgenticOS 執行檔絕對路徑。若 LocalAI 在容器內，路徑也在容器內解析。本機服務沒有直接讀取檔案的權限入口，資料由呼叫端傳入。需要讓 Agent 組合「按代號彙總」時，服務端的 `--allow` 需同時列出 `table_mask,table_query,desktop.calculate_flow`，用戶端的允許清單也須包含實際要呼叫的工具。

在 [Codex MCP 設定](https://developers.openai.com/codex/mcp/)的 `config.toml` 中可加入以下區段。

```toml
[mcp_servers.agenticos_mask]
command = "/opt/agenticos/agenticos"
args = ["--mcp", "--allow", "table_mask"]
enabled_tools = ["table_mask"]
```

[LocalAI 的 MCP 說明](https://localai.io/features/mcp/)提供模型及個別 Agent 兩種設定範圍。下面是模型 YAML 的片段。若已有其他伺服器，請把項目併入現有的 `mcpServers`。

```yaml
mcp:
  stdio: |
    {
      "mcpServers": {
        "agenticos_mask": {
          "command": "/opt/agenticos/agenticos",
          "args": ["--mcp", "--allow", "table_mask"]
        }
      }
    }
```
