# UUID 工具

在應用程式庫的開發工具中開啟「UUID 工具」。所有格式轉換都在裝置上執行。

- **產生**可建立 1 至 100 個 v4 或 v7 識別碼。切換輸出格式會保留整批識別碼與原順序。v7 同批共用毫秒時間，依原始位元組排序。
- **檢查**可解析單筆識別碼。v1、v6、v7 可查看 UTC 與 Unix 毫秒。v1 和 v6 可互轉並保留 100 奈秒精度。
- **批次轉換**可從試算表貼上一欄，每行一筆，可混用下表格式。選擇輸出格式後按「轉換」，再按「全部複製」即可貼回試算表。點選任一筆結果可進入檢查頁。

每批最多 100 筆，輸入總長度最多 8 KiB。保留原順序與重複值，允許最後一行以換行結尾。中間空白行或無效識別碼會使整批停止，畫面會指出第一個錯誤的行號，修正後可重新轉換。

| 格式 | 同一筆識別碼的表示方式 |
| --- | --- |
| standard | `017f22e2-79b0-7cc3-98c4-dc0c0c07398f` |
| compact | `017f22e279b07cc398c4dc0c0c07398f` |
| upper | `017F22E2-79B0-7CC3-98C4-DC0C0C07398F` |
| urn | `urn:uuid:017f22e2-79b0-7cc3-98c4-dc0c0c07398f` |
| guid_le | `guid-le:e2227f01b079c37c98c4dc0c0c07398f` |
| base64url | `AX8i4nmwfMOYxNwMDAc5jw` |
| braced | `{017F22E2-79B0-7CC3-98C4-DC0C0C07398F}` |
| decimal | `dec:1989357241971137676463954034883508623` |

大括號 GUID 保留標準位元組順序。十進位格式依標準 UUID 高位在前的順序，精確轉換為 128 位元無號整數。請在數字前加上 `dec:`，接著輸入 1 至 39 位十進位數字。識別碼仍須符合工具支援的版本與變體，也可使用全零與全一識別碼。未加前綴的 32 碼數字沿用十六進位解析。

Windows GUID 記憶體格式使用 `guid-le:` 前綴，前三個欄位採小端序。Base64URL 直接編碼 16 個原始位元組，長度為 22 字元，不加等號。

## CLI 和 MCP

```sh
agenticos --uuid convert braced dec:1989357241971137676463954034883508623
agenticos --uuid v7 10 base64url | agenticos --uuid convert standard -
agenticos --uuid inspect AX8i4nmwfMOYxNwMDAc5jw --json
agenticos --local-tool uuid_convert '{"format":"guid_le","text":"AX8i4nmwfMOYxNwMDAc5jw\n017f22e279b07cc398c4dc0c0c07398f"}'
```

MCP 可使用 `uuid_generate`、`uuid_inspect` 和 `uuid_convert`。批次轉換接受字串參數 `text` 和 `format`，回傳格式 `format`、筆數 `count` 和結果陣列 `values`。CLI 的 `convert` 省略輸入或傳入 `-` 時讀取標準輸入，加上 `--json` 即可取得相同結構。

## 跨格式找出重複值

在「批次轉換」貼入清單，從「篩選」選擇要保留的項目。預設「全部保留」維持每一行。其他模式會先解析為 16 個原始位元組，按識別碼首次出現的順序列出結果。每筆左側顯示原始行號，複製時只會取得識別碼。

| 篩選 | CLI 與 MCP 的 mode | 結果 |
| --- | --- | --- |
| 去除重複 | `unique` | 每個識別碼各一筆 |
| 只列重複 | `duplicates` | 出現至少兩次的識別碼各一筆 |
| 只列單次 | `singletons` | 僅出現一次的識別碼 |

例如下列兩行是同一個 UUID 的不同寫法。

```sh
printf '%s\n' 017f22e2-79b0-7cc3-98c4-dc0c0c07398f AX8i4nmwfMOYxNwMDAc5jw |
  agenticos --uuid filter duplicates standard --json
```

本機 MCP 工具 `uuid_filter` 接受 `text`、`mode` 和 `format`。JSON 結果的 `input_count` 為輸入筆數，`count` 為篩選後筆數，`lines` 與 `values` 逐筆對應。上述範例的 `lines` 為 `[[1,2]]`。若沒有符合項目，兩個陣列皆為空。
