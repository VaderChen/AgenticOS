# 磨砂面板的 GPU 取樣與混色

Vulkan 與 Metal 都以 8×8 像素為一組。只有接近外緣的工作組需要重新計算折射後的格點範圍。中央區域固定共用四個格點，每個格點先對 3×3 背景取樣，再混入面板色。顆粒仍以桌面絕對位置計算，移動視窗時保留既有外觀。

原生 Metal 原先在開啟折射時為中央工作組保留四行四列。現在中央只計算兩行兩列，背景讀取由 144 次降至 36 次。邊緣最多跨兩個相鄰網格，加上插值所需的相鄰格點，各軸最多三點。一般面板與影片面板的共享陣列都從 16 個 uint3 縮至 9 個。這是著色器的取樣次數及陣列長度，實際記憶體傳輸量還取決於 GPU 快取與配置方式。

Vulkan 將紅、藍分放在同一個整數的高低 16 位元，綠色獨立處理。每個色頻的加權和 n 在 0 至 65025 之間。令 t = n + 128，整數式 `(t + (t >> 8)) >> 8` 等於 `(n + 127) / 255` 的整數商。最大中間值為 65407，不會進位到相鄰色頻。水平與垂直插值仍分別捨入。

## 驗證

在專案根目錄執行。Vulkan 需要 C 編譯器、Vulkan 標頭、glslangValidator 及可用的 Vulkan 驅動。macOS 可使用 Homebrew 的 MoltenVK。

```sh
sh tests/graphics_glass_pixels_smoke.sh --bench
OPTIMIZE_SPIRV=1 sh tests/graphics_glass_pixels_smoke.sh --bench
```

省略 `--bench` 可單跑 96 組逐像素比對。測試涵蓋不滿一組的窄面板、奇數尺寸、開關折射、六種不透明度及尾端防護值。基準測試另比對兩個尺寸，900×360 每輪合成 200 次，1920×1080 每輪合成 100 次。計時包含提交、等待和讀回，排除 CPU 參考值計算。

原生 Metal 測試使用 macOS 的 Xcode 與 Metal 工具鏈。

```sh
work=$(mktemp -d)
xcrun -sdk macosx metal -c apple-app/Native/iPadGraphics.metal -o "$work/ui.air"
xcrun -sdk macosx metallib "$work/ui.air" -o "$work/ui.metallib"
xcrun swiftc -O apple-app/Scripts/metal-glass-smoke.swift -o "$work/check"
"$work/check" "$work/ui.metallib" --bench
```

Metal 測試比對 72 組一般面板與 22 組影片面板，包括影片與前一個特效的索引。啟用計時後，1287×693 面板使用同一命令緩衝區的 100 次派送，回報 GPU 執行時間。這個數字不能直接和 Vulkan 的提交與讀回時間比較。

## Apple M4 Pro 測量紀錄

透過 MoltenVK 交錯測量改動前後版本，各取六輪平均耗時的中位數，單位為微秒。一般版使用 Linux 通用建置的 glslangValidator 參數，最佳化版對合成著色器加上 `-Os`。兩組測量時段不同。

| 編譯方式 | 尺寸 | 折射 | 改動前 | 改動後 |
|---|---|---|---:|---:|
| 一般 | 900×360 | 關 | 363.0 | 318.7 |
| 一般 | 900×360 | 開 | 313.4 | 315.2 |
| 一般 | 1920×1080 | 關 | 1042.0 | 1007.5 |
| 一般 | 1920×1080 | 開 | 1090.1 | 1013.6 |
| -Os | 900×360 | 關 | 222.2 | 185.8 |
| -Os | 900×360 | 開 | 219.1 | 173.8 |
| -Os | 1920×1080 | 關 | 561.5 | 410.0 |
| -Os | 1920×1080 | 開 | 556.8 | 437.1 |

一般版小面板開啟折射時慢約 0.6%。重測時主機負載造成的時間波動明顯，原生 Metal 的計時也不穩定。這些結果只描述該機器的單項工作，無法推算桌面幀率、iPad 或 Linux 實機效能。
