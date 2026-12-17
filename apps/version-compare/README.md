# 版本比較

從開發工具開啟「版本比較」，每行貼上一個版本。輸入目前版本可查看各項較新、同順位或較舊。勾選「只顯示正式版」可排除先行版。複製表格後可以貼到試算表。結果只反映輸入的清單，沒有連線查詢或安裝更新。

採用 [SemVer 2.0.0](https://semver.org/lang/zh-TW/) 的優先順序。可加小寫 v 前綴。主、次、修訂號各限 64 位元無號整數，不接受前置零。建置資訊不影響排序，同順位保留原順序。每個版本限 128 字元，清單上限 48 筆。

```sh
agenticos --compare-versions '{"current":"1.9.0","versions":["v1.10.0","1.9.0+linux","2.0.0-rc.1"],"stable_only":true}'
```

也可傳入 `-` 從標準輸入讀取 JSON。MCP 工具 `compare_versions` 的 `request` 為同一份 JSON 字串，最多 8 KiB。回覆中的 `index` 從 0 起算，`latest` 為保留的第一筆，全部排除時為 null。未指定 `current` 時，`relation` 為 null。
