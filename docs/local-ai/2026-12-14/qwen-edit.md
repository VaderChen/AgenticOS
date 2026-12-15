# Qwen-Image-Edit 雙站改圖測試

![兩站改圖耗時中位數](qwen-edit.svg)

[原始秒數](qwen-edit.csv)涵蓋三組種子 248、482、927。第一、三組先跑 8 步，第二組先跑 4 步。每次從啟動 sd-cli 前計時至 PNG 寫入，未清除系統檔案快取。數據不含下載和網路往返，也不能用來預估常駐模型或其他尺寸的耗時。

採用 [ChrisColeTech 的 Qwen-Image-Edit 2511 Uncensored Q4_K_M](https://huggingface.co/ChrisColeTech/qwen-image-edit-uncensored-GGUF)，[安裝清單](../../../linux/installer/local-ai-qwen-edit.txt)固定版本和四個檔案的 SHA-256。Uncensored 為作者的版本標示。

兩站皆用 512 × 512、Euler、CFG 1、flow shift 3、記憶體映射與 Flash Attention。NVIDIA 使用 CUDA，部分權重存放於主記憶體。AMD2-2 使用 Vulkan。測試指令要求將白底左側紅圓改為亮藍色，保留右側綠方塊。12 張圖的圓心、方塊中心和背景取樣都符合預期。取樣步數減半可能影響細節，這次沒有評估複雜場景。

固定 4 步與種子 248，NVIDIA 額外啟用 VAE 直接卷積後由 16.71 秒變成 16.54 秒。單次差距小，保留原設定。AMD2-2 額外試用 ROCm 時未找到 rocm0，未列入比較。部署後另以 NVIDIA 桌面帳號經模型服務確認 CUDA 改圖，結果不列入上述計時。
