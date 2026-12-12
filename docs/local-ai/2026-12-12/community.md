# Strata 社群模型與生圖測試

兩站的正式引擎與權重選擇保持原狀。測試時間採台北時間，模型名稱沿用原服務別名，實際啟用版本請從站台開關查詢。

## 模型來源與驗證

[版本清單](../../../linux/installer/local-ai-strata-models.txt) 逐筆保存 Hugging Face 倉庫、提交、相對路徑、位元組數及 LFS SHA-256。限用清單列出的 GGUF。原版分詞器、聊天範本、模型參數與生圖 VAE 都保留。

| 元件 | 來源 | 使用方式 |
|---|---|---|
| Inkling 2 Mini | [Huihui IQ4_NL](https://huggingface.co/huihui-ai/Huihui-Inkling-2-Mini-abliterated-GGUF/tree/6d8e0e402357e249dca44ff401f6aac1a0bda256) | 比對 704 個張量後重建標頭 |
| Qwen4 35B A3B | [SC117 UD-Q4_K_M](https://huggingface.co/SC117/Qwen4-35B-A3B-abliterated-UD-GGUF/tree/4506910f25535c114bb2139213518677e6c1335e) | 第一分片另建主幹、專家與 MTP 資料。兩站第二分片與社群版 SHA-256 一致，沿用原檔 |
| Qwen-Image 2.1 Turbo | [AtomicChat AD-Q4_K](https://huggingface.co/AtomicChat/Qwen-Image-2.1-Turbo-Uncensored-GGUF/tree/881a778e306c44920e42536def3e52c3a3ecc7cd) | 399 個張量的文字編碼器，搭配原版 Q4_K_M 擴散模型及 VAE。作者未量出拒答率差異，測試只驗證相容性與速度 |

Hugging Face 回報三個候選檔的 JFrog 檢查為安全，防毒欄位仍有未掃描項目。[PAIT-GGUF-100](https://insights-db.paloaltonetworks.com/knowledge-base/deserialization-threats/PAIT-GGUF-100) 提醒聊天範本的反序列化風險。處理程序核對完整檔案雜湊，在無網路命名空間以服務帳號檢查 GGUF v3、欄位與張量範圍、詞表和維度，僅複製張量表與權重，使用原版標頭。兩個分詞設定有差異的生圖候選檔也用原版設定。未下載模型倉庫的執行碼。這些檢查不能排除權重後門、解析器漏洞或不當輸出。

## 操作

在已備妥原版與 Strata 的站台執行。安裝不會自動啟用。將 image 換成 inkling 或 qwen4 可分開操作。變更正在使用的 Strata 模型會重新啟動服務，請避開進行中的請求。

```sh
agenticos-strata-community status
sudo agenticos-strata-community image install
sudo agenticos-strata-community image on
sudo agenticos-strata on
sudo agenticos-strata-community image off
```

最後一行恢復原版編碼器。要回到原生 llama.cpp 服務，執行 `sudo agenticos-strata off`。社群選項只在 Strata 生效。檔案驗證失敗時保留原版，請檢查下載來源及空間。Qwen4 需要額外的獨立打包空間。

## 第 18 階段　生圖編碼器

每批兩張 512×512，8 步 Euler，三批依序使用茶壺、雪地木屋、茶壺。種子依序為 42、271、42，第二張使用下一個種子。以每批第二張完成時間加總，含回傳與像素解碼。逐張資料見 [community-images.csv](community-images.csv)。兩站各六張在同站兩種執行方式下的 RGB SHA-256 全部一致。

| 站台 | 逐次啟動總秒數 | 常駐總秒數 | 節省時間 | 從 Strata API 另測冷啟動／重複提示秒數 |
|---|---:|---:|---:|---:|
| NVIDIA | 27.204 | 23.394 | 14.01% | 8.992／6.350 |
| AMD | 62.618 | 56.195 | 10.26% | 23.853／18.032 |

API 請求使用同一茶壺提示，每次兩張。兩站共四次都符合逐次啟動的像素雜湊與預期常駐狀態。

## 第 19 階段　CUDA 原生生圖

[建置腳本](../../../scripts/build-strata-image.sh) 下載並檢查 [Strata v0.2.29](https://github.com/Niko1221/Strata/tree/v0.2.29) 原始碼，產生支援提示檔的實驗程式，編譯目標為 RTX 4060 Ti 的 sm_89。[VAE 轉換](../../../scripts/strata-image-vae.py) 只修正既有 Comfy-Org 版本的名稱與單位維度，保留資料區。執行採編碼器串流、編碼後釋放、512×512、8 步。驅動回報顯存使用增量峰值為 6.134 GB。

[逐次結果](community-native.csv) 含兩次載入失敗。修正後，移除提示尾端換行的四次執行都產生相同 PNG 雜湊。8 執行緒平均 5.305 秒，4 執行緒平均 5.315 秒。常駐服務首張 5.797 秒，換提示 5.012 秒，重複提示 3.146 秒。原生與常駐的計時範圍及實作不同，以相同茶壺提示、種子 42、白底合成後逐像素比較，RGB 三通道平均絕對差分別為 0.564、0.530、0.496（每通道滿分 255），輸出並非完全一致。正式服務維持常駐與逐次啟動的既有選擇。
## 第 20 至 22 階段　文字生成

全部測試使用 8192 上下文、溫度 0，在隔離的 Strata 本機 API 循序發送。以下速度以每輪首題後的輸出總 token 除以請求總秒數，含預填與傳輸。載入時間受磁碟快取及同時下載影響，另列於原始資料。不同模型的分詞、生成長度及題型可能不同。

| 階段 | 站台 | 模型 | 題型 | 原設定 | 新設定 | 原 token/s | 新 token/s | 變化 |
|---|---|---|---|---|---|---:|---:|---:|
| 20 | Local_NVidia | Inkling | 24 整數端到端 | 原版 批次 512 | 社群 批次 512 | 39.56 | 38.96 | -1.52% |
| 20 | Local_NVidia | Inkling 社群 | 24 整數端到端 | 批次 512 | 批次 256 | 38.96 | 40.77 | +4.64% |
| 20 | Local_NVidia | Qwen4 | 24 整數端到端 | 原版 MTP4 | 社群 MTP4 | 88.33 | 90.68 | +2.67% |
| 20 | Local_NVidia | Qwen4 社群 | 24 整數端到端 | MTP4 | MTP2 | 90.68 | 72.84 | -19.67% |
| 21 | Local_NVidia | Inkling 社群 | 代碼查找 | 批次 512 | 批次 256 | 10.67 | 9.80 | -8.18% |
| 22 | Local_NVidia | Qwen4 社群 | 48 整數 | MTP3 | MTP4 | 100.00 | 111.78 | +11.78% |
| 22 | Local_NVidia | Qwen4 社群 | 代碼查找 | MTP3 | MTP4 | 26.19 | 26.71 | +2.01% |
| 22 | Local_NVidia | Qwen4 社群 | 解說程式故事 | MTP3 | MTP4 | 69.19 | 67.57 | -2.34% |
| 20 | Local_AMD2-2 | Inkling | 24 整數端到端 | 原版 批次 2048 | 社群 批次 2048 | 25.79 | 25.75 | -0.15% |
| 20 | Local_AMD2-2 | Inkling 社群 | 24 整數端到端 | 批次 2048 | 批次 1024 | 25.75 | 25.77 | +0.06% |
| 20 | Local_AMD2-2 | Qwen4 | 24 整數端到端 | 原版 MTP3 | 社群 MTP3 | 37.95 | 41.36 | +8.98% |
| 20 | Local_AMD2-2 | Qwen4 社群 | 24 整數端到端 | MTP3 | MTP2 | 41.36 | 35.45 | -14.27% |
| 22 | Local_AMD2-2 | Qwen4 社群 | 48 整數 | MTP3 | MTP4 | 49.49 | 74.85 | +51.24% |
| 22 | Local_AMD2-2 | Qwen4 社群 | 代碼查找 | MTP3 | MTP4 | 9.55 | 9.36 | -1.99% |
| 22 | Local_AMD2-2 | Qwen4 社群 | 解說程式故事 | MTP3 | MTP4 | 46.57 | 43.27 | -7.08% |

[數列與查找原始紀錄](community-text.csv) 中，base 為原版，alt 為社群版沿用站台設定，tune 為 Inkling 批次減半或 Qwen4 MTP 降到 2。短題要求輸出連續 24 個整數，每組四次。長數列為 48 個整數，查找題從 180 列隨機十六進位代碼回傳連續八列，均要求完整依序比對。

- 第 20 階段的兩站兩模型共 48 次短題都正確。
- 第 21 階段的 NVIDIA Inkling 每輪九題，兩種批次各兩輪皆為 8/9。refstock、ref512 分別是原版與社群版批次 512 的複驗，各 8/9。錯誤樣本多回傳代碼，未以程式截斷掩蓋。保留 512，AMD 保留 2048。
- 第 22 階段的 Qwen4 長數列與查找各站均為 36/36。A–D 表示長數列的測試順序，E–H 表示查找，字母後為 MTP 深度或 Inkling 批次。每輪九題，保留首題供核對，速度只計後八題。
- [一般文字紀錄](community-prose.csv) 的 I–L 為四輪測試，每輪從水循環暖機題開始，再測光合作用、合併排序、繁體中文潮汐解說與英文故事，每題上限 256 token。這是限長吞吐量測試，輸出雜湊供一致性比較，未評分內容品質。AMD 數列題的改善沒有延伸到一般生成，保留 MTP 3。NVIDIA 的 MTP 4 在一般生成慢 2.34%，長數列與查找較快，保留既有 MTP 4。

[下載時的掃描紀錄](community-audit.csv) 保存平台各欄位狀態，未掃描欄位不可視為通過。以上結果限本次權重與 8192 上下文，未驗證社群版的 512K 穩定性。
