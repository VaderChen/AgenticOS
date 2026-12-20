# 自動時區和裝置時間

在「系統設定」開啟「日期與時間」的「時區設定」。選擇「跟隨裝置時區」可預覽自動判定的城市、日期與 UTC 時差。關閉開關並選擇城市後，按確認即可固定時區。返回自動模式時仍可預覽裝置時間，按取消則維持上一次設定。

## 判定順序

1. 手動指定的城市優先。切回自動時，系統不會把上次手動選擇當作裝置城市。
2. Mac App 和 iPad App 從原生系統讀取時區名稱、規則與當前偏移。使用者空間單獨執行時可讀取主機時區檔。主機沒有提供完整規則時會退回當前偏移。
3. Linux 開機時先看裝置時區和 `TZ`，再查看 `/etc/localtime` 的連結、`/etc/timezone` 和有效的本機時區檔。可以在 `/etc/timezone` 指定 IANA 名稱，例如 `Asia/Taipei`。精簡安裝即使沒有 tzdata，仍能由內建規則取得當季偏移。系統不會單憑 UTC+8 把上海或新加坡改成台北。
4. 缺少資料的安裝先使用台北。網路校時服務取得 IPv4 或 IPv6 預設路由後，在背景試查一次，失敗時等 30 秒再試一次。裝置時區明確、手動設定、停用網路定位或偵測到常見的 VPN 介面時會略過。系統也會檢查 Linux 的 `tun_flags`，以辨識重新命名的 TUN 或 TAP 介面。收到網路回覆後再次檢查手動設定、停用檔與隧道狀態。NTP 仍獨立同步系統時間。

## 網路定位與隱私

自動查詢使用 [IPWHOIS 的 HTTPS 介面](https://ipwhois.io/documentation)，對方可見連線的對外 IP。僅請求成功狀態、國家或地區代號、時區名稱與 UTC 偏移。以 IANA 地區對照表與當季偏移驗證，結果不相符時維持原值。系統只把時區名稱和規則寫入本次開機的 `/run/agenticos-network-zone`。網路出口可能與所在地不同，VPN 也不一定能識別。需要固定城市時請使用手動模式。

管理員可建立空檔 `/etc/agenticos/no-network-zone` 停用開機時的網路定位，重啟桌面後生效。刪除該檔可恢復。自行執行 `locate` 仍會送出一次查詢。更換所在地後可重新啟動系統，讓裝置及網路來源重新判定。

## 本機查詢

```sh
agenticos --time-zone
agenticos --time-zone --json
agenticos --time-zone locate
agenticos --time-zone locate --json
```

前兩項為離線查詢。JSON 回傳 `zone`、`source`、`offset_seconds`、`local_time`。僅有 POSIX 規則而缺少可信的城市名稱時，`zone` 可為 null。來源 `manual` 代表手動，`device`、`TZ`、`localtime`、`timezone` 指裝置或系統設定，`default` 代表預設，`network` 代表通過驗證的網路推估。

`locate` 僅列出目前網路推估的時區，不更動設定。`refresh` 由 Linux 的校時服務執行，只有來源為預設且符合上述條件時才寫入暫存。套用新時區後會重新計算桌面鬧鐘、通知和時間預覽。既有終端機和長時間執行的程式會保留啟動時的環境，需要時請重新開啟。

### 檢查是否誤判

使用 `agenticos --time-zone locate --json`，一次取得本機設定及網路推估。Mac 可直接執行 `AgenticOS.app/Contents/MacOS/AgenticOS --time-zone locate --json`，或使用套件內的 `Contents/Helpers/agenticos-apple-tools`。以上指令都只查詢一次，不會寫入設定或網路暫存。無法連線或無法驗證回覆時，指令會回傳錯誤。

在自動模式下，桌面傳給終端機的 POSIX 規則會沿用桌面的城市與判定來源。若暫時指定 IANA 城市，例如 `TZ=Asia/Shanghai agenticos --time-zone --json`，就會顯示上海與來源 `TZ`，即使桌面推估的台北也使用同一規則。這只影響該次指令。

結果的 `zone`、`source` 和 `offset_seconds` 描述本機時區，`network` 內含經驗證的時區與時差。兩者以同一個時間點比對。

| `comparison` | 意義 |
| --- | --- |
| `match` | 本機有獨立來源，時區與當前時差均相符 |
| `different_zone` | 時差相同，時區不同。例如本機上海、網路台北 |
| `different_offset` | 當前時差不同，請核對裝置時區及網路出口 |
| `offset_only` | 本機只有相符的時差，無法確認城市 |
| `no_independent_source` | 本機沿用預設值或先前的網路推估，缺少獨立來源 |

時區相符只表示兩個來源一致。若旅途中使用公司 VPN，或行動網路從其他地區連出，仍應以裝置設定及所在地為準。
