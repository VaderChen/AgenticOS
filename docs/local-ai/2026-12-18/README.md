# Radeon 8060S 調整至 48 GiB 顯存後的回答速度

2026 年 12 月 18 日在 AMD2-2 實機確認顯存為 49,152 MiB。等常駐推論服務閒置且釋放顯存後，依序單獨執行四組測試。沿用[前輪](../2026-12-12/matched-overview.md)首頁的兩組最佳化設定，不重新挑選最快的一輪。此處量測的是指定推論設定，桌面目前啟用的設定可能不同。

| 模型與思考強度 | 原生 → 最佳化（tokens/秒） | 逐題速度增益中位數 | 整題中位數（秒） | 首字中位數（秒） |
|---|---:|---:|---:|---:|
| Qwen4 35B A3B · low | 46.8 → 64.8 | +38.4% | 1.48 → 1.14 | 0.85 → 0.59 |
| Inkling 2 Mini · medium | 32.2 → 45.7 | +41.8% | 9.58 → 7.66 | 8.26 → 7.26 |

前次最佳化分別為 66.4 與 45.2 tokens/秒。每個設定只跑一輪，無法單獨歸因於顯存變動。閱讀速度、圖片與 NVIDIA 數據未重測。

## 測量與核對

- 每組先暖機一次、測量相同五題，再驗證一次模擬工具選擇，未執行工具。固定種子 112、溫度 0、輸出上限 2,048，串流含思考。速度與整題時間各自取五題中位數。增益取每題最佳化與原生速度之比的中位數再扣除 1，首頁從原始數字直接四捨五入。
- 20 筆回答皆正常結束並通過基本檢查。每個模型有 1 題的原生與最佳化答案雜湊相同，輸出長度也會變化。Inkling 逐題整題速度增益中位數只有 0.53%，不能將生成速率增益直接解讀為等待時間縮短幅度。
- 兩組各自核對模型、模板、輸入 token 數與請求雜湊。全部 28 次請求與前輪相符。Inkling 前輪對模板檔取雜湊，本輪使用伺服器回報的模板字串。已核對差異僅為檔尾一個換行。
- 原生均採 Vulkan llama.cpp。Qwen4 視窗 16,384，最佳化採 Vulkan 圖形佇列與 MTP 2，接受 296 / 432 個草稿 token。Inkling 視窗 8,192，最佳化採 ROCm、DSpark 2、Q8_0 草稿及單執行緒，接受 962 / 1,602 個。兩組最佳化均啟用 Flash Attention，K 使用 FP16、V 使用 Q8_0。測試結束後已還原裝置群組，未切換常駐模型。

## 重測

在安裝相同模型、推論執行檔及 ROCm 的 48 GiB 測試機上，以具有 GPU 存取權的推論帳號執行。使用新的輸出目錄，確保推論服務閒置。保留同目錄下的 [測程](../../../scripts/benchmark-local-desktop.py) 與[題組](../../../scripts/local-desktop-prompts.json)。

```sh
set -e
for pair in "qwen base" "qwen optimized" "ink optimized" "ink base"; do
    python3 -I scripts/benchmark-local-radeon.py ${pair} results
done
```

[逐題原始值](radeon.csv) 合併四份主表，只保留一行欄名。[串流時間](radeon-phases.csv) 另含暖機與工具檢查。[彙整表](radeon-summary.csv) 可在專案根目錄重建。

```sh
python3 scripts/summarize-local-dispatch.py --require-matched docs/local-ai/2026-12-18/radeon.csv
node tests/local_ai_site_smoke.mjs
```
