# 微批次、注意力與 GPU 運算圖

延續[桌面問答](matched-desktop.md)的五題測試。Qwen4 用 low，Inkling 用 medium。各輪 base 為同機器的 llama.cpp 自動配置，關閉草稿。每次一題，各題速度比取中位數，總生成量包含思考。各輪獨立暖機，工具檢查不計入統計。

- qkern 與 qgraph 使用 NVIDIA Qwen4。split 為 CPU 執行前 36 層專家、停用主機運算轉移、MTP 2、微批次 512。fa 強制 Flash Attention，nr 關閉權重重排。關閉 Flash Attention 後剩餘顯存僅 187 MiB，未送出題目，未計入成績。實際程序載入 Zen 4 CPU 函式庫。
- ikern 與 igraph 使用 AMD Inkling。基準為 Vulkan，ds2 為 ROCm 加 DSpark 2，微批次 512。ops 允許主機運算轉移，flashon 和 noflash 分別啟用和停用 Flash Attention。
- u128 與 u896 代表微批次 128 和 896。opt 設定 `GGML_CUDA_GRAPH_OPT=1`，full 設定 `GGML_CUDA_GRAPH_CHUNK_SIZE=0`。部分後端可能不使用運算圖，測試只反映指定參數後的實際速度。

| 輪次 | 設定 | tokens/秒 | 生成增益 | 整題秒數 | 整題速度增益 | 總生成量 | 答案相同 |
|---|---|---:|---:|---:|---:|---:|---:|
| qkern-qwen | base | 39.99 | 0.0% | 3.995 | 0.0% | 663 | 5/5 |
| qkern-qwen | splitfa2 | 50.68 | 26.66% | 3.356 | 37.68% | 636 | 1/5 |
| qkern-qwen | splitu1282 | 48.72 | 21.78% | 1.618 | 23.0% | 421 | 0/5 |
| ikern-ink | base | 32.24 | 0.0% | 9.58 | 0.0% | 1341 | 5/5 |
| ikern-ink | ds2ops | 41.35 | 29.07% | 7.732 | -0.58% | 1552 | 1/5 |
| ikern-ink | ds2flashon | 41.41 | 29.24% | 7.72 | -0.78% | 1552 | 1/5 |
| ikern-ink | ds2u128 | 41.06 | 27.06% | 8.035 | 7.76% | 1527 | 1/5 |
| ikern-ink | ds2noflash | 37.99 | 17.95% | 9.594 | -3.23% | 1507 | 1/5 |
| qgraph-qwen | base | 39.98 | 0.0% | 3.996 | 0.0% | 663 | 5/5 |
| qgraph-qwen | split2 | 50.74 | 26.6% | 3.355 | 37.55% | 636 | 1/5 |
| qgraph-qwen | splitopt2 | 50.7 | 26.5% | 3.363 | 37.44% | 636 | 1/5 |
| qgraph-qwen | splitfull2 | 50.63 | 26.33% | 3.359 | 37.28% | 636 | 1/5 |
| qgraph-qwen | splitnr2 | 50.67 | 26.45% | 3.358 | 37.4% | 636 | 1/5 |
| qgraph-qwen | splitu8962 | 47.14 | 17.9% | 1.803 | 45.57% | 511 | 1/5 |
| igraph-ink | base | 32.3 | 0.0% | 9.588 | 0.0% | 1341 | 5/5 |
| igraph-ink | ds2 | 41.37 | 28.64% | 7.729 | -0.67% | 1552 | 1/5 |
| igraph-ink | ds2full | 39.16 | 21.24% | 8.209 | -4.49% | 1552 | 1/5 |
| igraph-ink | ds2opt | 41.36 | 28.6% | 7.732 | -1.66% | 1552 | 1/5 |

調整運算圖和權重重排未帶來額外高於 1% 的吞吐增益。AMD 以強制 Flash Attention 的生成增益 29.24% 最高，整題速度下降 0.78%。NVIDIA 的 splitu8962 整題速度提升 45.57%，生成速度只提升 17.90%。兩者都未達本輪生成速度門檻，未更換預設值。

[逐題資料](matched-kernels.csv) · [配對統計](matched-kernels-summary.csv) · [暖機與工具檢查](matched-kernels-checks.csv)
