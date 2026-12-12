# 重跑相同思考模式的單題效能測試

使用 [benchmark-local-desktop.py](../../../scripts/benchmark-local-desktop.py) 和同目錄的 [local-desktop-prompts.json](../../../scripts/local-desktop-prompts.json)。兩個檔案需放在一起。工具只連線至該站台的 127.0.0.1，適用支援 Responses、props 和 apply-template 的 llama.cpp。預設使用 17865 及系統金鑰檔。以能讀取該檔案的帳號執行，或以 `--key-file` 指定獨立測試服務的金鑰檔路徑。

先在同一台機器啟動基準設定，保持其他推論工作暫停。以 Radeon 上的 Qwen4 為例，第一輪停用 MTP。測試程式不改變引擎設定。

```sh
python3 scripts/benchmark-local-desktop.py --platform amd --model Qwen4-35B-A3B \
    --profile trial-base --output trial-base.csv
```

在同一站台切換到候選設定並重新載入模型。本例使用 MTP 2，加入 `--draft` 要求觀察到草稿。若測試不涉及草稿，如只調整專家分配，則省略該參數。

```sh
python3 scripts/benchmark-local-desktop.py --platform amd --model Qwen4-35B-A3B \
    --profile trial-mtp2 --draft --baseline trial-base.csv --output trial-pair.csv
python3 scripts/summarize-local-dispatch.py --require-matched trial-pair.csv
```

NVIDIA 使用 `--platform nv`，Inkling 使用 `--model Inkling-2-Mini`。Qwen4 固定 low，Inkling 固定 medium。每輪先驗證模板並暖機，測五題，再檢查一次工具選擇。工具呼叫不會執行。只存正式五題的計時、通過狀態、計數和雜湊。基準與候選輪次前綴須相同。設定名稱是實驗標記，仍須另外核對實際啟動參數和權重檔案，工具僅依檔名識別模型版本。

比較前確認「基本檢查通過」、可見字數和答案一致性。首字秒數含思考時間，生成 token 數也含思考。正確性需另行評估，不宜只依時間挑選預設值。

## AMD 實機驗證

以新工具在獨立服務上跑 Qwen4，沿用 low 與桌面題本。關閉 MTP 的基準為 46.40 tokens/秒，MTP 2 搭配圖形佇列為 62.59 tokens/秒。逐題生成速度增益中位數為 34.37%，整題速度增益為 13.85%。五題中三題生成速度提升至少三成，兩題整題速度提升至少三成。與已開啟 MTP 的增益另見[反向驗證](matched-optimization.md)。

[逐題紀錄](matched-replay.csv) · [配對統計](matched-replay-summary.csv)
