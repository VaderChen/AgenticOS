# WebView 跨客體 GPU 實機測試

此測試把沙箱中的 WPE WebKit 連到實體 GPU，檢驗 WebGL 1、WebGL 2、Canvas、CSS 混色，以及觸控事件到下一張畫格的完整路徑。兩組都從同一份唯讀 Linux 根磁碟啟動，使用相同的 WebKit 執行檔、頁面和視窗大小。預設先跑 Mesa 軟體繪圖，再跑 VirGL。

客體的 `relay.c` 以 Linux Unix domain socket 接收 Mesa 的請求。每個測試連線獨占一條 virtio-serial 通道。vtest v0 會在通道內傳輸內容，適用於客體與宿主分屬兩個 Linux 核心的情境。WebKit 以唯讀方式將單一 socket 掛入內容程序的掛載命名空間。客體的網路介面維持關閉。

橋接在協商後以兩個 8 KiB 的緩衝區各自排程命令和回覆。當其中一端暫時讀不動，另一方向仍可傳送。已連線的工作階段可保持閒置，測試程序的執行期限由主控程式管理。可在 Linux 以 `cc -O2 -pthread tests/webview_virgl/relay_smoke.c -o /tmp/virgl-relay-smoke` 建置測程，再執行 `/tmp/virgl-relay-smoke`。它會逐方向塞滿傳輸，再核對回覆及整份 512 KiB 資料。

WebKit 要求在建立網頁程序前準備好要掛入的路徑。測試會先確認 socket 存在，再建立 WebKit 上下文與網頁。[WebKit 沙箱掛載 API](https://webkitgtk.org/reference/webkit2gtk/stable/method.WebContext.add_path_to_sandbox.html)

P10 的宿主轉接程式在私有掛載命名空間準備 KGSL、ION 與 gralloc，再以 UID 65532 執行 VirGL 工作程序。QEMU 與 WebKit 使用 UID 65534。兩者均禁止取得新權限。宿主轉接程式位於 `p10-renderer.c`；在其他機型實測時，需提供該機型的宿主後端。P10 使用 GLES，WebView 的顯示輸出仍經共享記憶體畫格回到 AgenticOS。

## 建置

在有 Docker、Zig、bsdtar 與 curl 的建置主機執行下列指令。首次建置會下載並核對 SHA-256 固定的 Termux 測試程式。若手邊有與機上客體相同版本的 ARM64 WebKit 建置容器，可用 `WPE_BUILDER_IMAGE` 指定。

```sh
tests/webview_virgl/build.sh
```

測件位於 `build/webview-virgl-smoke/webview-virgl.tgz`。若要重跑外部計算機測程，建置時以 `CALCULATOR_PROBE` 指向相容的 ARM64 可執行檔；其參數應為 QEMU 啟動器，並接受 `QA_W`、`QA_H` 設定。

## 實機驗證

將建置的封包及 `run-p10` 複製到已安裝 AgenticOS WebView 客體的 TB-X705F。在平板的管理主控台執行下列指令。兩個參數分別選擇軟體及 GPU 測試，可調整順序。若有附加計算機測程，另可選用 `calc:gpu`、`calc:soft`。

```sh
sh /tmp/run-p10 /tmp/webview-virgl.tgz graphics:soft graphics:gpu
```

`graphics:gpu-serial` 和 `calc:gpu-serial` 關閉 Mesa 的 Gallium 與 OpenGL 背景提交執行緒，保留硬體繪圖。可與預設 GPU 設定交錯量測，`MESA_THREADS` 會記錄客體取得的設定。各輪都會輸出 `RESULT`，整組結束後會回傳第一個失敗碼。

```sh
sh /tmp/run-p10 /tmp/webview-virgl.tgz graphics:gpu graphics:gpu-serial graphics:gpu-serial graphics:gpu
```

讀取各輪的「可操作首幀」、「單次點擊到畫面更新」、繪圖能力位元與 WebGL 指紋。完整功能的標記為 `ff`，CSS 混色應為 `ff00ff`。指紋依 Mesa 與 GPU 能力而異；需同時核對宿主建立上下文、客體的轉接流量以及測頁顏色。測試結束或正常中止時會回收工作程序與該次測試目錄。

這是供開發者執行固定測頁的實驗。正式啟用前，宿主仍需以系統服務監督資源上限與連線重建，並驗證 GPU 中斷時 WebView 可自動恢復。已安裝 Chrome 使用獨立引擎，效能須另外量測。

2026 年 12 月 3 日的 P10 三輪繪圖測頁均取得完整的八項能力。兩輪完成點擊，另一輪在更新畫面時，VirGL 的資源讀回範圍檢查拒絕請求並中斷連線。計算機以軟體／GPU 各冷啟動兩次皆可操作，首幀中位數為 102.25／71.47 秒，點擊到第一個結果為 6.29／2.60 秒。GPU 與軟體畫格中約 0.56% 的像素有差異。正式版本仍使用原有後端。

雙向緩衝版在同一台 P10 三輪都取得完整的八項繪圖能力，GPU 首幀分別為 77.42、78.87、73.86 秒。第一輪點擊至畫面更新為 1.65 秒，另外兩輪分別在資源讀回與命令解析中斷。相同測試頁的單輪軟體對照為 118.70 秒可操作，點擊至畫面更新為 7.07 秒。這組測試可確認 GPU 執行與傳輸功能，正式啟用仍需排除點擊後的中斷。

追加的 P10 對照中，預設 GPU 設定有兩輪取得完整繪圖能力，但兩輪都在點擊後中斷。關閉 Mesa 背景提交的三輪有一輪完成點擊，耗時 1.32 秒。再加上 `VIRGL_DEBUG=sync,xfer` 的單輪測試在可操作畫格出現前中斷。比對其中兩次失敗的客體送出資料與 QEMU 寫入資料，兩輪開頭的 64 KiB 與 72 KiB 校驗值分別一致。這些結果保留了可重現的測試方式，正式版目前使用軟體繪圖。[Mesa VirGL 設定](https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/%2B/c1ca2c890eb8a6a3a2ea61011b635f62bf2d2e98/src/gallium/drivers/virgl/virgl_screen.c)
