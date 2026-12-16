# 依檔案類別與權限搜尋

在檔案管理員開啟搜尋，選擇條件搜尋或內容搜尋，再按檔案圖示。視窗較窄時，用右側箭頭切換到下一組。再次點選同一條件即可取消，切換頁面會保留其他條件。

可選圖片、文件、音訊、影片、壓縮檔、安裝套件、磁碟映像、模型權重、程式碼與設定，以及其他檔案。類別依副檔名判斷，選取多個類別會找出符合其中任一類別的檔案。

「唯讀」和「可執行」可分別開關。兩者都選時，檔案必須同時符合兩項。權限篩選只列一般檔案，排除目錄與符號連結。搜尋會檢查 Unix 模式位元，不開啟或執行程式來測試權限。實際能否讀寫或執行仍受帳號、ACL 與掛載選項影響。

| 條件 | 比對方式 |
|---|---|
| `perm:readonly` | 擁有者、群組及其他人都沒有寫入位元 |
| `perm:executable` | 至少有一個執行位元 |
| `type:code perm:readonly perm:executable` | 只列出同時符合上述兩項的程式碼與設定檔 |

## 依副檔名有無搜尋

在檔案類別選單選取「無副檔名」或「有副檔名」。切換會取代另一個選項，再按一次即可取消。兩者只列一般檔案，略過資料夾和符號連結。

- `suffix:none` 可找到 `README`、`備忘.` 和 `.env`。若要找沒有副檔名的啟動腳本，可搭配 `perm:executable`。請先移除指定副檔名的 `ext:` 條件。
- `suffix:present` 可找到 `a.tar.gz`、`.env.local` 和格式未知的 `資料.xyz`。搭配 `-ext:gz` 可排除最後一段是 `gz` 的項目。

隱藏檔仍依各入口的顯示規則處理。終端機可用 `agenticos --files search-filtered "$HOME" 'suffix:none'` 檢查包含點檔的結果，Agent 名稱搜尋會略過隱藏項目。

## 依儲存空間搜尋

在同一組選單可選「多重硬連結」和「實佔較小」。兩者都只比對一般檔案，可以搭配權限、類別、大小和文字搜尋。多選時須同時符合。

- `storage:linked` 找出硬連結數大於一的檔案。每個符合的路徑各列一次，其他連結也可能在搜尋範圍外。修改內容會影響所有硬連結，只移除其中一個名稱通常不會釋放資料空間。
- `storage:compact` 找出檔案系統回報的配置空間小於檔案長度的項目，包括部分稀疏檔與壓縮檔。配置空間按 Linux 回報的區塊數乘以 512 位元組計算，不能據此推定刪除後可釋放的容量。

例如 `storage:compact size:1GiB.. sort:size:desc` 依檔案長度從大到小排列至少 1 GiB 的實佔較小檔案。

## 終端機與本機 MCP

找出有執行位元的 Shell 腳本，再查詢其中含有指定文字的檔案。

```sh
agenticos --files search-filtered-json "$HOME" 'perm:executable ext:sh'
agenticos --files search-content-json "$HOME" 'export PATH' --filter 'perm:executable ext:sh'
```

使用本機工具時，將 `path` 設為要搜尋的絕對目錄。`host_filtered_search` 的 `query` 接受上述條件，`host_filtered_text_search` 則用 `filter` 帶入條件、`query` 指定文字、`mode` 選 `literal`。將條件放在檔名片段之前，儲存搜尋後可重複使用。
