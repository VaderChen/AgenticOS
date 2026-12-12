# 單次問答的思考串流、首字與完整等待

沿用[桌面題本](desktop-replay.md)，每組包含暖機一次、獨立問答五題及工具檢查一次。共 24 組、168 次請求。Qwen4 固定 low、16,384 tokens，Inkling 固定 medium、8,192 tokens。每題最多生成 2,048 tokens，未另設思考上限。逐題檢查請求雜湊、模型檔名、思考模式、輸入長度及正常結束。工具只確認選擇，未執行。

## 如何讀取

時間從送出請求開始算。首段思考是用戶端收到第一段思考串流的時間，串流跨度是第一段到最後一段的間隔。它會受到引擎緩衝和傳輸影響，無法單獨代表 GPU 的思考時間。首字是收到第一段可見文字的時間。整題包括思考及回答。各欄為五題中位數，增益為逐題速度比的中位數。各題生成長度可能不同，答案基本檢查不能證明品質相等。

| 站台與配置 | 生成 tokens/秒 | 生成增益 | 首字秒數 | 整題秒數 | 整題速度增益 |
|---|---:|---:|---:|---:|---:|
| AMD Qwen4 原生，qmix | 46.39 | — | 0.842 | 1.475 | — |
| AMD Qwen4，V Q8 | 66.36 | +42.69% | 0.580 | 1.117 | +28.44% |
| AMD Qwen4，V Q8 複測 | 65.62 | +39.87% | 0.586 | 1.132 | +27.17% |
| NVIDIA Inkling 原生，ncontrol | 23.78 | — | 12.134 | 13.813 | — |
| NVIDIA Inkling，Strata Q4 首輪 | 42.70 | +80.45% | 8.928 | 9.560 | +28.79% |
| NVIDIA Inkling，Strata Q8 複測 | 42.30 | +77.63% | 7.403 | 7.926 | +59.75% |
| NVIDIA Inkling，Strata FP16 複測 | 41.50 | +74.33% | 7.061 | 7.915 | +74.52% |

AMD 的 qmix、qboth、qfour 分別與同一輪的 Vulkan 無草稿基準配對。gfx 表示圖形佇列，末位數字為 MTP 草稿上限，one 指定一條 CPU 生成執行緒。key、value、both 分別壓縮 K、V 或兩者，並啟用 Flash Attention。qmix、qboth 使用 Q8_0，qfour 使用 Q4_0。qfour 的 gfxvalue1、gfxvalue2、gfxvalue3 在第四題沒有收到思考串流。逐題檔仍保留紀錄，彙整檔將這三組標為無效並留空計時和增益，首頁不採用。

NVIDIA 的 nkv 首輪與先前同題的 nloop 原生基準配對，nrepeat 反向複測與本輪 ncontrol 原生基準配對。兩個引擎的計時和取樣實作有差異。FP16 複測的五題共生成 1,443 tokens，原生為 1,497，Q4 首輪為 1,905。FP16 兩輪整題速度增益為 75.19% 與 74.52%，包含生成長度的影響。Q4 首輪吞吐量最高，首頁依生成速度選用該輪。

## 套用範圍

- Local_AMD2-2 已更新啟動器。在 Radeon 8060S 預設 Qwen4 視窗、圖形佇列、MTP 2 與原批次條件下，可用環境變數 `AGENTICOS_VULKAN_KV=value-q8` 選用 K FP16、V Q8。使用者明確指定快取或停用 Flash Attention 時不套用。移除變數即恢復原設定。
- Local_NVidia 已在 Inkling 的 CUDA PolyStrata 站台設定加入 `"short_context":{"kv":"fp16","reasoning_budget_tokens":0}`。只在 8,192 tokens 視窗生效，0 表示省略額外思考上限。64K 與 512K 的設定輸出仍為 Q4 和 256 tokens 額外上限。本輪未實跑長視窗。刪除 short_context 可回復原設定。Strata 開關未變動。

重播 llama.cpp 時可加上 `--phase-output phases.csv`，另存串流時間，不保存思考文字。各次測試須用不同檔名。

[逐題資料](matched-phases.csv) · [24 組彙整](matched-phases-summary.csv) · [跨平台比較](matched-overview.md)
