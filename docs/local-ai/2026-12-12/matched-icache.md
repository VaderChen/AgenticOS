# Radeon 8060S 上 Inkling 2 Mini 的問答測試

[跨引擎比較](matched-engine.md)中，Strata 在這台機器跑 Inkling 較慢。本輪改用 llama.cpp，測量 ROCm 與 DSpark 的組合。固定 IQ4_NL、8,192 tokens 視窗與 [五道桌面問答](desktop-replay.md)，開啟 medium 思考，總輸出上限 2,048 tokens，未另外限制思考長度。每組各一題暖機、一題工具選擇檢查，兩者均不計分。

- base 為 Vulkan 無草稿，其他組合為 ROCm 搭配 DSpark，最多草擬兩個 token。
- ds2single 指定一條 CPU 生成執行緒。ds2main8flashon、ds2main4flashon 啟用 Flash Attention，主模型的 K 和 V 快取分別採用 Q8_0 或 Q4_0。ds2combo 同時指定單執行緒、Q8_0 和 Flash Attention。
- icache 先測基準，再依序測單執行緒、Q8、Q4。irev 先測單執行緒，再測基準。irep 先測基準再測單執行緒。ifast 依序測 Q8、基準與組合設定，irecheck 反轉順序。

每題和同輪基準配對後取增益中位數。生成速度含思考，整題秒數從送出請求算到結束。模型可能生成不同的內容與長度，因此整題加速和生成速度不同。逐字相同僅比對可見回答。

| 輪次 | 設定 | tokens/秒 | 生成增益 | 整題秒數 | 整題速度增益 | 五題生成 tokens | 逐字相同 |
|---|---|---:|---:|---:|---:|---:|---:|
| icache-ink | base | 32.31 | 0.0% | 9.578 | 0.0% | 1341 | 5/5 |
| icache-ink | ds2single | 42.32 | 30.97% | 7.659 | 3.94% | 1552 | 1/5 |
| icache-ink | ds2main8flashon | 43.52 | 34.79% | 8.943 | -1.01% | 1708 | 3/5 |
| icache-ink | ds2main4flashon | 40.86 | 26.43% | 9.054 | 5.79% | 1648 | 1/5 |
| irev-ink | ds2single | 41.14 | 28.38% | 7.772 | 0.38% | 1552 | 1/5 |
| irev-ink | base | 32.31 | 0.0% | 9.578 | 0.0% | 1341 | 5/5 |
| irep-ink | base | 32.3 | 0.0% | 9.579 | 0.0% | 1341 | 5/5 |
| irep-ink | ds2single | 41.49 | 28.38% | 7.706 | 0.64% | 1552 | 1/5 |
| ifast-ink | ds2main8flashon | 43.51 | 35.81% | 8.911 | -0.39% | 1708 | 3/5 |
| ifast-ink | base | 32.26 | 0.0% | 9.596 | 0.0% | 1341 | 5/5 |
| ifast-ink | ds2combo | 44.22 | 38.18% | 8.845 | 0.43% | 1708 | 3/5 |
| irecheck-ink | ds2combo | 43.5 | 35.89% | 8.833 | 2.59% | 1708 | 3/5 |
| irecheck-ink | base | 32.26 | 0.0% | 9.591 | 0.0% | 1341 | 5/5 |
| irecheck-ink | ds2main8flashon | 43.7 | 36.49% | 8.921 | -0.66% | 1708 | 3/5 |

## 速度和等待時間

單執行緒在三輪的生成增益為 30.97%、28.38%、28.38%。Q8 配置的三輪生成增益為 34.79%、35.81% 和 36.49%，但整題速度分別下降 1.01%、0.39% 和 0.66%。相較於原本五題共 1,341 tokens，Q8 首輪產生了 1,708 tokens，思考和回答較長。即使每秒產生更多 tokens，使用者仍可能等得更久。Q8 首輪與基準有三題可見答案逐字相同，基本檢查無法證明品質等同。

單執行緒搭配 Q8 的兩輪生成速度提升 38.18%、35.89%，整題速度提升 0.43%、2.59%。啟動器的選配問答模式採用此組合，手動指定的執行緒數優先。

## 如何使用

在 Radeon 8060S 的 32 GiB 顯存配置上，使用原版 IQ4_NL、8,192 視窗、llama.cpp 後端並已啟用 ROCm 草稿時，啟動器可讀取環境變數 `AGENTICOS_ROCM_DRAFT_PROFILE=chat`。此選配使用一條 CPU 生成執行緒、兩個草稿 token、Flash Attention 和 Q8_0 主模型快取。使用者明確指定的快取、Flash Attention 和草稿上限優先。移除變數即恢復原有的程式生成配置。啟動器已在 AMD 站台更新，未改動目前模型、既有開關或執行中的服務。

[逐題明細](matched-icache.csv) · [暖機與工具題](matched-icache-checks.csv) · [各輪彙整](matched-icache-summary.csv) · [跨平台生成比較](matched-overview.md)
