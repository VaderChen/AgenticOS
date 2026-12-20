# 畫格記憶體估算器

在「開發」開啟，選擇解析度、像素格式與列對齊。藍色表示第一平面的資料，綠色表示交錯色度資料，灰色為每列補齊的空間。下方表格以位元組顯示每列資料、實際列跨度與各平面總量。「複製 JSON」可把完整估算交給 Agent。

## 終端機和本機 MCP

```sh
agenticos --frame-memory 1920x1080 rgba8 256 3 60
agenticos --local-tool frame_memory '{"size":"1920x1080","format":"rgba8","alignment":"256","buffers":"3","fps":"60"}'
```

MCP 的 `frame_memory` 接受相同五個字串。寬高各 1 至 100000，列對齊為 1 至 4096 的 2 次方，緩衝數 1 至 16，每秒 1 至 1000 幀。支援 RGB565、RGB8、RGBA8、RGBA16F、NV12、P010。後兩者以 4:2:0 計算，奇數寬高的色度樣本數向上取整。每個平面逐列補齊，平面之間不額外留空。

範例每幀 8,294,400 B，三份緩衝合計 24,883,200 B。每秒寫入 60 張完整畫格為 497,664,000 B，不因輪替三份緩衝再乘三。實機的局部重繪、額外複製、壓縮和 GPU 分塊都會影響用量。若要查看桌面實際畫格耗時，請用 `agenticos --frame-report --desktop`。

## Agent 取用指定欄位

桌面 Agent 可直接呼叫 `frame_memory`，也可以用 `desktop.calculate_flow` 一次取出所需欄位。以下指令使用同一套純計算流程，比較兩種像素格式在 1921 × 1081、256 B 對齊、三份緩衝下的總量。

```sh
agenticos --local-tool --calculate-flow <<'JSON'
{
  "calls": [
    {"name":"frame_memory","arguments":{"size":"1921x1081","format":"nv12","alignment":"256","buffers":"3","fps":"60"}},
    {"name":"frame_memory","arguments":{"size":"1921x1081","format":"rgba8","alignment":"256","buffers":"3","fps":"60"}}
  ],
  "outputs": {
    "NV12":{"from":0,"pointer":"/total_bytes"},
    "RGBA8":{"from":1,"pointer":"/total_bytes"}
  }
}
JSON
```
