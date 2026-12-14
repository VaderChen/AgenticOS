# Session 圖片對話驗證

2026 年 12 月 14 日核對前一晚的外站測試。Local_AMD2-2 的文字模型設定為 Qwen4-35B-A3B，圖片由 qwen-image-2.1-turbo 在 vulkan0 執行。三輪共耗時 33.66 秒，測試結束碼為 0。獨立測試目錄僅留下狀態檔和紀錄，未重複上傳或執行。

| 輪次 | 操作 | 目視結果 | PNG 的 SHA-256 |
| --- | --- | --- | --- |
| 1 | 以文字產生白桌上的紅色陶瓷茶壺 | 紅色茶壺 | `7f37353ec01385f0f0435823cb7dd87848d6f308ebb5b250b84d5d9bbf97bc3c` |
| 2 | 沿用上一張，指定藍色和水彩風格 | 藍色茶壺，仍偏寫實 | `1788ee849f7ad447ee82f5765fe65a1dc53408a292da7b9f355126a5f6f8d391` |
| 3 | 重開對話，指定第一張的副本改成綠色 | 綠色茶壺 | `548dcb5e9715e0e6c08fe3e6ead7cd3e3398d820c7249f092fa6a8f2628802bd` |

三張 512 × 512 PNG 的本機與遠端雜湊逐一相符。這次驗證涵蓋 Session 訊息、圖片另存與歷史回讀。測試直接送入對話指令，未在外站操作桌面滑鼠，也未測量文字模型自主選用工具的能力。

## 本機回歸方法

在安裝 Docker 且已備妥對應架構離線測試映像的開發機，將同一版 Linux 的執行檔和函式庫測試執行檔傳給 [MCP 圖片測試](../../../tests/mcp_image_smoke.py)。兩個架構需各自指定相符的執行檔。

```sh
python3 tests/mcp_image_smoke.py "$AGENTICOS_ARM64" linux/arm64 "$SESSION_TEST_ARM64"
python3 tests/mcp_image_smoke.py "$AGENTICOS_X64" linux/amd64 "$SESSION_TEST_X64"
```

提供第三個參數會執行 [session_image_roundtrip](../../../src/session/tests.rs)，檢查種子、縮圖傳輸、選檔路徑、對話重開與來源檔完整性。容器使用固定引擎替身，可檢查一般與按需載入的 MCP 工具、錯誤隔離及裝置調度。外站測試包早於種子選項，種子功能僅在本機回歸驗證。
