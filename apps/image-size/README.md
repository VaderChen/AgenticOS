# 圖片尺寸計算器

輸入原圖和目標尺寸，選擇九宮格對齊位置，即可比較完整放入與裁切填滿兩種版面。藍色區域表示保留的畫面，斜線區域表示留白或裁掉的部分。計算器只使用尺寸，不會讀寫圖片。

例如將 4032 × 3024 的照片置中放入 1920 × 1080 的投影片。

- 完整放入會得到 1440 × 1080 的畫面，左右各留 240 像素。
- 裁切填滿會取原圖中央 4032 × 2268 的範圍，上下各裁去 378 像素，再縮放到投影片大小。

## 終端機與本機 MCP

```sh
agenticos --image-size 4032x3024 1920x1080
agenticos --local-tool image_size_calc '{"source":"4032x3024","target":"1920x1080","anchor":"center"}'
```

每邊可輸入 1 至 100000 的整數，分隔符號支援 x、X 或 ×。命令列最後一個對齊參數預設為 center。MCP 呼叫需指定 `anchor`，可選 top-left、top、top-right、left、center、right、bottom-left、bottom 或 bottom-right。

`fit_in_target` 使用目標座標，`crop_in_source` 使用原圖座標。兩者的 x、y 是矩形左上角，width、height 是矩形大小，right、bottom 是右方與下方剩餘像素。尺寸四捨五入至整數，至少保留一個像素。置中遇到奇數餘量時，右側或下側多分一個像素。

## 列印尺寸

按「列印」切換試算模式。輸入原圖像素、紙張寬高與目標 PPI，可選 A3、A4、A5、10 × 15 公分及 13 × 18 公分。按紙張旁的旋轉按鈕可交換寬高。紙張每邊接受 1 到 5000 的整數毫米，PPI 接受 1 到 9600 的整數。計算以紙張全幅為準，如果有印表機邊距，請輸入扣除邊距後的可印範圍。

```sh
agenticos --image-size print 3000x2000 297x210 250
agenticos --local-tool image_print_size '{"source":"3000x2000","paper":"297x210","ppi":"250"}'
```

MCP 的 `image_print_size` 接受相同的三個字串參數。範例中原圖按 250 PPI 列印時為 304.8 × 203.2 毫米（`print_mm`），橫向 A4 滿版至少需要 2924 × 2067 像素（`required_px`）。完整顯示（`fit`）可達 256 PPI，裁切填滿（`fill`）只有 241 PPI。有效 PPI 取整數部分，`meets_target` 表示該模式能否達到指定解析度。此功能只計算版面，不會送出列印工作。
