# 固定思考強度的取樣、快取與專家分配

承接[配置複測](matched-optimization.md)。本輪沿用[桌面題本與計時方式](matched-desktop.md)。Qwen4 為 low，Inkling 為 medium，逐筆核對 [重播工具](desktop-replay.md) 所產生的請求雜湊。速度增益為各題相對同輪基準的速度比中位數。生成量是五題的總 token 數，含思考。每題測一次，差距小的項目仍需重複驗證。

- qtune 在 RTX 4060 Ti 上測 Qwen4。基準關閉 MTP，候選使用 MTP 2、微批次 512、前 36 層專家放在 CPU。pin 將八條執行緒綁定到前八個邏輯 CPU，cpu 停用草稿後端取樣，kv 加上 Flash Attention 和 Q8 KV 快取。
- itune 在 Radeon 8060S 上測 Inkling IQ4_NL。基準為 Vulkan，候選為 ROCm 搭配 DSpark 2。bs 啟用後端取樣，cpu 停用草稿後端取樣，kv8 和 kv4 分別使用 Q8 和 Q4 草稿快取。
- nloop 在 RTX 4060 Ti 上測 Inkling IQ4_NL。基準為 CUDA 自動分配。g9bs 在 GPU 保留九層循環專家、微批次 64 並啟用後端取樣。ds2kv4、ds3kv4 保留七層循環專家，搭配 Q4 草稿快取，分別最多草擬兩個及三個 token。

| 輪次 | 設定 | tokens/秒 | 生成增益 | 整題秒數 | 整題速度增益 | 總生成量 | 逐字相同 |
|---|---|---:|---:|---:|---:|---:|---:|
| qtune-qwen | base | 39.93 | 0.0% | 4.003 | 0.0% | 663 | 5/5 |
| qtune-qwen | split2 | 50.75 | 26.97% | 3.354 | 37.97% | 636 | 1/5 |
| qtune-qwen | splitpin2 | 50.73 | 26.9% | 3.356 | 37.93% | 636 | 1/5 |
| qtune-qwen | splitcpu2 | 50.25 | 25.7% | 3.384 | 36.67% | 636 | 1/5 |
| qtune-qwen | splitkv2 | 48.21 | 20.61% | 1.675 | 61.15% | 346 | 1/5 |
| itune-ink | base | 32.27 | 0.0% | 9.59 | 0.0% | 1341 | 5/5 |
| itune-ink | ds2bs | 41.43 | 28.47% | 7.718 | -0.67% | 1552 | 1/5 |
| itune-ink | ds2cpu | 41.4 | 28.38% | 7.723 | -1.07% | 1552 | 1/5 |
| itune-ink | ds2kv8 | 40.6 | 25.88% | 7.872 | -1.07% | 1552 | 1/5 |
| itune-ink | ds2kv4 | 40.6 | 25.81% | 8.204 | -1.05% | 1552 | 1/5 |
| nloop-ink | base | 23.68 | 0.0% | 13.863 | 0.0% | 1497 | 5/5 |
| nloop-ink | g9bs | 29.25 | 23.44% | 11.2 | 23.78% | 1455 | 3/5 |
| nloop-ink | ds2kv4 | 27.96 | 18.08% | 11.714 | 18.35% | 1476 | 2/5 |
| nloop-ink | ds3kv4 | 26.39 | 11.28% | 12.495 | 10.95% | 1499 | 2/5 |

NVIDIA Qwen4 綁定 CPU 核心後速度接近原配置，停用草稿後端取樣也沒有改善。splitkv2 整題速度提升 61.15%，但五題總生成量從 663 降至 346，答案可見字數從 178 增至 194。相同思考強度下，模型仍會走不同長度的生成路徑。

AMD Inkling 的 ds2bs 生成增益最高，整題速度卻略降。NVIDIA Inkling 的 g9bs 比兩組草稿更快，但載入後可用顯存只剩 803 MiB。本輪各組均未達生成速度提升三成的門檻，保留目前預設值。

[逐題紀錄](matched-tune.csv) · [配對統計](matched-tune-summary.csv) · [暖機與工具檢查](matched-tune-checks.csv)

後續測試見[跨引擎與快取門檻](matched-engine.md)。
