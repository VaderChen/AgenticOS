# 文生圖 GPU 計時

![兩站每張圖片耗時比較](generation.svg)

[下載各次計時 CSV](generation.csv)

測試使用固定的英文茶壺與檸檬提示，種子為 248、482、927。每個模型各跑三組配對，順序為基準、調整、調整、基準、基準、調整。每次由啟動獨立程序計時至寫出 512 × 512 PNG，包含模型載入，未清除作業系統的檔案快取。數值為三次成功執行的中位數，未涵蓋網頁傳輸和對話排隊。

|模型|站台與後端|基準|調整後|耗時變化|
|---|---|---:|---:|---:|
|UnCanny Chroma 1.3 Flash|NVIDIA CUDA|23.41 秒|12.48 秒|縮短 46.7%|
|UnCanny Chroma 1.3 Flash|AMD2-2 Vulkan|38.00 秒|21.29 秒|縮短 44.0%|
|ERNIE-Image-Turbo Q8|NVIDIA CUDA|12.47 秒|11.86 秒|縮短 4.9%|
|ERNIE-Image-Turbo Q8|AMD2-2 Vulkan|13.17 秒|13.26 秒|增加 0.7%|

兩組皆使用 8 步、CFG 1。調整組開啟記憶體映射與擴散模型 Flash Attention。NVIDIA 兩組均允許權重放在主記憶體，由 CUDA 運算。首次啟動時曾因常駐模型占用顯存而失敗，確認閒置並重啟本機模型服務後重測，失敗不計入成功耗時。部署後另由 NVIDIA 的 Agent 依序使用兩個模型，均回報 cuda0 並產生 512 × 512 PNG。

- [UnCanny Chroma 1.3 Flash](https://huggingface.co/dawncreates/UnCanny-Photorealism-Chroma-GGUF) 採 Q4_K_M 與 T5 XXL。調整組也將 Heun 改為 Euler，運算量和圖像細節會改變，無法把全部差異歸因於硬體加速。
- [ERNIE-Image-Turbo Q8_0](https://huggingface.co/unsloth/ERNIE-Image-Turbo-GGUF) 搭配公開的 [Ministral 3B Heresy Unfiltered Q8_0](https://huggingface.co/Abiray/Ministral-3-3B-Instruct-2512-Heresy-Unfiltered-GGUF) 及 Flux2 VAE，兩組均採 Euler。Unfiltered 是文字編碼器的版本名稱，主模型使用 Turbo 原版量化權重。
- AMD2-2 的 ERNIE 未測得加速。額外加入 EasyCache，閾值 0.25、範圍 0.2 至 0.85，三次耗時依序為 12.78、13.23、13.25 秒，中位數 13.23 秒，未採用這組快取設定。

測試提示詞為 `A studio photograph of a cobalt blue ceramic teapot on a light oak table, with a ripe yellow lemon beside it, soft light from a window on the left, beige background.`
