# 校驗碼工具

在「開發工具」開啟「校驗碼工具」，選擇「檔案」後貼上 SHA256SUMS 清單。多行清單按檔名核對，貼上單行則只比對內容，適合已重新命名的檔案。

## 終端機

下載資料夾只有一個安裝檔時，可直接用完整發行清單核對它。

```sh
agenticos --checksums --manifest SHA256SUMS --json ./下載/AgenticOS.iso
```

指定的清單須為 UTF-8，最大 1 MiB。支援 GNU 的文字及二進位標記，以及 BSD 的 `SHA256 (檔名) = 摘要`。即使只有一筆，`--manifest` 也會精確比對檔名，區分大小寫，忽略清單中的目錄。同名多筆、缺少檔名或清單格式錯誤都會停止。只想核對內容時，可用 `--check` 傳入單行或摘要。

核對成功時 `matches` 為 true。內容不符時仍輸出計算結果，`matches` 為 false 並以非零狀態結束。若需驗證整個目錄，請改用 `agenticos --files verify-sha256 SHA256SUMS`。

## Agent 與 MCP

`data_verify_checksum_entry` 接收四個字串欄位。將資料和清單內容直接傳入，工具不讀取磁碟上的路徑。以下範例核對文字 abc 的 SHA-256。

```json
{
  "text": "abc",
  "from": "utf8",
  "filename": "sample.txt",
  "manifest": "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  release/sample.txt"
}
```

`from` 沿用 `data_checksums` 的編碼選項。二進位資料可使用 hex 或 base64。大型檔案建議直接透過終端機串流核對。
