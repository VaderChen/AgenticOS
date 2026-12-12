# 單次生成效能對照

[跨平台繪圖資料](matched-overview.csv)的每一列包含測量單位、基準值、實測值、增益和來源。生文用 tokens/秒，生圖用秒。兩種增益都以正值表示較快。試驗包含選配功能，實機沿用使用者的開關狀態。

## 同一設定能否達到三成

[同一設定的對照表](matched-joint.csv)以同一平台、模型和思考強度為一組。對每個設定取生成與整題速度增益中較低的一項，再選出該項最高的測試輪次。兩項都達到 30% 才標示「是」。生圖只比較首張速度。這是單輪觀察結果，未保證每題或複測均有相同增益。

首頁依生成速度選擇設定，另列出該輪原生與最佳化的整題時間中位數。若重視整題完成時間，可參考[微批次與快取精度測試](matched-microbatch.md)、[Q5 微批次與 CPU 調度](matched-latency.md)、[草稿長度與大小](matched-draft-size.md)和同一設定的對照表。

## 文字問答

兩台都開啟思考。Qwen4 35B A3B 使用 low，Inkling 2 Mini 使用 medium。Qwen4 模板拒絕 medium，不跨模型比較思考效率。各題獨立送出，固定題本與工具，暖機後計分。報表先逐題計算速度比再取中位數，直接用顯示的兩個中位數相除可能不同。

- [NVIDIA 跨引擎](matched-engine.md)以原生 llama.cpp 無草稿為基準。Qwen4 比較兩輪快取門檻，Inkling 比較未額外限制思考長度的 PolyStrata。
- [AMD Qwen4](matched-optimization.md)用同輪 Vulkan 無草稿和開啟 MTP 的結果配對。
- [AMD Inkling](matched-icache.md)比較 Vulkan 無草稿和不同 ROCm 草稿配置。

[分段計時與精度複測](matched-phases.md)記錄從送出請求到首段思考、首字及整題結束的時間，排除未觀察到思考的整組結果。[快取精度、微批次和草稿長度](matched-asym.md)記錄後續複測與可選設定。

## 生圖

[原始實驗](single-placement.md)比較每次重新啟動的標準模式和常駐快速模式。首張和第二張使用不同提示，兩者都實際生成。原版測 512 與 1024 正方形，越獄版測 512。每種組合只有一組兩張，未做人工畫質評分。快速模式會改變像素。速度增益按基準秒數除以快速模式秒數再減一計算，例如從 6 秒降到 4 秒，速度增加 50%，等待時間減少三分之一。

## 重建彙整表

[AMD 混合精度測試](matched-mix.md)說明最高生成速度和最短等待時間的差別。從專案根目錄執行下列命令，可從各輪統計重建繪圖資料。工具會檢查同輪基準、測試題數、首張與第二張的種子配對，以及生圖秒數和速度增益是否一致。

```sh
python3 scripts/summarize-local-generation.py docs/local-ai/2026-12-12 > docs/local-ai/2026-12-12/matched-overview.csv
python3 scripts/summarize-local-generation.py docs/local-ai/2026-12-12 --joint > docs/local-ai/2026-12-12/matched-joint.csv
python3 tests/local_ai_overview_smoke.py
node tests/local_ai_site_smoke.mjs
```
