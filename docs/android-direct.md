# 直接執行 Android 應用程式

本文件保留舊版 `android-reference` 的實作與測試記錄。現行 ARM64 桌面整合請見 [Waydroid 視窗測試版](waydroid-mac.md)。

這是實驗性功能。一般桌面帳號可以啟動部分 APK 與 XAPK。只開啟可信任的檔案。檢查模式不驗證簽章，直接執行也沒有 Android 的完整應用程式沙箱、權限模型或服務環境。不要在測試程式輸入帳號、密碼或私人資料。

## 使用方式

```sh
agenticos --android --status --json
agenticos --android --check 範例.xapk --json
agenticos --android --direct 範例.apk --tap 480 405 --json
agenticos --android --direct 範例.apk --long-press 480 270 --json
agenticos --android --direct 範例.apk --tap 480 270 --back --json
agenticos --android --direct 範例.apk --swipe 810 300 120 300 --text '示範' --json
```

Linux 桌面可用檔案總管或 `agenticos --android 範例.apk` 開啟。偏好設定 `auto` 和 `direct` 都走內建路徑。原本選過其他執行器的帳號可用 `agenticos --android --set-engine direct` 切換。內建路徑不會在失敗後改送外部執行器。[舊版選裝方案](android-apk.md)仍可手動選擇。

`--direct … --json` 直接執行，輸出每次操作的畫面摘要、實際載入的 DEX 數、快取內的已編譯方法數、類別宣告與編譯方法的累計淘汰次數（`class_evictions`、`method_evictions`）、兩種快取計入的位元組數（`class_cache_bytes`、`method_cache_bytes`）、呼叫次數和最高呼叫深度 `peak_call_depth`。每個畫面的 `work_units` 統計自上一畫面以來的執行檢查次數，含一組操作中的多次輸入。座標以 960 × 540 為準。macOS 的一般開啟指令也輸出畫面摘要。Linux 視窗使用原有桌面通道。收到桌面受理回應，仍須觀察是否送出完整畫格。

在輸入事件前後可各加入一次 `--frame-png 新檔.png`，依序保存目前畫格，不覆蓋既有檔案。若操作會讓 Activity 結束，只在操作前要求截圖。`fully_drawn_at_work_unit` 記錄目前 Activity 第一次呼叫 [reportFullyDrawn](https://developer.android.com/reference/android/app/Activity#reportFullyDrawn()) 的累計工作量，未回報時為空值。它無法判定內容可用或影片已開始。另可查看對話框標題 `dialog_title`、已配置的物件格數 `object_slots` 與計費的資料量 `allocated_bytes`。

命令列可在預期畫格前指定 `--wait-view 0x5001`。十進位和十六進位的資源 ID 皆可使用。`--wait-view editor` 可等到可見且已啟用的文字輸入框出現。畫格報告中每個檢視的 `editor` 表示可編輯，`focused` 表示目前持有焦點。條件為控制項已掛接、未隱藏且排版範圍與畫面相交，無法偵測上層遮擋。命令列每次可送入 128 個事件，等待控制項和影片合計最多略過 96 幀。若要觀察較長的啟動流程，可使用 `--wait-ms 6000` 在前一畫格後等候六秒。每次可指定 1 到 10000 毫秒，計時等候合計最多 640 幀。兩類等候期間都會繼續派送工作及繪製，略過的總幀數記錄於 `waited_frames`。

用 `--frame-png 第一張.png --next-frame --frame-png 第二張.png` 可在同一個工作階段推進一幀。每次最多等候 16 毫秒，沒有待繪事件時直接推進。每輪派送即時工作，完成 128 件或累計 150,000 次執行檢查後，保留其餘工作到下次派送。只在一件工作完整返回時切換，重算同一幀的版面時不再消耗下一批工作。`pending_tasks` 是當下尚未取出的即時工作數，不含延遲、暫停中或等待畫格的工作。整體啟動和輸入的時間與執行額度仍有效。

### 本機互動檢視器

APK 在工作階段開始時讀取主機語言。macOS 採用系統偏好語言的第一項，AgenticOS 採用桌面系統語言。桌面語言不可用時依序檢查 LC_ALL、LC_MESSAGES 和 LANG，無有效值時使用 en-US。換語言後請重新開啟 APK。Java 的 Locale、LocaleList、Configuration、文字方向和主套件及附加套件的資源表共用這個設定。目前的語言資源表由各套件的主 APK 讀取，獨立語言分割檔尚未合併。翻譯取決於 APK 內含的資源，應用程式自身的語言偏好及伺服器回傳的內容也可能影響顯示。

如需比對翻譯，可在 APK 路徑及選用的 `--portrait` 之後、驗簽選項之前加上 `--locale ja-JP` 或 `--locale zh-Hant-TW`。省略即可恢復自動選擇。

預設只在本次執行保留 SharedPreferences。如需跨次保存，可在語系選項之後、`--verify-sdk` 之前指定 `--preferences 偏好檔路徑`。此功能要求驗簽，綁定主套件及隨附程式碼的套件名稱與簽署者。請使用個人專用目錄，檔案未加密，可能包含應用程式產生的訪客識別碼。最多 8 MiB，同一路徑只允許一個工作階段，正常結束才以新檔替換。不包含一般檔案、資料庫或主機帳號。

在已安裝 SDL2 與 pkg-config 的 macOS 或 Linux，可使用[獨立檢視器](../scripts/android/viewer.c)。以一般帳號執行，執行器選擇 auto 或 direct。預設畫面為 960 × 540。在 APK 路徑後、驗簽選項之前加上 `--portrait` 改為 540 × 960，應用程式的顯示資訊、佈局和觸控座標一併切換。視窗可縮放、點擊、拖曳、輸入文字，以 Return 提交或 Escape 返回。檢視器只負責輸入及影音輸出，不解析套件。以下命令預設離線。

```sh
mkdir -p build/android-direct
cc -std=c11 -Wall -Wextra -Werror -O2 scripts/android/viewer.c -o build/android-direct/android-viewer $(pkg-config --cflags --libs sdl2)
build/android-direct/android-viewer target/release/agenticos /path/to/app.apk
```

`--android-worker` 在 APK 路徑之後接受與 direct 命令列相同的驗簽、額外套件及網域選項。權限完全由啟動參數指定，無法從畫面通道加入。檢視器優先使用 [SDL 加速後端](https://wiki.libsdl.org/SDL2/SDL_RendererFlags)。加速後端支援預乘透明度混色時，自動在影音參數前加上 `--gpu-layers`。影片以原始尺寸送至獨立紋理，每次只上傳新影片畫格。GPU 依照 SurfaceView 的位置縮放，再疊上使用 CPU 繪製的介面。若不支援混色、需要額外裁切或有不透明度動畫，使用原有的合成方式。檢視器在參數尾端加上 `--stream-pcm`，讓混音器在畫格間傳送每塊 480 框的 48 kHz 雙聲道 S16_LE。每次依單調時鐘排入最多 100 毫秒的後續聲音，串流只會預送已寫入的樣本。既有 Linux 桌面未使用這個選項，仍由原有的音訊服務輸出。測試用 Sheepy Horn 點擊後確認本機通道可收到連續八個區塊，包含非靜音樣本。

有實際 GPU 且可啟動 SDL 視窗時，可離線執行[檢視器測試](../tests/android_viewer_smoke.c)。測試在隱藏視窗讀回混色結果，核對重用紋理、撤除圖層和 Unicode 輸入。此測試要求硬體後端，沒有 GPU 時請使用上方檢視器確認軟體備援。

```sh
cc -std=c11 -Wall -Wextra -Werror -O2 tests/android_viewer_smoke.c -o build/android-direct/viewer-smoke $(pkg-config --cflags --libs sdl2)
build/android-direct/viewer-smoke
```

### 選用套件驗簽與查詢

```sh
export JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
target/release/agenticos --android --direct build/android-direct/samples/com.google.android.youtube_1561325185.apk \
  --verify-sdk "$HOME/Library/Android/sdk/build-tools/36.0.0" \
  --with-apk build/android-direct/youtube/com.android.vending.apk \
  --with-apk build/android-direct/youtube/com.google.android.gms.apk --json
```

選用驗簽時，以一般帳號執行，僅使用信任的 SDK 和套件。[匯入程式](../src/bin/agenticos/android_direct/installed.rs) 在啟動前使用 JDK 17 執行 VerifyPackages.java，從 Android Build Tools 的 lib/apksigner.jar 呼叫 [ApkVerifier](https://android.googlesource.com/platform/tools/apksig/+/refs/heads/main/src/main/java/com/android/apksig/ApkVerifier.java)。依工作階段 API 28 檢查每個 APK 及分割檔，核對目前與歷代簽署憑證。來源戳記不列入套件簽署者。最多額外 8 個套件，含拆分共 96 個 APK，快照及拆分預算合計 1.5 GiB。一般直接執行不依賴 JDK 或 SDK。

`verified_packages` 列出驗簽後可查詢的套件。匯入不會安裝至主機，以 `--with-apk` 加入的套件提供唯讀清單資料、資源與簽章。[服務繫結](../src/bin/agenticos/android_direct/binding.rs) 支援本套件的啟動、停止、連線回呼、Executor 與解除繫結。服務的啟動要求各有序號，同一服務共用一個實例，最後一個啟動要求已停止且無繫結時回收。僅供查詢的外部套件無法啟動服務，拒絕的繫結記在 `unavailable_services`。內容提供者查詢支援多個授權名稱、停用狀態與中繼資料。可執行 [自製套件測試](../tests/android_packages_smoke.py) 核對驗簽與分割檔處理。

### 繪製與播放控制元件的測試範圍

[自製 APK 測試](../tests/android_activity_smoke.py)透過 SDK 建立測試用向量與動畫，在 Canvas 讀回初始和停止後的像素。支援 animated-vector 引用獨立的 vector 資源，以及 objectAnimator 對同名 path 的 pathData 進行插值。支援起始延遲、長度、線性、加速、減速及預設加減速曲線。尚未完整實作任意自訂插值器、多段動畫的播放順序和所有動畫屬性。另驗證 GradientDrawable 固有尺寸、繪製邊界與熱點分離、狀態圖示的光學邊界與切換、HSV 色彩轉換和相對版面規則的讀寫與複製。RelativeLayout 依水平、垂直方向分別排列相依元件，支援左右、上下、對齊、置中及依文字方向決定起點與終點。遇到 GONE 時沿相同規則尋找下一個可見元件。若仍找不到定位目標，且已指定 [layout_alignWithParentIfMissing](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/widget/RelativeLayout.java#924)，按該規則改以父層內緣定位並套用邊距。自製 APK 先加入相依的子檢視，再加入定位用的元件，檢查順序與實際位置。另測量 TextView 的 XML 固定寬高，並用公開棋鐘樣本確認視窗取回焦點並修改文字後，第一幀即按內容尺寸置中。

### 離線檢查服務 APK 的初始化

部分服務套件沒有啟用桌面入口。要檢查這類程式的啟動流程，可使用 `--application-only`。這個選項會執行受信任 APK 的程式碼，先由 SDK 驗簽，再建立主套件的 Application、呼叫 attachBaseContext 及 onCreate。完成後立即結束，不建立 Activity、不派送後續背景工作、不接受網域、偏好檔或觸控參數。省略 `--locale` 時使用系統語言。

```sh
export JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
target/release/agenticos --android --direct build/android-direct/youtube/com.google.android.gms.apk \
  --application-only --verify-sdk "$HOME/Library/Android/sdk/build-tools/36.0.0" \
  --with-apk build/android-direct/youtube/com.android.vending.apk --json
```

輸出 `application_only=true` 和 `executed=true` 代表主套件的 Application 初始化完成。`verified_packages` 只代表已驗簽且本次工作階段可查詢。`--with-code-apk` 可另外允許主程式載入指定套件的程式碼。這些操作都不會註冊常駐服務或把套件安裝到主機。離線初始化使用與獨立提供者相同的單次工作量上限，桌面啟動與互動仍使用原本的上限。

### Google 服務套件的安裝可行性

2026-12-22 在 macOS ARM64 使用本機兩份 APK 進行離線測試。Android SDK `apksigner verify --print-certs` 確認兩份 APK 當前簽署憑證的 SHA-256 同為 `f0fd6c5b410f25cb25c3b53346c8972fae30f8ee7411df910480ad6b2d60db83`。此值是憑證摘要，各 APK 自己的檔案摘要另見 YouTube 測試。服務數取自 `apkanalyzer manifest print` 的 application 直屬 service 宣告，包含預設停用的元件。

| APK | 版本碼 | 宣告服務數 | 目前實測 |
| --- | ---: | ---: | --- |
| Google Play 服務 `com.google.android.gms` | 265031013 | 397 | GoogleSettingsActivity 預設停用。以 `--application-only` 完成 Application 初始化，另將商店設為唯讀。系統語言為 zh-Hant-TW，載入兩個 ARM64 原生程式庫。 |
| Google Play 商店 `com.android.vending` | 85292100 | 116 | 已能查詢簽章、版本及清單。將商店當主套件、Play 服務設為唯讀時，商店的非同步初始化仍在建立訊息類別時拋出 NullPointerException。商店未完成啟動。 |
| Google 服務框架 `com.google.android.gsf` | — | — | 兩份 APK 皆宣告 READ_GSERVICES 權限。本機沒有這份 APK，未測試。權限宣告本身無法證明必須安裝該套件才能啟動。 |

[Google Play 服務說明](https://developers.google.com/android/guides/overview/)指出，用戶端程式庫會與 Play 服務應用程式的背景服務互動。現階段可以在單次工作階段使用已驗簽的套件及指定的程式碼。已通過下方的跨套件繫結測試。Play 服務的清單宣告 `com.google.uid.shared`，本執行器仍為每個套件分配不同 UID。未驗證帳號登入、推播、付款、商店安裝與更新。未預裝或隨專案散布這些 APK。[Google 的裝置認證規定](https://support.google.com/googleplay/answer/7165974?hl=zh-Hant)另有要求，單獨驗簽和初始化不會取得裝置認證。

### 跨套件服務與 Google 地圖

[服務繫結](../src/bin/agenticos/android_direct/binding/remote.rs)支援指定套件或元件的 Intent。安裝資料可供 resolveService 查詢。要在另一本機執行環境建立服務，必須以 `--with-code-apk` 明確授權已驗簽的套件。唯讀套件無法啟動服務。解析時核對 [service 宣告](https://developer.android.com/guide/topics/manifest/service-element)的啟用、匯出、權限和隔離設定。服務與同套件的 ContentProvider 共用 Application，以各自的 UID、類別、物件和系統屬性執行，不繼承呼叫端的網路授權。

動態廣播的 URI 規則與清單共用比對邏輯，可篩選指定套件事件。工作階段內的有序廣播依優先序派送，保留各接收者更新的結果碼、字串與附加資料。中止或沒有匹配者時仍執行指定的最終回呼。未提供跨套件廣播或 goAsync。執行器只在套件內辨識以自身套件名稱為前綴、明確宣告為 signature 且有申請的私有權限。此權限無法用於繫結其他套件的受保護服務。

依 [Android 繫結服務](https://developer.android.com/develop/background-work/services/bound-services)的流程呼叫 onCreate、onBind，再將 Binder 代理交給 ServiceConnection。解除最後一個連線後呼叫 onUnbind 並清理閒置服務。跨套件交易複製最多 1 MiB 的 Parcel，Binder 參照依偏移表轉換，核對呼叫者 UID。同步交易可用 [scoped-tls-hkt](https://docs.rs/scoped-tls-hkt/0.1.5/scoped_tls_hkt/) 在同一執行緒借用被呼叫者的直接來源，讓服務端透過已登記的 Binder 參照回呼原套件，回覆後還原交易身分。每個套件允許最多四層巢狀交易。交易結束後，命令列和桌面會在後續畫格依到期時間派送已啟動服務的工作。背景模組與同步查詢共用該套件尚未用完的一次性啟動額度，餘額不轉交前景。服務也可在建立、繫結、解綁、銷毀及背景排程期間透過先前取得的 Binder 參照回呼原用戶端。`remote_binder` 記錄繫結和雙向交易次數。沒有程序死亡通知，工作階段結束後不保留常駐服務。

[PackageManager.checkSignatures](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/services/core/java/com/android/server/pm/PackageManagerService.java#L5172-L5241) 依套件名稱或 UID 比對 SDK 已驗證的現任簽署者集合。相同回傳 0，不同回傳 −3，未匯入或未驗證回傳 −4。`EventLog` 不連接主機事件紀錄，寫入回報零位元組。

`PackageManager.getPermissionInfo` 可查詢 [Android 9 清單](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/res/AndroidManifest.xml)中的 456 項系統權限，以及已辨識的套件私有簽章權限。保護等級與旗標取自 [PermissionInfo](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/content/pm/PermissionInfo.java)。執行 `python3 scripts/import-android-permissions.py <清單檔案>` 可核對固定版本的 SHA-256 並重建 [權限資料](../assets/android-permissions.tsv)。查詢和存取授權分開。[Android 9 的權限變動監聽](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/services/core/java/com/android/server/pm/PackageManagerService.java#L5136-L5152)要求 OBSERVE_GRANT_REVOKE_PERMISSIONS。工作階段不授予此特權，要求登記時拋出 SecurityException。此版本的 ResultReceiver 支援程序內同步或經 Handler 派送，尚未支援將 ResultReceiver 透過 Parcel 送至另一個程序。

PendingIntent 透過 Parcel 參照表中的 Binder 傳遞。接收套件能核對建立者的套件名稱與 UID，再經原來的連線傳回。原始操作只留在建立套件中。尚未支援從另一套件執行這個 PendingIntent。系統設定只提供唯讀快照，寫入請求回傳失敗，不會異動主機。

[UserHandle 的 Parcel 格式](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/os/UserHandle.java#L400-L456)保存使用者編號，靜態方法另支援空參照。這個編號不會變更工作階段的權限或 Binder 呼叫者身分。

`ClassLoader.findLibrary` 僅查詢對應程式碼載入器已授權的 APK 和分割檔，回傳已選定 ABI 的虛擬套件路徑。查詢不載入庫，不搜尋主機目錄。

JNI 的方法及回呼原型可辨識最多 255 維的陣列。外層以受檢查的物件參照傳遞，取出內層基本型別陣列時沿用相同緩衝區。多維陣列回呼前後同步這次 JNI 呼叫已借用的基本型別陣列。以[原生端](../tests/android_native/arraycallback.c)和 [Java 回呼](../tests/android_native/Direct.java)比對新建、重複參照與空元素。

[通知群組](../src/bin/agenticos/android_direct/notifications.rs) 和頻道保存在工作階段內，查詢傳回快照，刪除群組也會移除從屬頻道。桌面按鍵會先送到焦點檢視的 OnKeyListener，提供按下與放開兩個事件。TimeAnimator 以畫格回呼提供累計和間隔毫秒數，支援暫停、恢復和取消。介面只支援 [sRGB 的 ColorLong](https://developer.android.com/reference/android/graphics/Color) 編解碼。[畫布](../src/bin/agenticos/android_direct/graphics.rs)支援 saveLayer 與 saveLayerAlpha。依目前座標裁切，還原時才套用整層的透明度、混合模式與色彩濾鏡。每層配置的像素計入記憶體配額。TextView 自動字級依內距、可用寬高和行數限制，從正值且不重複的候選清單找出可容納文字的最大字級。斷行沿用既有的寬度估算。文字畫筆預設使用工作階段的語系，支援由應用程式指定個別畫筆的 LocaleList。可由 [Font.Builder](../src/bin/agenticos/android_direct/graphics/font.rs) 以套件字型資源或唯讀 ParcelFileDescriptor 建立字型與字族，目前只使用主要字族，未逐字套用後備字族。

ContentResolver.openFileDescriptor 支援唯讀取得檔案描述符。讀取 [ZipInputStream](../src/bin/agenticos/android_direct/zip_stream.rs) 時需有完整的 ZIP，輸入與單項解壓各限 4 MiB，累計解壓限 16 MiB。解壓內容留在記憶體內，項目名稱不用於開啟主機路徑。Inflater 與 Deflater 支援 zlib 或原始 DEFLATE，可分段輸入、輸出與重設，目前只提供預設壓縮策略。CRC32 可分次讀取位元組陣列和 ByteBuffer。AssetManager.openFd 只開啟套件中未壓縮的資產，項目快照唯讀，描述符從零起算，無法藉位移讀到其他項目。

[Java 物件串流](https://docs.oracle.com/en/java/javase/17/docs/specs/serialization/protocol.html) 支援輸出基本型別資料區塊、短字串、位元組陣列、空值與重複參照，可呼叫子類別的 replaceObject。未支援完整的物件圖或還原自訂類別。無法序列化時以 NotSerializableException 通知呼叫端。

每個套件各有一份 `System.getProperties()` 表，內含工作階段的語言、地區、暫存目錄和基本平台屬性。逐筆查詢及修改與這份表同步。未開放主機環境或使用者家目錄。未受管理的工作階段可讀取自身的空白應用程式限制，禁止讀取其他套件的限制。依 [Android 9 裝置管理服務的呼叫者查詢](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/services/devicepolicy/java/com/android/server/devicepolicy/DevicePolicyManagerService.java#L6770-L6784)，沒有啟用裝置管理時，呼叫者所屬使用者的裝置擁有者為空。無 Wi-Fi 和背景掃描能力。快速設定磁貼只能向本套件要求更新，工作階段沒有釘選磁貼時不會觸發監聽回呼。應用程式的 AssetManager.getLocales 從目前載入的資源表列出語言、文字及地區，包含未被選中的語系。未合併 Android 系統字串或另行安裝的語言包。

執行器每個應用程式或元件最多讀取 1,024 個中繼資料項目。[VMStack](https://android.googlesource.com/platform/art/+/refs/heads/main/runtime/native/dalvik_system_VMStack.cc#135) 僅以 APK 自己的 DEX 呼叫堆疊解析第三層呼叫者。版面的 AttributeSet 保留起始標籤的位置，同一份 XML 共用位元組。依命名空間和索引讀取屬性時使用與資源解析相同的型別和預設值規則。多層 ContextWrapper 會逐層委派 getApplicationContext，保留模組覆寫的應用程式環境。[WorkSource](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/os/WorkSource.java#1167) 的 Parcel 支援 UID 集合，尚未支援具名項目或工作鏈。直接讀取 [Parcel 純量](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/libs/binder/Parcel.cpp#2022) 時若剩餘資料不足，傳回零且保留讀取位置。巢狀資料和 Binder 參照仍須通過長度檢查。

[離線實測](../tests/android_google_smoke.py)使用 Android SDK 36、JDK 17 和本機已下載的原版 APK。測試先核對套件及正式簽章，再用暫時金鑰簽署[獨立的用戶端](../tests/android_google/Main.java)，以定位服務的公開動作繫結 Play 服務。兩種查詢 `IBinder.INTERFACE_TRANSACTION` 及 `getInterfaceDescriptor` 均回傳 `com.google.android.gms.common.internal.IGmsServiceBroker`。已確認代理不會揭露服務端的本機物件。此測試不要求位置、不登入，也不代表所有 Google API 都已能使用。

```sh
export JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
python3 tests/android_google_smoke.py target/release/agenticos \
  --gms build/android-direct/youtube/com.google.android.gms.apk \
  --vending build/android-direct/youtube/com.android.vending.apk
```

[Properties.load(InputStream)](https://docs.oracle.com/en/java/javase/17/docs/api/java.base/java/util/Properties.html#load(java.io.InputStream)) 讀取 ISO-8859-1，支援 Unicode 逸出、續行與重複鍵，並可透過 store 寫回工作階段內的輸出串流，每次最多 1 MiB、4,096 筆。工作階段可使用 [RustCrypto 的 rsa](https://docs.rs/rsa/0.9.10/rsa/) 產生 RSA 2048 金鑰，每個套件每次執行最多四組。公鑰使用 X.509 格式，私鑰使用 PKCS#8，讀回時透過 ring 解析。未提供硬體鑰匙庫、主機私鑰或常駐裝置身分。

`javax.crypto.Mac` 沿用 ring 提供 HmacSHA1、HmacSHA256、HmacSHA384、HmacSHA512 的 Java 相容介面，金鑰由工作階段內的程式提供，與 SDK 驗簽分離。測試比對 JDK 17 的四組輸出。

另加 `--maps build/android-direct/maps/maps.apk` 可繼續測試原版 [Google 地圖](https://play.google.com/store/apps/details?id=com.google.android.apps.maps)的 Activity 啟動、雙向 Binder 交易與三個取樣畫格。最後一個畫格之前會再等候六秒，讓延遲工作有機會執行。測試版本 26.50.01.1037654286，版本碼 1068929364，APK SHA-256 為 `c3b5f457dc353302f6e79eac87da2f773d0709f8fec763e85b8fc1b292087843`。此版本要求 API 29，執行器回報 API 28。已走到 Activity 的 onResume、地圖容器與底部導覽列建立。首幀處理期間已通過離線資料庫初始化、地圖磁碟快取開啟與 Play 服務的 Clearcut 同步 Binder 回呼。實測地圖已取得視窗焦點，SurfaceView 收到建立與尺寸變更回呼。同步與背景工作都啟用後，原版 APK 已能繪製繁體中文首頁的搜尋提示、問候文字、清單占位圖和底部導覽。測試會拒絕單色畫面。互動測試另開一個離線工作階段，點擊搜尋欄，等候可編輯檢視掛接，輸入「台北」並返回。比對焦點、實際文字及畫面差異，不送出查詢。在 macOS ARM64 的正式版實測，這次七幀工作階段的語系為 `zh-Hant-TW`，選用 `arm64-v8a`，取得 10 次繫結、送出 52 次交易、收到 49 次回呼。畫面顯示「台北」，返回後搜尋提示復原，並顯示「你似乎沒有網路連線」。這次 APK 要求建立一次連線，因未授權網域而在本機遭拒，未對外發送請求。背景排程會影響各次測試的交易數量。

圖磚仍未顯示，GL-Map 執行緒回報 `eglGetDisplay failed`。執行器目前沒有 EGL 顯示後端，離線測試沒有取得地圖資料，不涵蓋線上搜尋、定位或導航。

#### 在桌面啟動原版 Google 地圖

在專案根目錄執行以下指令。使用前文建置的 SDL 檢視器、正式版執行器及同目錄的原生助手。需自行提供上述三份 APK，依本機路徑調整。先驗證指定套件，接著離線啟動。未指定 `--locale` 時使用系統語言。

```sh
export JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
build/android-direct/android-viewer target/release/agenticos \
  build/android-direct/maps/maps.apk --portrait \
  --verify-sdk "$HOME/Library/Android/sdk/build-tools/36.0.0" \
  --with-apk build/android-direct/youtube/com.android.vending.apk \
  --with-code-apk build/android-direct/youtube/com.google.android.gms.apk
```

若要從命令列檢查桌面工作階段，在上述 Python 測試同時指定 `--maps build/android-direct/maps/maps.apk` 和 `--desktop-seconds 20`。檢查從第一幀起算，沿用桌面通道接收完整像素、不開啟視窗，並核對工作程序可正常關閉。這項測試無法驗證視窗合成或圖磚內容。

### 選用外部類別與 HTTPS

`--with-apk` 保持唯讀，只供查詢。若信任額外套件並同意其中的程式碼在目前應用程式的工作階段內執行，可將該套件改用 `--with-code-apk`。兩者都必須先指定 `--verify-sdk`。應用程式呼叫 [createPackageContext](https://developer.android.com/reference/android/content/Context#createPackageContext(java.lang.String,%20int)) 且指定包含程式碼時，會把其 DEX 載入呼叫端。獨立的類別載入器區分類別、靜態欄位和方法原型，平台型別共用。不同載入器仍共享同一程序與執行權限。若該套件呼叫 System.loadLibrary，會在它自己的 APK 與分割檔中查找相同 ABI 的原生庫。即使主套件只有 DEX，仍可由額外套件提供同架構 JNI。函式庫、註冊方法和 JNI 類別名稱依載入器區分。這不會啟動外部套件的整套服務。報告中的 `loaded_code_packages` 列出呼叫端類別載入器實際載入的額外套件。

[ContentProviderClient](https://developer.android.com/reference/android/content/ContentProviderClient) 可透過字串或 URI 取得宣告的提供者，支援同步 call、五參數 query、附取消訊號的查詢、唯讀 openFile 和獨立釋放。[ContentResolver.call](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r1/core/java/android/content/ContentResolver.java) 透過同一管道取得並釋放用戶端，找不到提供者時拋出 IllegalArgumentException。跨套件時只載入以 `--with-code-apk` 明確授權、已啟用、已匯出且沒有要求額外權限的提供者。未匯出或需要權限時拒絕，不會查詢主機的帳戶或系統服務。以 [Android 9 的 attachInfo](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r1/core/java/android/content/ContentProvider.java) 初始化元件。同一套件共用一份提供者執行環境，保留不同於呼叫端的 Application、工作階段 UID、物件、檔案和資料庫。使用同一個主機程序，沒有建立 Linux Binder 驅動程式或完整的多程序排程。額外執行環境不繼承網路清單。參數與結果限目前支援的 Parcel 型別及內建 SQLite、MatrixCursor 的資料列快照，以及由提供者明確開啟的唯讀檔案。跨套件傳遞 ParcelFileDescriptor 時只複製工作階段內的檔案內容與讀取位置，單檔最多 16 MiB。不可傳送主機描述符或寫入權限。MatrixCursor 可用 Object[] 或 Iterable 加入整列，限制 128 欄、16,384 列、合計 4 MiB。

[近期搜尋](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/provider/SearchRecentSuggestions.java)支援單行與雙行模式。儲存請求排入工作階段佇列，交由本套件的提供者處理，接著要求提供者保留最近 250 筆。清除請求同步處理。同一組 API 不提供跨套件寫入。

資源表上限為每份 96 MiB，索引仍有獨立的項目上限。取得其他套件的 Resources 時，字串、整數、名稱與原始資源檔依所屬套件的索引解析。

預設離線。在套件參數之後可重複使用 `--https-host 完整網域`，最多 16 個。主程式須驗簽並宣告 INTERNET。只授權你信任的網域，應用程式可對它們傳送請求內容。不要輸入個資、帳號或登入憑證。[HTTPS 實作](../src/bin/agenticos/android_direct/web.rs) 只允許標準連接埠的 GET、HEAD 和 POST。以主機 DNS 查詢指定名稱，固定公開位址，TLS 使用原網域驗證伺服器。禁止任意代理、直接 IP、私有位址、跨來源重導、Cookie 和 Authorization 標頭。原生助手持續禁止連網。

若只需一個固定網域的特定路徑，可用 `--https-path media.example.org/video`。主機和路徑都要相符，查詢參數由應用程式提供。請只開放確認需要的服務。

如服務使用浮動節點，可另外指定 `--https-endpoint 'cdn*---edge-*.example.org/media'`。這是主機名稱樣式與精確路徑的組合，可指定四組。星號只能在最左側標籤的固定前綴之後出現，每個星號需匹配至少一個字元。範例允許 `cdn1---edge-east.example.org/media`，禁止其他路徑或額外子網域。查詢字串由套件提供。第一次請求才解析節點，當次工作階段只使用通過公開位址檢查的固定結果，包含失敗的查詢和完整網域在內最多 16 個主機。僅設定樣式時，啟動階段不會主動測試連線。

- 成功完成 TLS 交握後，才透過 [ConnectivityManager](https://developer.android.com/reference/android/net/ConnectivityManager) 提供受限代理網路。不推斷實體連線方式，也不宣告 VALIDATED 或 NOT_RESTRICTED。此狀態只反映啟動時的交握。
- [HttpURLConnection](https://developer.android.com/reference/java/net/HttpURLConnection) 採緩衝式傳輸，每次輸出上限 1 MiB，回應上限 4 MiB。每個工作階段最多 96 次 HTTP 傳輸，回應資料共 32 MiB。尚未支援連續影音串流。
- 啟用 HTTPS 時，[Cronet 介面](../src/bin/agenticos/android_direct/web/cronet.rs) 讓套件的 NativeCronetProvider 以原有的 ExperimentalCronetEngine.Builder 搭配 AgenticOS 的 ICronetEngineBuilder 實作。由套件的執行器接收 [UrlRequest 回呼](https://developer.android.com/develop/connectivity/cronet/lifecycle)，支援分段上傳、讀取、取消、錯誤和同來源無上傳重導。引擎版本字串標識 AgenticOS，傳輸使用前述 HTTPS 限制及 HTTP/1.1，未提供 QUIC、HTTP/2、磁碟快取及連線品質估計。不支援的憑證綁定和自訂代理會被拒絕。統計的位元組數只計內容。
- 每幀 `https` 分別記錄是否授權、是否完成 TLS 交握、建立的連線物件數、嘗試傳送次數、拒絕次數、回應狀態碼和收到的位元組。畫格處理失敗時，`at_failure` 記錄最後的執行統計。執行 `python3 tests/android_packages_smoke.py target/release/agenticos --online` 會用自製簽名 APK 讀取 www.youtube.com 的公開 robots.txt 並測試拒絕本機位址。

## 執行順序

1. 讀取 ZIP 及 Android 二進位清單。XAPK 依 `manifest.json` 的 base 與 split 身分、套件名稱、版本碼核對，分割 APK 置於匿名暫存檔。選取已啟用的 MAIN／LAUNCHER 入口，支援別名。
2. [RustyDroid 的 rd-dex](https://github.com/nadabgfccvd/RustyDroid/tree/02ff8a395c3b2959b40a67a1a0f74e2aa8a64633/crates/rd-dex) 延遲索引類別。方法第一次執行時使用它解碼的運算元、分支表、陣列資料與例外區域，直接產生 AArch64 或 x86-64 指令。每個工作階段最多快取 8,192 個類別宣告和 16,384 個已編譯方法。類別宣告以 32 MiB 為上限，依容器容量、欄位與方法原型、字串緩衝區及索引鍵估算，不含配置器的內部開銷。每個方法最多 32,768 個 DEX 碼元，最多 512 個 DEX 暫存器，另有 4 個編譯器專用欄位。方法快取另以 96 MiB 限制機器碼、恢復入口與呼叫點資料本體，未計入巢狀堆積資料及仍在執行的已淘汰方法。到達上限時依加入順序檢查，期間命中的項目可保留一輪，正在呼叫的方法保留到返回。重新解析類別不會重跑靜態初始化，類別物件和靜態欄位另行保留。CLI 和桌面工作階段各在固定 32 MiB 原生堆疊的執行緒上執行，方法呼叫、反射及類別初始化共用 512 層深度上限。首次啟動到首個畫面共有 4,800,000 次基本檢查額度，每次輸入與後續計時事件各有 2,400,000 次。建立可寫入的點陣圖時，每個像素另給 6 次檢查，單次事件合計最多增加一個 960 × 540 畫面的額度。首次索引至少 4 KiB 的長字串時，依內容位元組數為長度計算與編碼各保留一次讀取和迴圈回跳的額度，每次事件合計最多計入 1 MiB 輸入。ASCII 可直接取值，其他長字串依需要快取 UTF-16 碼元。這些檢查包括方法呼叫及迴圈回跳，啟動至首個畫面共用 30 秒時限，後續每次輸入及計時事件各限 10 秒。第一次建立已授權外部套件的提供者或服務執行環境，該套件有獨立的 960 萬次首次啟動檢查，該次事件延長 60 秒，可用於初次解壓及建立模組索引。開啟 Rust 除錯斷言的建置將以上三個時限調為三倍，檢查次數相同。未使用的額度不移交呼叫端，同一套件再次取得用戶端不再追加。首次啟動失敗就丟棄未完整初始化的執行環境，後續存取回報 DeadObjectException。一般方法呼叫用固定大小的參數陣列，連續暫存器直接借用。欄位讀寫、型別轉換、陣列長度及配置失敗時，可將對應的 Java 例外交給同一方法內的 DEX 例外處理區。執行器的配額錯誤仍會直接終止。沒有 JVM、ART、Dalvik 指令直譯迴圈或跨 CPU 指令轉譯。
3. Java／Android 平台呼叫進入 Rust 函式。部分操作依 [RustyDroid 的鎖](https://github.com/nadabgfccvd/RustyDroid/blob/main/crates/rd-vm/src/jlocks.rs)和[工作排程與集合](https://github.com/nadabgfccvd/RustyDroid/blob/main/crates/rd-vm/src/intrinsics.rs)改寫，沒有連結 rd-vm。Application、Activity、事件回呼與主佇列使用同一執行緒。Thread.start 將工作排入佇列，於事件邊界或主執行緒等待時依序執行。每個工作有自己的名稱、[ThreadLocal](https://developer.android.com/reference/java/lang/ThreadLocal)、中斷狀態與類別載入器參照。[Looper](https://developer.android.com/reference/android/os/Looper) 隸屬於建立它的工作。背景工作呼叫 prepare 後有獨立佇列，Handler 依指定的 Looper 派送即時或延遲訊息，可查詢、取消及結束。loop 在沒有到期訊息時保留工作堆疊，等待新訊息或結束要求。[LockSupport](https://developer.android.com/reference/java/util/concurrent/locks/LockSupport) 的 park、parkNanos 及 [Thread.sleep](https://developer.android.com/reference/java/lang/Thread) 可暫停背景工作，讓桌面繼續處理輸入與重繪。主執行緒在安全呼叫點等待時保留原生堆疊，只派送背景工作。取得許可、中斷或到期後恢復，等待期間不重入 UI 回呼。類別初始化時暫停、無法保留狀態的巢狀平台回呼與無法喚醒的主執行緒等待仍會停止。部分 Executor 工作同步完成，集合檢視採快照，WeakHashMap 的鍵隨工作階段保留。這些行為與 Android 多執行緒程式有差異。
4. 原生庫只在 `System.loadLibrary` 時載入。ARM64 與 x64 助手以 Rust 實作 [androidrecomp 的 ELF 載入結構](https://github.com/sp00nznet/androidrecomp/blob/main/docs/LOADER.md)。依 PT_LOAD 排列區段、向父程序索取同 ABI 的 DT_NEEDED、解析符號、套用重定位、設定分頁權限並依相依順序呼叫建構子。ARM32 使用 elf_loader。助手只連接明列的 C 函式與資料，不接受 APK 任意指定主機符號或路徑。部分 NDK 函式可延至實際呼叫時報錯，條件見下方的原生庫限制。
5. 物件、檔案目錄與偏好設定只在工作階段內。Rust 讀取資源與 XML，依 API 等級選擇版面，繪製部分 View、文字、點陣圖、[向量圖](https://developer.android.com/reference/android/graphics/drawable/VectorDrawable)與對話框。支援部分 [XML 自訂控制項](https://developer.android.com/develop/ui/views/layout/custom-views/create-view)的雙參數建構子、子版面、掛接回呼和無畫面 Fragment。屬性集、佈局、文字樣式、延遲事件及轉場仍有簡化。權限要求回傳拒絕。Java 原子操作的欄位位移為工作階段內的索引，只能存取已宣告且型別相符的 DEX 實例欄位，支援參照、int 與 long。另支援位元組陣列內經邊界檢查的純量讀寫，位移從第一個元素起算。沒有提供主機位址。

工作階段的物件表最多 1,048,576 格，含空參照。最多初始化 32,768 個類別。程式資料配額為 512 MiB，包含額外提供者環境分配的物件與檔案。這是執行器的資料計數，無法用來推算主機行程的實際記憶體用量。DEX 執行個體欄位按宣告類別、欄位名稱和型別共用描述資料，每個物件仍各自儲存值。一般物件唯讀查詢共用預設檢視狀態，第一次寫入才獨立配置。反射物件建立時才配置成員描述資料。程式結束前沒有一般物件的垃圾回收。

### 同一 APK 內切換畫面

- Application 與 Activity 建立時傳入工作階段內的基底 Context。Activity 依階段通知已註冊的生命週期觀察者，包含建立、啟動、恢復、暫停、停止及銷毀。另依 [Android 9 Activity](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/app/Activity.java) 的順序，首次啟動後呼叫 onPostCreate，每次恢復後呼叫 onPostResume，讓 [AndroidX FragmentActivity](https://github.com/androidx/androidx/blob/androidx-main/fragment/fragment/src/main/java/androidx/fragment/app/FragmentActivity.java) 派送頁面恢復事件。這兩個 Activity 方法和 API 29 新增的前後觀察者通知分開處理。
- 依 [Android Activity 生命週期](https://developer.android.com/guide/components/activities/activity-lifecycle)處理整頁切換。原視窗先暫停，新視窗建立、啟動、恢復後，原視窗才停止。返回時還原控制項、觀察者、對話框、Fragment、輸入焦點與視窗狀態。主執行緒與物件堆積共用，最多保留 16 個上層視窗。畫面切換在回呼返回後處理。
- 支援 startActivity、startActivityForResult、setResult、finish 和 onActivityResult。Intent 可帶部分基本型別和 Bundle。傳遞時複製鍵值表，物件值仍使用同一工作階段的參照。Intent.resolveActivity 在已指定元件時直接傳回該元件，隱式查詢則沿用 PackageManager 的清單篩選並要求 DEFAULT 類別。只允許啟動基底清單中已啟用、同套件且直接指定類別的 Activity。跨程式選檔、帶有工作旗標的啟動、透明視窗、多工作堆疊和程序重建尚未支援。未解析的 Intent 會拋出 [ActivityNotFoundException](https://developer.android.com/reference/android/content/ActivityNotFoundException)，不會代替使用者選取主機檔案。
- 桌面 Esc 與命令列 `--back` 先處理可取消的對話框，否則交給 Activity。每個畫格的 `activity` 列出當時的類別。最後一頁結束時 `finished` 為 true，不額外製造空白畫格。第一頁在繪製前結束時不列入成功啟動。
- [PreferenceActivity](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/preference/PreferenceActivity.java) 讀取設定 XML，支援群組、核取方塊、相依欄位、清單與文字編輯。設定僅寫入同一工作階段的預設 SharedPreferences。鈴聲選取需要外部 Activity。支援部分傳統對話框、重複開啟與回呼中切換對話框。可以設定返回鍵和視窗外觸碰取消，支援顯示、取消、關閉通知。目前對話框沿用工作階段的完整矩形。
- InputManager 提供一個接收桌面單點觸控和鍵盤的虛擬裝置。Vibrator 回報沒有馬達，檢查單次及預設震動效果的參數，不會觸發硬體。
- TimeZone 從裝置設定取得時區。以內嵌 IANA 資料計算指定時間的偏移及夏令時間，支援 GMT 固定時差。未知名稱回退至 GMT。顯示名稱採用數字偏移。
- 缺少一般 DEX 相依類別時以 NoClassDefFoundError 通知呼叫端。反射依名稱查找失敗時則拋出 ClassNotFoundException。
- [AsyncTask](../src/bin/agenticos/android_direct/async_task.rs) 使用工作佇列和主執行緒回呼派送進度、結果或取消通知，拒絕重複啟動。ThreadGroup 提供工作階段的群組階層與執行緒列舉。
- [MediaRouter](../src/bin/agenticos/android_direct/audio/router.rs) 支援預設音訊路由、應用程式自建的類別和路由、選取與音量回呼。沒有實體外部裝置探索。通知頻道在工作階段內保存設定，桌面通知維持停用。
- [系統服務](https://developer.android.com/reference/android/content/Context#getSystemService(java.lang.Class%3CT%3E))依名稱和類別取得相同實例。兩種查詢分開比對，沒有登記的服務回傳 null。找不到服務類別時會將該類別名稱記入診斷清單。UserManager 提供單一已解鎖的使用者 0，使用者解鎖後的資料目錄與裝置保護目錄分開保存檔案、偏好設定與具名資料庫。兩者皆使用工作階段內的記憶體，未模擬開機解鎖或實體儲存加密。動態捷徑建立、查詢與清除僅限工作階段，桌面不會新增捷徑。createPackageContext 只建立本套件環境，未安裝的套件會拋出 NameNotFoundException。PackageManager 可查詢本套件部分 Activity、Service、Receiver 和 Provider 宣告及其 meta-data，不會啟動服務。本套件元件的啟用設定會反映在查詢與 Activity 啟動判斷，恢復預設時依清單決定。System.getenv 讀取單一名稱時只提供 Android 系統路徑。
- [JobScheduler](https://developer.android.com/reference/android/app/job/JobScheduler) 在工作階段內保留待辦工作，依編號查詢、取代或取消。建置 JobInfo 時複製 PersistableBundle 的鍵值，週期與延遲條件衝突時拋出例外。尚未依排程喚起 JobService，也不跨工作階段保存。

- [Activity 生命週期通知](https://developer.android.com/reference/android/app/Application.ActivityLifecycleCallbacks) 依註冊位置派送。工作階段宣告 API 28，Application 層只收到一般通知。相容於明確在 Activity 上使用 API 29 註冊方法的程式，這類監聽器也收到建立前後等擴充通知。啟動 Intent 帶有 MAIN 動作和 LAUNCHER 類別，複製 Intent 時會複製類別和 extras。
- [Uri](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/net/Uri.java) 會先分割路徑，再解碼各片段。getQueryParameters 保留重複值及順序。套件管理器按明確元件或不帶資料的動作和類別篩選主 APK，不會啟動服務。尚未涵蓋外部套件、資料篩選器或完整的優先順序。

### DEX 欄位及平台服務

- 首次存取應用程式欄位時，依名稱、型別和宣告階層解析，將結果留在該指令的快取中。父類別建構子和子類別讀取共用同一欄位。子類別另行宣告的同名欄位各自保存。靜態欄位也會搜尋介面。僅當 SDK 核對結果為繼承自 Object 時才沿用其識別雜湊與相等判斷。
- 工作階段使用自己的 [Process](https://developer.android.com/reference/android/os/Process) 身分與架構資訊。SystemClock 的 elapsedRealtime 與 elapsedRealtimeNanos 共用含休眠時間的來源。Java 與原生端共用部分 sysconf 常數。TrafficStats 的 UID 與流量標籤分別儲存在當前執行緒。它們不會改變程序或 Binder 身分，也無法改變主機網路權限。StrictMode 按工作執行緒保存診斷設定，暫時允許磁碟讀寫時可還原原有政策。[noteSlowCall](https://developer.android.com/reference/android/os/StrictMode#noteSlowCall(java.lang.String)) 依自訂耗時操作的偵測設定，將 CustomViolation 交給政策指定的執行器。執行回呼時暫停該執行緒的偵測以避免遞迴，返回後恢復政策。其餘診斷項目未完整實作。
- 類別圖排除重複節點後最多走訪 4,096 個型別，完整的繼承集合最多快取 2 MiB。Object 陣列複製到較窄型別時，逐個檢查實際型別。若拋出 ArrayStoreException，前面成功複製的元素保留。
- 反射取得的欄位位移使用工作階段內的 8 位元組對齊編號，不暴露主機記憶體。相容 [Protobuf](https://github.com/protocolbuffers/protobuf/blob/main/java/core/src/main/java/com/google/protobuf/UnsafeUtil.java) 以整數讀寫單一位元組及布林值的方式。以類別、欄位名與型別建立索引，最多登錄 32,768 個實例欄位，索引和欄位資料一併計入記憶體額度。支援 LongAdder 和 DoubleAdder 的累加與讀後清零，以及部分 AtomicLong 及以位移存取的原子陣列操作，會檢查對齊、索引及型別。BigInteger 的算術和二補數轉換使用 num-bigint-dig，每個值上限 8 KiB。具名 Logger 依層級與父子關係派送 LogRecord，Android Log 使用 [INFO 預設門檻](https://developer.android.com/reference/android/util/Log#isLoggable(java.lang.String,int))。
- [Cipher](../src/bin/agenticos/android_direct/cipher.rs) 透過 RustCrypto 提供 AES/CBC/PKCS5Padding 與 AES/CTR/NoPadding。測試用 JDK 產生的資料核對分段讀寫、原地更新及最終輸出。KeyGenerator 可建立 AES 金鑰，SecretKeySpec 與 IvParameterSpec 各自保存傳入位元組的副本。
- [安全服務提供者](https://developer.android.com/reference/java/security/Provider)的登錄順序和屬性按工作階段保存。[SSLContext](https://developer.android.com/reference/javax/net/ssl/SSLContext) 可將初始化和通訊端工廠查詢交給 APK 提供的 SSLContextSpi。內建用戶端使用 Rustls 與 webpki-roots 建立 TLS 1.2、1.3 組態，不接受無法處理的自訂金鑰、信任管理員或亂數來源。預設離線。啟用 HTTPS 時由原應用程式的通訊端工廠選擇提供者。每條連線建立時保存當時的工廠與驗證器。對已授權的外部提供者，須由使用預設金鑰、信任及亂數來源的 SSLContext 產生用戶端工廠，並取得實際通訊端啟用的 TLS 版本和套件清單。平台只使用兩者支援的交集。網路交握與資料傳輸由主程式的 Rustls 及 Hyper 處理，無法轉交原生描述符。先驗證伺服器憑證鏈與主機名稱，再對同一連線執行 Java HostnameVerifier，兩者都接受才傳送 HTTP。工作階段可提供憑證 DER、DNS 與 URI 名稱、對端主機、協定和加密套件。其他 X.509 屬性仍不完整，禁止客戶端私鑰和監聽連接埠。

### 背景工作的暫停與恢復

- 編譯 DEX 方法時為呼叫點產生原生恢復入口。等待時只保留方法識別、呼叫位置和暫存器值。喚醒時從最內層回傳，已完成的指令不會重跑。若方法已從快取移除，會重新編譯再使用新入口。
- unpark 最多保留一次許可。park 被中斷時保留中斷狀態。sleep 被中斷時清除狀態並將 InterruptedException 交回原有的 DEX 例外處理。計時工作以最早的喚醒期限安排桌面事件。
- [Handler](https://developer.android.com/reference/android/os/Handler) 的空訊息可立即排隊、延遲、查詢及移除。接收者先派送給 Callback，未被處理時交由 handleMessage。取消依接收者區分。主執行緒訊息與 Runnable 共用佇列。
- [排程執行緒池](https://developer.android.com/reference/java/util/concurrent/ScheduledThreadPoolExecutor)支援單次、固定頻率和固定延遲 Runnable。固定頻率從預定時間起算，固定延遲從完成時間起算。同一工作的兩次執行不會重疊。關閉時停止週期工作，立即關閉另取回尚未派送的工作。支援部分 ThreadFactory、LinkedBlockingQueue、SynchronousQueue、CountDownLatch 與 ConditionVariable。固定大小、單一工作及快取執行緒池經同一個工作排程器執行。ThreadPoolExecutor 佇列飽和且無法再增加工作執行緒，或執行緒池已關閉時，會在提交者的執行緒呼叫自訂拒絕處理器。內建策略涵蓋 AbortPolicy、CallerRunsPolicy、DiscardPolicy 和 DiscardOldestPolicy。LinkedBlockingQueue 和 ArrayBlockingQueue 支援限時等待及 put、take，invokeAll 保留工作順序並使用共同截止時間。AbstractExecutorService.submit 依序呼叫可覆寫的 newTaskFor 和 execute，工作由實際排程器決定何時執行。FutureTask 可接受 Runnable 或 Callable，保留單次結果、例外原因及取消狀態。ReferenceQueue 支援顯式入列、輪詢、阻塞取出與逾時。工作階段仍保留物件，不會自動回收並排入佇列。採協作排程，工作結束後不重用執行緒，未涵蓋完整 Future 介面。
- 最多 128 個工作同時等待，每個工作最多保存 512 層呼叫，資料計入 512 MiB 配額。主執行緒可同步 sleep 最多 100 毫秒，仍受事件時間限制。主執行緒 park 時可派送待啟動或已到期的背景工作，單次閒置等待最多 100 毫秒。巢狀提供者查詢可在保留主執行緒呼叫堆疊時執行這些工作，執行前移出 Binder 的呼叫端及交易身分，喚醒後再復原。主執行緒可持有物件鎖或可重入鎖等待，等待期間不轉移持有者。其他工作無法解鎖，爭用中的 tryLock 會失敗。一般暫停會保留物件鎖及重入次數。[Object.wait](https://developer.android.com/reference/java/lang/Object) 只釋放指定物件的鎖，經 notify、notifyAll、中斷或逾時後，先重新取得原有重入層數才繼續。競爭者在 monitor-enter 指令等待，喚醒時重新取得鎖，不重跑前面的 DEX。ReentrantLock 支援等待、限時取鎖及各自獨立的 Condition.await、awaitNanos、signal 和 signalAll。尚未完整處理公平順序、讀寫鎖的阻塞爭用、類別初始化內暫停或任意巢狀平台回呼恢復。背景工作共用事件迴圈，不能同時平行執行。

- [HandlerThread](../src/bin/agenticos/android_direct/looper.rs) 啟動時先保留專屬佇列，排程器會在首則訊息前派送 onLooperPrepared。背景訊息的 Runnable 可以等候物件鎖或睡眠。排程器分別保存外層迴圈與目前訊息的返回點，回呼完成後才派送下一則訊息。Message 可附加整數、物件、Bundle 或 Runnable。join 能等待執行緒結束。Semaphore 支援公平模式、一次取得多個許可、限時等待和中斷。所有工作共用程式資料配額，Runtime.freeMemory 依剩餘配額計算。
- 平台 Map 的 entrySet 在建立時記錄鍵的順序。可寫項目的 setValue 回傳前值並回寫原表，在 LinkedHashMap 不會改變存取順序。透過 unmodifiableMap 取得的項目和 SimpleImmutableEntry 會拒絕寫入。集合本身仍是快照，不會同步後續新增的鍵。
- [LruCache](../src/bin/agenticos/android_direct/lru_cache.rs) 依讀取順序淘汰較久未用的項目，呼叫 APK 的 create、sizeOf 與 entryRemoved，支援容量調整及快照。項目的大小按加入時的結果計算。

- PriorityBlockingQueue 使用與 PriorityQueue 相同的排序。支援未設固定容量的插入、等待取出、逾時、清除與比較器。僅開放執行介面的代理物件把工作送回原執行緒池，一次性排程的 Callable 和 Runnable 共用 FutureTask 的返回與例外處理。
- 網路要求分開保存傳輸類型與能力，建立後的快照不受 Builder 修改影響。預設離線。選用 HTTPS 且完成握手後，由指定的 Handler 派送預設網路與符合條件的回呼。PowerManager 依工作階段未限速的狀態提供初始溫控回呼，不讀取主機溫度。

### 宣告查詢與套件資源

- JNI 與 Java 反射共用 DEX 和 SDK 的類別宣告。JNI 比對完整原型與靜態旗標。[getDeclaredMethod](https://developer.android.com/reference/java/lang/Class#getDeclaredMethod(java.lang.String,%20java.lang.Class...)) 只查指定類別，getMethod 也查公開繼承方法。[Method.invoke](https://developer.android.com/reference/java/lang/reflect/Method) 回到原本的呼叫路徑。支援基本型別的裝箱及相同型別拆箱，未涵蓋全部數值擴展、存取權限和類別初始化規則。找到方法仍需實作其行為。Class 可查詢部分修飾旗標、公開繼承方法與 DEX 記載的外層類別、方法和建構子。Class.newInstance 檢查無參數建構子的存取權限。
- [註解反射](../src/bin/agenticos/android_direct/annotations.rs) 依需要查閱 [DEX 註解目錄](https://source.android.com/docs/core/runtime/dex-format#annotations-directory-item)。類別、欄位、方法、建構子和參數可取得執行期註解，方法依完整原型區分多載。成員可讀取基本型別、字串、類別、列舉、巢狀註解和獨立陣列，省略的成員值從宣告所在的 DEX 讀取。類別查詢沿父類別檢查 APK 中標記了 [Inherited](https://developer.android.com/reference/java/lang/annotation/Inherited) 的註解，直接宣告查詢不繼承。尚未收錄 SDK 本身的註解、重複註解展開和完整註解物件比較。
- 查詢 APK 類別的 getGenericSuperclass 時才讀取 [DEX 的 Signature 註解](https://source.android.com/docs/core/runtime/dex-format#dalvik-annotation-signature)。支援具體類別、一般陣列、巢狀泛型及萬用字元上下界。型別參數查詢回傳獨立陣列。簽章最多 16 KiB，解析深度最多 32 層。尚未支援型別變數、泛型陣列及帶參數的外層類別。SDK 類別只提供一般父型別。
- [二進位 XML 解析器](../src/bin/agenticos/android_direct/xml_parser.rs)與資訊清單、版面載入共用游標。Resources.getXml、getLayout 和 getAnimation 直接讀取編譯後的資源，依 [XmlBlock](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/content/res/XmlBlock.java) 的事件順序提供標籤、文字、名稱空間與型別屬性。每個標籤上限 512 個屬性，最多 128 層。關閉或到達文件結尾即歸還解析器的資料配額。
- TypedArray 和 TypedValue 依主 APK 的 [ResTable_typeSpec](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/libs/androidfw/include/androidfw/ResourceTypes.h) 合併資源設定變動旗標，最多追蹤 16 層參照，再依 [ActivityInfo](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/content/pm/ActivityInfo.java) 的順序轉換。尚未合併所有分割套件與覆蓋資源。
- Class 和 ClassLoader 可按套件相對路徑或絕對資源名稱讀取已開啟的 APK。資源 URL 使用 [jar:file 格式](https://developer.android.com/reference/java/net/JarURLConnection)，只允許開啟對應的套件項目。[ZipFile](https://developer.android.com/reference/java/util/zip/ZipFile) 接受該工作階段映射的 base、分割 APK 和工作階段私有檔案，支援依名稱讀取及按壓縮檔順序列舉。列舉限制為 65,536 個項目及共 8 MiB 檔名。單一解壓項目上限 8 MiB，byte[] 最長 4 MiB。每個元素佔 1 位元組，另計物件本身的空間。DEX 讀取時才做有號擴展，串流、ByteBuffer、音效、SQLite 和 JNI 共用位元組儲存。主機的實際檔案路徑不會交給 APK。
- [AssetManager](https://developer.android.com/reference/android/content/res/AssetManager) 從主 APK 及已核對的分割 APK 搜尋 `assets/`。另建的 AssetManager 可透過 addAssetPath 登記上述套件及工作階段私有壓縮檔，依索引開啟二進位 XML。同名項目採用後載入的分割檔。支援目錄列舉、串流開啟、讀取、略過、標記、復位、逐行讀取和關閉。單檔上限 64 MiB。未壓縮檔可按位置載入，短讀取快取 64 KiB。壓縮檔解壓至記憶體，仍受 512 MiB 工作階段配額限制。關閉串流後歸還資料配額。
- [AccountManager](https://developer.android.com/reference/android/accounts/AccountManager) 只看工作階段內的帳戶。目前清單為空，單獨建立 Account 物件不會登記帳戶。更新監聽器支援註冊、移除與重複登記檢查。要求初始通知時由指定 Handler 或主佇列派送空陣列，不連接宿主帳戶。
- 套件管理器按 GET_META_DATA 讀取主 APK 的應用程式或元件中繼資料，兩者分開建置 Bundle，亦可讀取應用程式標籤。裝置版本沿用 API 28 的 Android 9，Build.SERIAL 回傳 [UNKNOWN](https://developer.android.com/reference/android/os/Build#SERIAL)。[TelephonyManager](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/telephony/java/android/telephony/TelephonyManager.java) 的基本能力查詢反映沒有電信硬體、SIM 或電信業者的環境。沒有讀取主機序號或電信識別碼。[ConnectivityManager](https://developer.android.com/reference/android/net/ConnectivityManager) 查詢的是工作階段的離線狀態，預設網路不存在，可列舉的網路為零。允許登記及移除預設網路回呼，不會接通主機網路。Wi-Fi 查詢回報未連線。帳戶服務沒有已登入帳戶，建立 Account 只產生資料物件。Android 的外部儲存區未掛載。工作階段內的部分 [WakeLock](https://developer.android.com/reference/android/os/PowerManager.WakeLock) 操作檢查清單中的 WAKE_LOCK 權限及適用版本，不會改動主機電源。系統設定目前唯讀。ContentObserver 可登記及解除設定 URI 的監聽，未連接主機通知。輔助功能管理器沒有啟用外部服務。
- 反射建構子只查詢指定類別，檢查參數後沿用方法呼叫路徑。Android 9 的 [WindowInsets 原始碼](https://android.googlesource.com/platform/frameworks/base/+/android-9.0.0_r61/core/java/android/view/WindowInsets.java)另有標為 `@hide` 的 Rect 建構子和 CONSUMED 欄位。兩者各有獨立的實作及測試，未列入 SDK 公開宣告統計。
- [SparseLongArray](https://developer.android.com/reference/android/util/SparseLongArray) 及相關稀疏陣列按有號鍵排序。[SparseBooleanArray](https://android.googlesource.com/platform/frameworks/base/%2B/master/core/java/android/util/SparseBooleanArray.java) 可依內容比較並計算雜湊。有序集合與物件陣列可呼叫 DEX 內的比較函式。TreeSet 的 subSet、headSet 及 tailSet 與原集合共用儲存，支援巢狀界線、鄰近值查詢與迭代器移除。迭代器走訪建立時的快照。[JSON 陣列和物件](../src/bin/agenticos/android_direct/json_array.rs) 以 64 KiB 內的序列化快照保存資料。支援具型別的 get 與 opt、64 位元整數、浮點數、巢狀資料、鍵名走訪、移除與縮排。巢狀物件和鍵清單均為讀取當下的快照，日後修改不會自動同步至原容器。LinkedList 與 ListIterator 支援雙向走訪及游標處的插入、修改與移除。自動填寫服務維持停用。

- [ArrayList.subList](https://docs.oracle.com/javase/8/docs/api/java/util/ArrayList.html#subList-int-int-) 共用來源資料，可巢狀切片、反轉、插入、移除及清空。來源長度變化時檢查失效，尚無完整修改次數追蹤。[EnumSet](https://docs.oracle.com/javase/8/docs/api/java/util/EnumSet.html) 支援 noneOf、of、allOf、copyOf、range、complementOf、元素型別檢查與依宣告順序走訪。Map.putAll 可向 APK 自訂的 entrySet 讀取鍵值。
- SpannedString、SpannableString、SpannableStringBuilder 複製文字樣式。subSequence 按 UTF-16 碼元切片並重新計算與片段相交的樣式範圍。
- [MessageFormat](../src/bin/agenticos/android_direct/message_format.rs) 的靜態 format 支援編號引數、重複引用、單引號跳脫、空值及英文數字與整數格式。尚未提供日期、貨幣、自訂樣式或其他地區的數字規則。
- [String](https://docs.oracle.com/javase/8/docs/api/java/lang/String.html) 以 UTF-16 碼元處理 substring、subSequence 和忽略大小寫的區段比對，浮點轉換可讀十進位、小數、指數和特殊值。[Pattern](https://developer.android.com/reference/java/util/regex/Pattern) 以 Rust regex 處理可相容的語法，支援忽略大小寫、常值及多行等旗標，區分全字串、開頭和一般搜尋。String 與 Matcher 支援 replaceAll 和 replaceFirst，替換文字可引用編號或具名群組。樣式本身不支援反向參照或前後查核。每個樣式最多 4,096 位元組，工作階段最多快取 64 種樣式、旗標與比對模式組合。
- [Throwable](https://developer.android.com/reference/java/lang/Throwable) 可擷取 APK 呼叫時的類別和方法名稱，讀取及替換堆疊時複製陣列。沒有讀取 DEX 除錯資料，檔名為空、行號為 −1。首次讀取 ThreadLocal 和移除後再次讀取都會執行 APK 覆寫的 initialValue。已寫入的空值會保留。
- [基本型別陣列](../src/bin/agenticos/android_direct/arrays.rs) 的排序與二分搜尋共用比較規則。物件陣列二分搜尋可指定範圍和比較器，與清單共用搜尋邏輯。有序對照表可依比較器取得鄰近鍵及項目。自訂 AbstractList 追加元素時使用清單自己的 size 與指定位置的 add，未實作插入時回報 UnsupportedOperationException。另支援部分 BitSet、IdentityHashMap、由對照表建立的集合與自訂 AbstractMap 檢視。ByteBuffer 支援 allocateDirect、共用陣列、切片或建立唯讀檢視，各自追蹤位置。直接緩衝區使用工作階段內的連續位元組，尚未把位址傳給 JNI 助手。compact 保留未讀資料，put 可處理緩衝區間的重疊。支援常用基本型別的大小端讀寫、相對位置與絕對索引。陣列與映射檔案支援批次讀寫位元組，處理相同陣列的重疊區段，範圍檢查失敗時保留原位置。
- BufferedInputStream 只在標記後保留需要重讀的前綴，最多 4 MiB，支援底層無法復位的檔案串流。字串可以從 UTF-16 字元陣列或其中一段建立，保留未配對的 UTF-16 代理碼元。
- 支援基本型別及參照陣列的範圍複製、部分浮點數字串格式、整數進位轉換和無號比較。浮點數沿用 Rust 格式化，未完整模擬 Java 各語系及進位規則。

### 資料庫與資料轉換

- `SQLiteQueryBuilder` 支援資料表、去重與基本欄位查詢。篩選參數、分組、排序、筆數限制和取消訊號交由現有 SQLite 查詢及游標工廠處理，資料只存在此套件的工作階段內。

- [Parcel](../src/bin/agenticos/android_direct/parcel.rs) 採用 Android 9 的 [Parcel](https://developer.android.com/reference/android/os/Parcel) 和 [BaseBundle](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/os/BaseBundle.java) 資料排列方式。支援讀寫位置、UTF-16 字串、部分基本型別和陣列、巢狀 Bundle、marshall 和 unmarshall。同一工作階段內，應用程式自訂的 Parcelable 可透過 writeParcelable、writeTypedObject 或 writeValue 直接執行 writeToParcel。反向讀取時驗證類別、公開靜態 CREATOR 及回傳型別，並可傳入 ClassLoader。讀取型別陣列時呼叫指定 Creator 的 newArray 和 createFromParcel，驗證長度和元素型別。createTypedArrayList 與 writeTypedList 保留空值。同一套件的 Bundle 可含自訂物件、物件陣列、ArrayList 及以整數為鍵的 SparseArray。測試先匯出位元組，再由新的 Parcel 還原多層資料，核對游標位置。Bundle 中的 [Intent](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/content/Intent.java) 支援動作、字串表示的 URI、MIME、旗標、套件、元件、類別、選擇器及額外資料。跨套件只按已知欄位重建，沒有從名稱載入任意 Parcelable 類別，暫不接受 ClipData、來源矩形、識別碼和跨使用者提示。支援字串清單與含有 Intent、Bundle 或 [Account](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r61/core/java/android/accounts/Account.java) 值的 Parcelable 陣列。普通帳戶值只有名稱與類型，不接受授權識別碼。工作階段無登入帳戶，也沒有裝置管理員或設定檔擁有者。每份上限 4 MiB，巢狀深度最多 32。本機 Binder 依 [Android 9 介面標記](https://android.googlesource.com/platform/frameworks/native/+/android-9.0.0_r1/libs/binder/Parcel.cpp)核對介面名稱並派送 onTransact。參照另存於工作階段的偏移表，禁止將含參照的 Parcel 以 marshall 匯出。跨套件交易會為已驗證的 Binder 參照建立對應的代理。Messenger 能經共用的本機 Binder 派送到目標 Handler。
- SQLiteTransactionListener 能取得每一層的開始、提交或回滾通知。子交易失敗會讓外層回滾。提交回呼失敗時先回滾再傳遞原本的例外。
- FileObserver 以私有檔案表為限，依同一個內容物件追蹤改名。建立、讀寫、移動、刪除與串流開關事件依遮罩送往工作階段內的背景 HandlerThread，不監看主機檔案系統。
- Calendar 依工作階段時區解讀現代公曆的時間戳，月份從零起算。加一個日曆日保留當地時間，夏令時間切換日可能只相差 23 小時。尚未提供完整地區週曆或歷史曆法切換。
- [TreeMap](https://developer.android.com/reference/java/util/TreeMap) 的鍵集合反映後續的增刪，沿用原比較器查詢。移除鍵、走訪器刪除、批次保留或清除鍵集合也會修改來源對照表。
- [Java 正規表示式](../src/bin/agenticos/android_direct/pattern.rs) 按 [Unicode 13.0 區塊表](../src/bin/agenticos/android_direct/unicode/Blocks.txt) 將 In、blk= 和 block= 的字元區塊轉為碼位範圍，支援補集與字元類聯集。常值模式不做轉換。先以 256 KiB 編譯，僅在編譯結果過大時逐次加倍到最多 4 MiB。快取至多 64 筆，依各次成功編譯的上限合計最多 16 MiB，達上限後清空快取。

- [工作階段網路介面](../src/bin/agenticos/android_direct/inet.rs) 只列舉回送介面 lo 和兩個位址 127.0.0.1、::1。不讀取主機的網卡或硬體位址，不提供外部連線。
- [儲存服務](../src/bin/agenticos/android_direct/storage.rs) 依 [AOSP 的 UUID_DEFAULT](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/os/storage/StorageManager.java) 辨識內部資料區，外部共用儲存區未掛載。StorageStats 只統計自身套件主檔與分割 APK 的長度、工作階段檔案表與其中的快取，未計入 SQLite 等另行管理的資料。可用容量受工作階段的記憶體配額限制。
- [文字串流](../src/bin/agenticos/android_direct/charset.rs) 的 FileWriter、FileReader 使用工作階段私有檔案。支援檔名與 File、覆寫和附加。BufferedWriter 支援分段輸出和換行，OutputStreamWriter 跨多次寫入保留尚未配對的高代理碼元，UTF-16 在首次實際輸出時加入位元組順序標記。
- [BigDecimal](../src/bin/agenticos/android_direct/big_decimal.rs) 以二補數整數和有號小數位數保存數值。已測試時間間隔相加、相乘、小數點移位、捨入與精確整數轉換。沿用 BigInteger 的 8,192 位元組限制，十進位展開最多移動 16,384 位。尚未支援完整的 MathContext。StringBuilder 與 StringBuffer 的長度和編輯索引以 UTF-16 碼元計算，含代理對中間截斷及補零。
- [Java 檔案介面](../src/bin/agenticos/android_direct/files.rs) 在單次工作階段內共用檔案表，支援[過濾串流與位元組緩衝](../src/bin/agenticos/android_direct/streams.rs)、隨機讀寫、[屬性快照](https://developer.android.com/reference/java/nio/file/attribute/BasicFileAttributes)、檔案移動與通道排他鎖。File.renameTo 和 Files.move 共用路徑與權限檢查，支援在套件目錄內更名或替換檔案、移動子目錄。已開啟的串流仍保有原內容。最多 2,048 筆目錄及檔案，512 個開啟串流，單檔上限 16 MiB。java.io.tmpdir 指向套件的快取目錄。串流只寫入該套件的工作階段資料，刪除並重建同名檔案後，舊串流繼續指向原內容。[Context](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/app/ContextImpl.java) 的 openFileInput、openFileOutput、getFileStreamPath、fileList 和 deleteFile 共用 files 目錄。MODE_APPEND 會保留原有內容，getDir 在套件資料下建立 app_ 子目錄。RandomAccessFile 依 Java 的大端序讀寫整數。FileDescriptor.sync 只確認工作階段內的寫入，沒有磁碟持久性。Runtime.exec 會回報啟動失敗，AccessController.doPrivileged 在相同權限下執行 APK 回呼。本機 Binder 只供同工作階段查詢，沒有主機程序表或跨程序服務。

- FileChannel.map 使用工作階段的記憶體檔案，沿用 16 MiB 的單檔上限。唯讀及讀寫映射共用同一份內容，私有映射保留建立時的快照。關閉串流不會卸除映射。刪除後重建同名檔案時，舊映射繼續指向原內容。這條路徑不會將主機檔案映射給 APK。[ByteBuffer](https://developer.android.com/reference/java/nio/ByteBuffer) 的相等、比較與雜湊只看目前位置到上限之間的內容，不改變讀取位置。
- [Character](../src/bin/agenticos/android_direct/character.rs) 支援進位轉換、Unicode 類別、大小寫以及 UTF-16 代理碼元。字元類別使用 unicode-properties，版本和 Android 9 的 Unicode 資料可能不同。TimeUnit 和 RoundingMode 依宣告順序提供列舉值，時間換算獨立處理。java.util.Random 以固定種子和 JDK 17 比對洗牌、長整數、指定範圍與浮點值。SecureRandom 使用獨立的系統亂數。
- [網路位址](../src/bin/agenticos/android_direct/inet.rs)支援 IPv4、IPv6、以位元組陣列建構、未解析端點和 DatagramPacket 的區段檢查。只解析數字位址及工作階段的 localhost。這些介面不查詢主機 DNS，也不提供任意通訊端。明確授權的 HTTPS 另依網域清單查詢。
- [BackupManager.dataChanged](https://developer.android.com/reference/android/app/backup/BackupManager) 只標示目前套件的資料已變更，不提供跨套件備份或還原服務。
- 工作階段可註冊內容觀察者，以 URI 路徑區段派送應用程式的變更通知。沒有已註冊的內容提供者時取得用戶端會回傳 null。未連接主機的內容服務。
- 定位服務未連接主機的感測器，沒有已啟用的定位來源或位置權限。未授權讀取上次定位時拋出 SecurityException。
- SharedPreferences 依型別保存值，支援 long、字串集合快照、getAll 的獨立對照表、移除與清空，讀取不相符的型別時拋出 ClassCastException。同名設定共用實例，監聽器可註冊和取消。每個鍵只提交最後一筆變更，整批寫入後才由主執行緒通知。離開工作階段後不保留資料。
- PackageManager 解析套件內的隱式 Intent 時，同一個 intent-filter 內合併 MIME、scheme、主機名稱、連接埠與路徑宣告，支援精確路徑、前綴和簡單樣式。查詢不開啟外部 URL。未提供進階樣式、完整的解析優先順序或跨程式啟動。
- [IntentFilter](https://developer.android.com/reference/android/content/IntentFilter) 可依動作、類別、URI 協定、主機、連接埠、路徑、協定特定部分和 MIME 類型篩選工作階段內的動態廣播。動態廣播和清單共用網址比對，篩選器提供條件快照的走訪器。登記與送出時分別保留篩選條件和 Intent 快照。未指定 Handler 時由主佇列在回呼結束後派送。未提供系統保留廣播、跨套件派送、權限廣播或有序廣播。PendingIntent 依類型、要求碼與篩選欄位查詢、更新及取消，指定 FLAG_ONE_SHOT 時單次送出後失效。支援 Intent 的 long 和 double 額外資料。[AlarmManager](https://developer.android.com/reference/android/app/AlarmManager) 只使用工作階段內的主佇列，支援單次、時間窗起點與週期性排程。正的重複間隔至少為一分鐘，以實際派送時刻排下一次。相同的 PendingIntent 會取代原排程，關閉程式時不保留鬧鐘，無法喚醒主機。
- [Android 資料庫介面](../src/bin/agenticos/android_direct/database.rs)直接呼叫與主程式一起編譯的 SQLite。[SQLiteOpenHelper](https://developer.android.com/reference/android/database/sqlite/SQLiteOpenHelper) 在首次要求讀寫時建立資料庫，依版本執行配置、建表或升降版、開啟等回呼。SQLiteOpenHelper 和 OpenParams.Builder 均檢查閒置時間的非負限制，已開啟的 Helper 拒絕修改。記憶體資料庫只有一條連線，沒有閒置連線池可回收。SQLiteDatabase.openDatabase 和 openOrCreateDatabase 共用這份記憶體資料庫索引。直接開啟支援已存在、允許建立、唯讀、游標工廠和損毀回呼。絕對路徑限套件私有目錄。關閉具名連線後可在同次執行中重開。關閉匿名資料庫會釋放其內容。依名稱或路徑移除資料庫後，舊連線存活到關閉，新開的同名連線使用獨立資料。程式結束後不保留資料。
- 支援 ContentValues 的常見型別、部分 [SQLiteDatabase](https://developer.android.com/reference/android/database/sqlite/SQLiteDatabase) 查詢與增刪改、參數繫結及巢狀交易。各層均標記成功才提交，任一層失敗則整筆回滾。[Cursor](https://developer.android.com/reference/android/database/Cursor) 讀取查詢結果快照，支援欄位索引、移動、空值、數字、文字及二進位資料。[rawQueryWithFactory](https://developer.android.com/reference/android/database/sqlite/SQLiteDatabase) 會叫用 APK 中的 CursorFactory，允許先繫結 SQLiteQuery 再以 SQLiteCursor 讀取結果。符合授權清單的唯讀 PRAGMA 可經此路徑設定連線，沒有結果欄時回傳空游標。query_only 可切換連線內的寫入限制。支援部分 SQLiteStatement、查詢前取消及 rusqlite 的陳述式快取，快取上限可設為 0 到 100。記憶體資料庫無法開啟 WAL，尚未提供跨工作階段儲存、多連線並行或完整的 Android 資料服務。
- 依 [SQLite 的限制建議](https://www.sqlite.org/security.html) 使用防禦模式、授權回呼、資源上限與查詢進度檢查。暫存資料留在記憶體，封鎖外部掛接、載入擴充及改寫限制的 PRAGMA。每套件工作階段最多 16 個資料庫，每庫主檔上限 512 頁，暫存檔上限 128 頁，單次查詢快照最多 16,384 列、4 MiB。這些限制不涵蓋程式其餘的原生庫。
- [內容量測](../src/bin/agenticos/android_direct/widget_measure.rs) 依父層規格、內距、邊距、字型或子檢視量測內容。FrameLayout 依子項的最大尺寸，LinearLayout 可依方向和權重分配空間。文字折行依字寬估算，尚未涵蓋所有字型替換及斷行規則。量測和實際繪製分開處理，Android 自訂版面仍由 APK 的回呼配置。
- [憑證與驗簽](../src/bin/agenticos/android_direct/certificates.rs) 支援 [CertificateFactory](https://developer.android.com/reference/java/security/cert/CertificateFactory) 從串流讀取單份 DER 格式的 X.509 憑證，上限 1 MiB。以 WebPKI 與 spki 解析公開金鑰，Signature 將 SHA-256、SHA-384、SHA-512 搭配 RSA PKCS#1 v1.5、SHA-256 或 SHA-384 搭配 P-256 或 P-384 的 ECDSA，以及 Ed25519 的驗簽交給現有 WebPKI 與 ring，每次資料上限 4 MiB。成功解析憑證並不表示受信任。匯入 APK 的簽章與 HTTPS 伺服器憑證仍分別依原有流程驗證。[曲線參數](../src/bin/agenticos/android_direct/ec_spec.rs)支援 ECFieldFp、ECPoint、EllipticCurve、ECParameterSpec 和 ECPublicKeySpec，參數建構與驗簽分離。呼叫者明確指定外部提供者時，KeyFactory 和 Signature 會在提供者所屬載入器建立 KeyFactorySpi 與 SignatureSpi，依序委派公開金鑰建立、驗簽初始化、資料更新及驗證。指定服務不存在時回報對應例外。測試使用 OpenJDK 暫時金鑰，驗證 RSA 及 ECDSA 簽章、拒絕變更資料和變更簽章，私鑰留在測試暫存目錄。
- Byte、Short、Integer、Long 的 decode 支援帶符號的十進位、八進位和十六進位。格式錯誤或超過目標型別範圍會拋出 NumberFormatException。手動建立的 StackTraceElement 保留檔名與行號，可比較內容及雜湊值。[自動擷取的堆疊](../src/bin/agenticos/android_direct/exceptions.rs)保留類別及方法，尚未解析 DEX 除錯行號。Thread.getStackTrace 可列出目前執行緒的 DEX 呼叫，查詢其他執行緒回傳空陣列。Arrays.toString 對物件陣列逐項呼叫元素的 toString。View 的診斷文字包括類別、工作階段物件編號、部分狀態、位置及資源 ID。
- [SAX](../src/bin/agenticos/android_direct/sax.rs) 讀取工作階段提供的 UTF-8 位元組串流。以 roxmltree 驗證文件後依序發出元素、命名空間、文字和處理指令回呼。文件上限 1 MiB、16,384 個節點及 96 層。不支援 DTD，也不會透過系統識別碼或外部實體讀取檔案或網路。
- [BreakIterator](https://developer.android.com/reference/java/text/BreakIterator) 接收字串後，依 Unicode 字素、單字、換行或句子規則建立 UTF-16 位置表。已驗證中文、組合字、代理對和空字串。尚未實作依語系查字典斷詞或直接讀取 CharacterIterator。
- [字集處理](../src/bin/agenticos/android_direct/charset.rs) 提供常見字集的名稱查詢、可編碼檢查、位元組陣列與字串互轉。Charset 可在 ByteBuffer 和 CharBuffer 之間以剩餘範圍編解碼。字元位置依 UTF-16 單位計算。InputStreamReader 可依字集讀取，預設 UTF-8 資產逐行讀取保留分頁，其他需收齊資料的讀取上限為 1 MiB。[壓縮串流](../src/bin/agenticos/android_direct/zip_stream.rs) 使用 flate2。GZIPOutputStream 與 DeflaterOutputStream 支援分段輸出、完成與關閉，同時最多開啟 32 個壓縮器。GZIPInputStream 與 InflaterInputStream 第一次讀取時收齊來源再解壓，壓縮前後各限制 4 MiB。Base64OutputStream 可連續寫入單一位元組和陣列片段，依 URL_SAFE、NO_PADDING、NO_WRAP、CRLF 與 NO_CLOSE 設定處理編碼和下游串流。DataInputStream 和 DataOutputStream 以大端存取基本型別，支援 Modified UTF-8 的長度檢查和讀寫。StringWriter 支援部分字串與字元陣列寫入，輸出上限為 1 MiB。MessageDigest 的 SHA-2 摘要使用專案已有的 sha2。clone 保留呼叫當下的摘要狀態，原件與副本可以分別繼續更新。支援取用 ByteBuffer 剩餘區間、指定摘要寫入範圍與 isEqual。[SecretKeySpec](https://docs.oracle.com/javase/8/docs/api/javax/crypto/spec/SecretKeySpec.html)、IvParameterSpec 和 GCMParameterSpec 會複製指定區間，存取器回傳獨立副本。SecretKeySpec 內部位元組由 zeroize 在釋放時清除，應用程式自己持有的陣列另計。[Cipher](https://docs.oracle.com/javase/8/docs/api/javax/crypto/Cipher.html) 的 AES/CBC/PKCS5Padding 及 PKCS7Padding 單次操作使用 RustCrypto 的 aes 與 cbc。AES/CTR/NoPadding 支援帶偏移的分段更新，使用 ctr。測試以自製資料比對 OpenJDK 17。KeyGenerator 支援 AES，預設使用系統安全亂數，沒有 Android 硬體金鑰服務。UTF-8、UTF-16、ASCII 及 ISO-8859-1 直接處理，部分東亞編碼採用 encoding_rs。Enum.getDeclaringClass 和 compareTo 沿用 EnumSet 的宣告型別判定，可處理各常數自訂的子類別。支援 Enum.valueOf 依實例名稱查詢、反射建立多維陣列、日期格式化與 64 位元整數轉字串。日期格式沿用既有的主機時區與部分格式字元，未完整支援語系。

### 畫面與事件

- 傳統 [BaseAdapter 清單](../src/bin/agenticos/android_direct/adapters.rs) 會呼叫 APK 的 getCount、getView、getItemId 和 isEnabled。資料變動時重新繫結，列的點擊與長按傳回索引及 64 位元識別碼。預覽只佈置前 8 列。ArrayAdapter 及其子類別仍用原來的文字摘要。輸入欄可使用 Editable.Factory 及 TextWatcher，焦點切換時呼叫監聽器。版面參數保留尺寸及邊距，排列仍簡化，轉場只顯示最終狀態。
- 自訂 Drawable 可透過 APK 的 draw 方法繪製，支援 BitmapShader 的相同水平與垂直重複模式、局部矩陣、部分狀態選擇器、色調和邊框。畫筆可使用 LinearGradient 與 RadialGradient，接受雙色或多個色標、可選位置、局部矩陣與畫筆透明度。RGB_565 圖像在寫入像素時量化為 5、6、5 位，內部仍用四位元組圖面。getPixels 與 setPixels 先檢查整個矩形和正負列距。

- [AnimatorSet](../src/bin/agenticos/android_direct/animator/sets.rs) 可一起或依序執行，支援相依順序、長度與手動定位。ValueAnimator.ofObject 使用 APK 提供的 TypeEvaluator 計算所屬區間的值。[LayoutTransition](../src/bin/agenticos/android_direct/animator/transition.rs) 提供五類版面轉場設定與監聽器，尚無完整逐幀插值。
- [重用 XML 版面](https://developer.android.com/develop/ui/views/layout/improving-layouts/reusing-layouts) 的每個 include 可覆寫識別碼及可見狀態。寬高同時提供時才用外層的配置參數。支援負座標、超出左側與上側邊界時裁切、相對內距與父容器的書寫方向。觸控依最近一次配置的繪製順序選取重疊檢視。[requireViewById](https://developer.android.com/reference/android/view/View#requireViewById(int)) 使用既有檢視樹，缺少指定 ID 會拋出 IllegalArgumentException。Activity、Window 和 Dialog 的 getCurrentFocus 按各自的檢視樹查詢，對話框焦點不會被背景 Activity 取到。isInLayout 僅在掛接的檢視進行尺寸、排版與版面變更回呼時為真。
- LayoutInflater 按 Context 保留 Factory 和 Factory2。若父容器覆寫 generateLayoutParams，將 XML 的 AttributeSet 交給該容器建立子檢視的參數，保留自訂類別與繼承欄位。動態加入子檢視時，沒有參數就向父容器取得預設值。若 checkLayoutParams 不接受先前的參數，會請新父層以 generateLayoutParams 轉換。載入版面時讀取 XML 資源索引，讓自訂元件透過 TypedArray 查詢部分數值、顏色、文字、資源及圖像。優先查 XML 直接設定的值，再查元件樣式、預設樣式與 Activity 主題，資源表中的主題可沿父樣式查詢。尺寸按 [TypedValue](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/util/TypedValue.java) 換算成像素。系統內建主題、延伸語系和所有 AttributeSet 方法仍未完整支援。
- 直接執行 APK 攜帶的 Android Support 類別。舊版 AppCompatActivity 和 Design 元件沿用桌面的既有接點。自訂元件可覆寫資料觀察者、樣式、圖片和版面邏輯。資料清單有更新或失效時，DataSetObservable 會依註冊的反向順序通知觀察者。
- [直接要求焦點](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r1/core/java/android/view/View.java)時會檢查目標本身是否可見及父層是否禁止子控制項取得焦點。[ViewGroup](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r1/core/java/android/view/ViewGroup.java) 在同一輪排版可暫時移除子檢視再掛回原容器。期間保留視窗連結，正式移除才發出回呼。View.inflate 沿用 Context 的 LayoutInflater 與 Factory2，指定父容器時自動加入。TextView 支援最大寬高及行距。量測和多行繪製均在行間加入倍數和額外像素，最後一行不追加。純文字預覽最多繪製 160 個字元，換行、寬度和字型處理仍為簡化實作。版面支援父子焦點順序、觸控焦點限制、測量長度與狀態位元、捲動容器填滿可用空間、相對左右方向與移動前後的矩形回呼。系統列狀態限工作階段內部，回呼依 [Android 9 View](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/view/View.java) 的公開遮罩過濾。工作階段依 [Android 9 預設值](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/res/res/values/config.xml) 關閉實體鍵盤選單提示。
- [狀態顏色](../src/bin/agenticos/android_direct/color_state.rs) 依排列順序套用顏色、主題、透明度、正反狀態和預設值。[狀態動畫](../src/bin/agenticos/android_direct/animator.rs) 支援以程式建立或讀取 selector 內嵌及參照的 objectAnimator。可將數個屬性透過 setter 套用至同一檢視。可測試終點，未支援任意 XML 屬性動畫集。
- 檢視的局部與全域可見矩形逐層套用二維變換、捲動與父層裁切，非直角旋轉以軸對齊外框計算。指定非空矩形的重繪會合併至桌面的完整畫格。父層狀態繼承可由子檢視設定。
- [文字選取](../src/bin/agenticos/android_direct/selection.rs) 以 UTF-16 碼元保存游標與兩端位置。EditText 與其 Editable 共用目前選取區間。鍵盤輸入支援插入、取代和退格。鍵盤動作取自 [EditorInfo](https://developer.android.com/reference/android/view/inputmethod/EditorInfo#IME_MASK_ACTION) 的動作位元，桌面沒有提供 Android 軟鍵盤。
- [GradientDrawable](../src/bin/agenticos/android_direct/gradient.rs) 支援程式指定的線性和放射狀色帶、方向、顏色位置、中心、半徑及圓角。沿用軟體畫布的變換和裁切，不支援掃描式漸層。
- [ShapeDrawable 與 PaintDrawable](../src/bin/agenticos/android_direct/shapes.rs) 共用畫筆及 Canvas，支援矩形、橢圓和統一半徑圓角。InsetDrawable 支援固定像素內縮，依外框更新子圖形座標並合併內距。視窗參數只作用在工作階段，未改變桌面尺寸及亮度。已連接視窗的 [ViewGroup](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/view/ViewGroup.java) 在新增子樹時同步通知父層和子層，移除時先解除子層。移除轉場中的子項時保留原位置與父容器，直到 endViewTransition。子項移除後不再占用其他項目的配置空間。
- [進度元件](../src/bin/agenticos/android_direct/progress.rs) 可切換等待圖形與進度圖形，保留目前及次要進度。支援上下限、圖形等級、回呼更換與程式設定 SeekBar 進度時的通知。尚未提供滑桿拖曳和完整的多層著色。
- 圖片可用最近鄰或雙線性取樣縮放，保留像素密度。自訂 ImageView 呼叫父類別的 onDraw 時，套用當下畫布的位移和裁切。容器有明確的子檢視或自身排版座標時，超出範圍的子檢視依 clipChildren 裁切。純粹按可用空間等分的桌面配置仍使用估算值。
- [圖示排程](../src/bin/agenticos/android_direct/frames.rs) 使用檢視、Drawable 和 Runnable 分別辨識每筆工作。換下前景、背景和 ImageView 圖示時解除舊回呼，並在畫格佇列取消相符的工作。測試讓前景與背景共用一個 Runnable，取消背景後前景仍執行一次。檢視可保存環境與投射陰影顏色，尚未模擬實體光源投影。支援次要按鍵、懸停監聽器、暫態計數與轉場名稱。指標事件以測試套件派送，尚未驗證桌面滑鼠的完整輸入路徑。
- [檢視動畫](../src/bin/agenticos/android_direct/tween.rs) 另讀取 res/anim 的透明度、位移、縮放、旋轉與 set，按子動畫的時長、延遲、插值和中心合成檢視子樹。TextView 可從 APK 文字樣式讀取繼承的字級、字型、色彩與提示色。Drawable 和 ImageView 的明確色彩濾鏡優先於既有著色，清除後保留原著色。
- [ImageView 點陣圖](../src/bin/agenticos/android_direct/display.rs) 支援等比、拉伸、對齊、置中裁切與原始尺寸。MATRIX 目前只使用單位矩陣。像素測試依 [Android 9 的縮放順序](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/widget/ImageView.java) 檢查八種模式的覆蓋位置與邊界。[Region](../src/bin/agenticos/android_direct/region.rs) 使用整數水平線段執行集合運算，可從裁切路徑產生區域，遮罩大小限制為 4,194,304 像素。
- [ViewPropertyAnimator](../src/bin/agenticos/android_direct/animator/view.rs) 以每個檢視的控制器合併屬性設定，支援絕對值、相對增量、取消、更新監聽與一次性開始和結束動作。沿用零動畫縮放。withLayer 暫存並還原圖層型別，尚未建立硬體快取。
- [ValueAnimator](https://developer.android.com/reference/android/animation/ValueAnimator) 沿用工作階段動畫縮放為零的設定。支援浮點、整數、ARGB、分段插值和手動進度。[Keyframe](../src/bin/agenticos/android_direct/animator/keys.rs) 可指定不同長度的區段。以區段終點的插值器計算區段進度，支援複製 PropertyValuesHolder 和依名稱讀取多個屬性。start 送出起點，下次畫格送出終點。取消或重啟後捨棄舊的完成事件。尚未支援有時長的連續動畫或任意物件估值。
- ImageView 可讀回向量圖、點陣圖與靜態圖像層級，亦可清除圖片。圖像類別依 XML 根節點辨識，並未實作完整的狀態切換或動畫。若桌面使用預設底色，會為程式指定的淺色文字提供深色背景。View.postOnAnimation 與 Choreographer 共用時序，尚未掛接的 View 等到掛接後才派送。

- 新增子檢視後，桌面會先完成掛接，再量測及排版。自訂檢視可透過 [onDraw](https://developer.android.com/develop/ui/views/layout/custom-views/custom-drawing) 和 dispatchDraw 呼叫 [Canvas](https://developer.android.com/reference/android/graphics/Canvas) 與 [Paint](https://developer.android.com/reference/android/graphics/Paint)。實作包括文字量測、文字、矩形、圓形、橢圓、直線及仿射變換。繪圖表面按檢視大小裁切。支援依序變更左右及上下邊界。父層可用 drawChild 繪製子檢視，亦可呼叫 View.draw 在傳入的畫布上繪製背景與派送自訂回呼。按壓漣漪只繪製靜態狀態，沒有完整的遮罩或漸變動畫。自訂父檢視可呼叫 [measure 和 layout](https://developer.android.com/reference/android/view/View) 量測子檢視並指定非負的相對座標，單一檢視最多 4,194,304 像素。
- [PathMeasure](https://developer.android.com/reference/android/graphics/PathMeasure) 與路徑布林運算共用曲線資料，量測時近似為折線。依輪廓保留閉合狀態，累加弧長並提供區段、位置與單位切線。每份量測限制 16,384 個取樣點。
- [VelocityTracker](https://developer.android.com/reference/android/view/VelocityTracker) 針對單點觸控，使用近期時間與座標估計雙軸速度，再依參數限制速度。文字排版沿用字素的 UTF-16 索引及雙向文字層級，提供游標位置與水平座標反查。
- [Path](https://developer.android.com/reference/android/graphics/Path) 支援絕對及相對直線、二次與三次貝茲曲線、四角圓角矩形、封閉路徑及兩種非反向填色規則。[computeBounds](https://developer.android.com/reference/android/graphics/Path#computeBounds) 計算含控制點的外框。[Path.op](../src/bin/agenticos/android_direct/path_ops.rs) 透過 kurbo 將曲線近似為折線，容差 0.01 個路徑座標單位，再用 [i_overlay](https://docs.rs/i_overlay/9.4.0/i_overlay/) 計算交集、聯集、正反差集和互斥或。兩個輸入合計最多 768 點，輸出最多 16,384 個操作。超限時回傳 false，保留目的路徑。畫布支援弧線、線帽、接合和斜接上限。PNG 解碼後由 [BitmapDrawable](https://developer.android.com/reference/android/graphics/drawable/BitmapDrawable)、ImageView 和畫布共用像素。每邊最多 2,048 像素，解碼結果計入 512 MiB 工作階段資料配額。層疊與排版仍有簡化，未支援透視矩陣、完整 Compose 或 GPU 繪圖。
- [BitmapFactory](../src/bin/agenticos/android_direct/bitmap_factory.rs) 接受位元組區段、輸入串流、APK 圖像資源和工作階段內已開啟的唯讀描述符。[解碼選項](https://developer.android.com/reference/android/graphics/BitmapFactory.Options) 支援僅讀尺寸、降採樣、指定密度與相容的可變點陣圖重用。inBitmap 與 [Bitmap.reconfigure](https://developer.android.com/reference/android/graphics/Bitmap#reconfigure(int,int,android.graphics.Bitmap.Config)) 共用初次配置的容量上限，支援在容量內縮小後再放大。單份輸入上限 8 MiB，每軸不超過 8,192 像素，總像素上限 4,194,304。PNG、JPEG、WebP、GIF 和 BMP 共用 image 解碼庫，動畫只讀首幀。尚未處理完整色彩空間轉換、九宮格資訊及所有取樣差異。測試比對 2 × 2 PNG 經位元組、串流、檔案描述符和 BitmapDrawable 繪製後的像素，並保留描述符的讀取位置。
- [Picture](../src/bin/agenticos/android_direct/graphics/picture.rs) 使用獨立的離屏畫布。記錄完成後保存軟體點陣快照，副本共用原圖。重播時套用目的矩形、目前矩陣與裁切。放大時不會重新細分向量路徑。寬高各限 8192，最多 4194304 像素。RectF 可先用正負無限大作為計算中的邊界，送到繪圖器前才檢查座標。
- [Canvas](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/graphics/java/android/graphics/Canvas.java) 的矩形與路徑裁切可求交集或扣除區域。儲存繪圖狀態時共用遮罩，釋放最後一份參照時歸還配額。文字、圖形、圖層與點陣圖共用裁切狀態。支援可寫的 sRGB ARGB_8888 和 ALPHA_8 點陣圖，透過 Canvas(Bitmap) 繪製。每邊最多 8,192 像素且總面積不超過 4,194,304 像素，兩種格式都以每像素 4 位元組計入配額。ALPHA_8 繪回畫面時採用畫筆顏色。PorterDuffColorFilter 和 PorterDuffXfermode 以 tiny-skia 合成。
- [BlendMode](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-10.0.0_r47/graphics/java/android/graphics/BlendMode.java) 另按 API 29 順序提供 29 個列舉值，供 Paint 和 BlendModeColorFilter 使用。舊 PorterDuff.MULTIPLY 對應 MODULATE。這些介面不計入 API 28 的 SDK 宣告統計。
- [新版 RenderNode](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-10.0.0_r47/graphics/java/android/graphics/RenderNode.java) 的 beginRecording、endRecording 和 RecordingCanvas 與 Android 9 的 [RenderNode](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/view/RenderNode.java) 以 CPU 點陣圖保留錄製結果，可依位置、二維矩陣和透明度合成。最多巢狀錄製 32 層，每層最多 4,194,304 像素。[Outline](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-11.0.0_r48/graphics/java/android/graphics/Outline.java) 保留路徑快照。錄製的圖層可依矩形、圓角矩形或路徑裁切，與既有畫布裁切區取交集。[軟體畫布](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-10.0.0_r47/graphics/java/android/graphics/Canvas.java) 回報未啟用硬體加速，enableZ 與 disableZ 保留提交順序。仍無依高度重排、三維旋轉或陰影。Paint 可保留字型、字距、傾斜和 hinting 選項，實際顯示取決於桌面字型，沒有執行字型 hinting。
- [文字方向](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/text/TextDirectionHeuristics.java)按 UTF-16 範圍讀取字串或字元陣列，依 Unicode 雙向類別判斷並略過隔離區段。[Character.getDirectionality](https://developer.android.com/reference/java/lang/Character) 同時支援單一碼元與整數碼點，回傳 Java 的方向常數。預設採用系統語系，無法取得有效值時使用 en-US。Locale 使用[ISO 二碼與三碼對照表](../assets/android-iso.tsv)，在開發機以 JDK 17 執行 `java scripts/android/ExportIsoCodes.java | diff - assets/android-iso.tsv` 可核對 437 筆語言與地區資料，涵蓋舊式語言代碼。TextUtils.getLayoutDirectionFromLocale 與 Configuration.setLocale 使用[從 ICU 產生的方向表](../tests/android_locale.py)，依明確指定的書寫系統、語言與地域、語言的順序查詢。不同 ICU 版本的規則可能不同。這項判斷不會自動完成雙向排版。
- 依本機 SDK 的 Material 主題解析常用 TextAppearance 字級、字族與顏色，保留應用程式明確覆寫的值。Resources.getFont 和 TypedArray.getFont 讀取 APK 內的字型檔或靜態 XML 字族，優先選擇接近 400 字重的正常字形。依 [Android 字型載入流程](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/content/res/ResourcesImpl.java#1064)，一般字族名稱留給上層處理。未連線下載字型提供者的內容。
- [字型資產](../src/bin/agenticos/android_direct/graphics.rs) 由 Typeface.createFromAsset 取得。依套件的資產規則讀取 TTF 或 OTF，僅接受目前工作階段的 AssetManager。每份最多 16 MiB，最多快取 128 條路徑。字重與斜體變體共用原始資料，字型度量、文字寬度和 Canvas 字形繪製共用來源。個別缺字可改用桌面字型，不保證完整的複雜文種塑形。
- [文字樣式](../src/bin/agenticos/android_direct/text_style.rs) 依 UTF-16 範圍處理常用的文字樣式。控制項的標籤可分段繪製前景與背景色、字級、上下標、刪除線和底線。[Paint 陰影](https://developer.android.com/reference/android/graphics/Paint#setShadowLayer(float,float,float,int)) 在 Canvas 的文字和路徑繪製前以九個偏移樣本近似，與 Android 的模糊效果仍有差異。單行和多行排版都能回報行框、基線與行距設定。
- [BoringLayout](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/text/BoringLayout.java) 支援一般單行文字、字型度量、基線、對齊和畫布繪製。量測字形邊界與繪製共用字形輪廓。含換行、定位字元、雙向控制字元、代理對或改變度量的樣式會交回一般排版路徑。數字可啟用固定字寬。
- [TextUtils.ellipsize](../src/bin/agenticos/android_direct/text_layout.rs) 支援開頭、中間及結尾省略。量測與版面共用字型，在完整字素之間切割，可保留原長度和回報移除區間的 UTF-16 索引。TextView 能保存斷行及斷字策略，目前排版仍使用共同的 Unicode 換行規則。
- [數量字串](https://developer.android.com/guide/topics/resources/string-resource#Plurals) 支援字串資源參照和格式參數。中文、日文、韓文、泰文、越南文、印尼文、馬來文只選 other，其餘語言以絕對值 1 優先選 one，找不到就選 other。尚未涵蓋各語言的完整複數規則。
- [ImageSpan](https://developer.android.com/reference/android/text/style/ImageSpan) 支援 Drawable 與 Bitmap 來源，可查詢圖形、來源名稱及垂直對齊，在量測時更新字型度量，並依照畫布位置繪圖。StaticLayout 可按原文索引呼叫 ReplacementSpan 的量測與繪製，在同一個字素範圍內保留替換物件及其行高。
- [StaticLayout.Builder](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/text/StaticLayout.java) 和單行排版共用基線、UTF-16 索引和繪圖回呼。以 [Unicode 斷行](https://docs.rs/unicode-linebreak/latest/unicode_linebreak/)和[字素群集](https://docs.rs/unicode-segmentation/latest/unicode_segmentation/trait.UnicodeSegmentation.html)決定換行，支援基本雙向重排、縮排、行距、靠齊及末端省略。限 16,384 個 UTF-8 位元組及 2,048 行。[樣式範圍查詢](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/text/SpannableStringInternal.java)比對型別、邊界及優先順序。未完成複雜字形塑形、斷字、最佳換行和完整的分段樣式繪製。
- Java 系統屬性僅存於各 APK 的執行環境中。System.getProperty 可讀取語言、國家等預設值，setProperty 與 clearProperty 不更動主機。System.getenv 僅公開 ANDROID_ROOT 和 ANDROID_DATA 兩個虛擬目錄。
- java.time 支援將毫秒時間戳轉為主機時區日期時間，並套用部分 [DateTimeFormatter](https://developer.android.com/reference/java/time/format/DateTimeFormatter) 格式，含引號與毫秒。未知格式會回報錯誤。
- [單指手勢](../src/bin/agenticos/android_direct/gestures.rs) 使用畫格迴圈派送按住、長按、點按、雙點、拖曳與滑動。速度用兩個端點和相隔時間估計。[ViewConfiguration](https://developer.android.com/reference/android/view/ViewConfiguration) 的最小縮放間距依 SDK 的 27 毫米換算為 160 dpi 下的 170 像素。查詢此數值不代表具備多指輸入。[Scroller 與 OverScroller](../src/bin/agenticos/android_direct/scroller.rs) 以單調時鐘推進，慣性距離依 [Android 9 OverScroller](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/widget/OverScroller.java) 估算，中途採三次減速曲線，尚未模擬越界後的第二段彈跳。
- [MotionEvent](https://developer.android.com/reference/android/view/MotionEvent) 可讀取單一指標的檢視內座標、螢幕座標、按下時間和事件時間。命中項目未接收按下事件且無點擊處理時，會沿父鏈找接收者。由接收者處理後續移動及放開。桌面用單調時鐘等候 500 毫秒，移動超過 8 像素會取消長按。命令列 `--long-press` 直接把同一個回呼推進到期限，不必等待。若 [onLongClick](https://developer.android.com/reference/android/view/View.OnLongClickListener) 消耗事件，放開後不再點擊。畫面摘要中的 `canvas_draws` 記錄自訂繪圖次數，`rgba_crc32` 用於比對畫面變化。
- 版面樹先計算控制項尺寸，再呼叫 [ViewTreeObserver](https://developer.android.com/reference/android/view/ViewTreeObserver) 的全域版面、繪製前與繪製回呼。控制項掛接時會合併先前登記的監聽者。繪製前回傳 false 時重排版，連續取消八次會停止。
- 桌面依單調時鐘派送 [Choreographer](https://developer.android.com/reference/android/view/Choreographer) 回呼。沒有接入硬體垂直同步，每輪回呼至少間隔約 16.7 毫秒。同一輪回呼共用時間戳，回呼內再排程留到下一輪。桌面等待輸入時也會處理到期的畫格與延遲工作。命令列 JSON 僅擷取初始畫面及指定操作後的畫面。
- [ViewTreeObserver](https://developer.android.com/reference/android/view/ViewTreeObserver) 可接收視窗焦點、觸控模式與捲動變更。焦點以目前 Activity 及對話框狀態決定。自訂畫布支援捲動位移，尚未涵蓋完整的捲動容器排版與慣性動畫。
- DisplayManager 與 WindowManager 共用工作階段選定的橫向或直向顯示區，回報固定 60 Hz 模式。這是工作階段的畫面尺寸與模式，未讀取主機顯示器設定。
- [Configuration](https://developer.android.com/reference/android/content/res/Configuration) 可比較及合併部分公開欄位。Resources 依實例保存顯示參數，更新時依 [Android 9 的密度與字體縮放規則](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/core/java/android/content/res/ResourcesImpl.java) 重算 DisplayMetrics，供資源尺寸和 TypedValue.applyDimension 使用。畫面配置、顯示方向、色彩和深淺模式分別套用遮罩。支援 [LocaleList](https://developer.android.com/reference/android/os/LocaleList) 的建構、去重、索引與語系標籤。桌面預設使用 960 × 540、160 dpi、英文（美國）與淺色模式。視窗識別、部分 Bundle 欄位、Java 系統屬性及唯讀顯示設定都限制在工作階段內。系統屬性不讀取主機環境變數。視窗識別不提供 Binder 通訊。
- 依 [Android 9 的選用函式庫規則](https://developer.android.com/about/versions/pie/android-9.0-changes-28#apache-p)，目標 API 28 以上的套件須宣告 org.apache.http.legacy 才會使用內建相容實作。SDK 的選用 JAR 供建置時產生 353 個公開類別的宣告。工作階段可保存 HTTP 參數、註冊路由、派送自訂攔截器及設定 HttpService，未提供實際的 HTTP 連線或監聽。
- [DexClassLoader](https://developer.android.com/reference/dalvik/system/DexClassLoader) 和 [PathClassLoader](https://developer.android.com/reference/dalvik/system/PathClassLoader) 只從目前應用程式的工作階段目錄載入 DEX 或封裝檔，按主套件、分割檔、額外 DEX 的順序查找。額外載入每次最多 16 MiB，併入 64 個 DEX、192 MiB 的總額度。找不到檔案或類別時，loadClass 會拋出 ClassNotFoundException。依 [Android ClassLoader](https://android.googlesource.com/platform/libcore/+/refs/heads/master/ojluni/src/main/java/java/lang/ClassLoader.java) 分開系統類別路徑與應用程式。系統與套件載入器共用平台類別的父載入器，系統載入器無權讀取套件私有類別。應用程式自行建立的 ClassLoader 可透過父載入器委派。PathClassLoader 允許覆寫 loadClass，在 findClass 與父載入器之間自行安排查找順序。librarySearchPath 不會授予任何主機路徑存取權。執行緒可暫時切換至工作階段內已登記的載入器。尚未支援多個私有 DEX 載入器各自定義同名類別、額外原生庫目錄或完整的類別命名空間隔離。
- ServiceLoader 讀取主套件和分割檔的 META-INF/services，第一次取用時才建立實例並快取。Vector 和 Stack 支援常用的清單操作、順序列舉及堆疊操作。
- DEX 先查接收物件及父類別的覆寫，再尋找最特定的介面預設方法。查詢匿名及區域類別時，按需讀取 [DEX 類別註解](https://source.android.com/docs/core/runtime/dex-format#dalvik-annotation-innerclass)。

### 媒體與畫格

- [OpenGL 矩陣](../src/bin/agenticos/android_direct/gl_matrix.rs)使用 glam 在 CPU 上處理欄優先的浮點數陣列。支援單位矩陣、反矩陣、轉置、矩陣與向量乘法、縮放、旋轉與平移。不可逆時保留目的資料並回傳 false。EGL10 與 EGL14 目前回報沒有可用的 EGL 顯示器，矩陣運算本身不會建立圖形裝置。
- [SurfaceView](../src/bin/agenticos/android_direct/surface_view.rs) 持有固定的 SurfaceHolder。依 [SurfaceHolder.Callback](https://developer.android.com/reference/android/view/SurfaceHolder.Callback) 在可見且配置完成後通知建立與尺寸變更，移除或隱藏時通知銷毀。依 [Android 9 的 SurfaceView](https://android.googlesource.com/platform/frameworks/base/+/android-9.0.0_r1/core/java/android/view/SurfaceView.java) 分別決定寬高，非正數沿用版面尺寸，配置前再檢查合計像素數。支援軟體畫布提交與依檢視範圍縮放。格式代碼會傳給應用程式，內部合成仍使用 RGBA，不提供硬體圖層或受保護的輸出。雙頁測試把 9×5 的畫格顯示在 36×20 的檢視中，核對回呼順序和輸出中心像素。啟用 setZOrderOnTop 後，畫格在一般控制項之後、系統提示之前合成。測試會在中心點疊上另一個控制項，確認置頂畫格仍然可見。
- [SurfaceTexture 與 Surface](../src/bin/agenticos/android_direct/surface.rs) 提供未綁定 GL 的軟體畫布。以 lockCanvas 繪圖、unlockCanvasAndPost 提交，經 Handler 通知新畫格。PixelCopy 從已提交的畫格複製或縮放至可寫 ARGB_8888 點陣圖。雙頁測試會核對新畫格完成前仍可讀取上一張的顏色。尚未支援 EGL、綁定 GL 紋理及硬體畫布。
- [媒體描述](../src/bin/agenticos/android_direct/codec.rs) 支援部分 MediaFormat、BufferInfo、CryptoInfo 與區段描述欄位。PlaybackParams 保存倍速、音高及音訊備援選項。[MediaCodec](../src/bin/agenticos/android_direct/media_codec.rs) 以同步輪詢或非同步回呼送入完整的未加密壓縮單元，依 [獨立程序](../linux/media/android-codec.c) 回報的能力列出 AVC、VP9、AAC 與 Opus。沒有助手或無法套用隔離時，清單為空。解碼器未公布裝置專屬的效能資料，[效能點和實測畫格率查詢](https://developer.android.com/reference/android/media/MediaCodecInfo.VideoCapabilities)回傳 null。影像以 RGBA 提交至 Surface，音訊輸出 16 位元交錯 PCM。保存微秒時間戳，指定時刻釋放時仍立即提交影像。尚無受保護內容處理或音畫同步。
- Camera 和 Camera2 都不提供攝影機。無電信訂閱時只保存 PhoneStateListener 的登記與取消，不讀取主機識別資料。

### 短音效

- [TextToSpeech](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/speech/tts/TextToSpeech.java) 尚未綁定任何合成引擎。初始化監聽器收到 ERROR，沒有可用語音或語音輸出。
- [MediaPlayer](https://developer.android.com/reference/android/media/MediaPlayer) 可由套件資源建立短音效。[Symphonia](https://docs.rs/symphonia/0.6.1/symphonia/) 直接解碼 WAV PCM、MP3 及 Ogg Vorbis，限單聲道或雙聲道、8 至 192 kHz，每份輸入上限 4 MiB。系統鈴聲使用 AgenticOS 內建提示音，無法指定主機檔案或網路來源。
- [RemoteCallbackList](https://developer.android.com/reference/android/os/RemoteCallbackList) 用本機 Binder 識別回呼。支援登記、取代、取消、廣播快照和停用。沒有跨程序死亡通知。
- [播放狀態與媒體資料](../src/bin/agenticos/android_direct/playback.rs) 支援 PlaybackState 建構器、緩衝位置、動作旗標、自訂操作及附加資料。MediaMetadata 支援文字、長整數、封面及評分參照。這些工作階段資料不提供影音解碼。
- [剪貼資料](../src/bin/agenticos/android_direct/clip.rs) 保留標籤、MIME 類型、文字、HTML、Intent 及 URI 參照。剪貼簿按工作階段和套件 UID 隔離，未串接主機剪貼簿。URI 不會觸發檔案存取或網路讀取。
- [MediaSession 與 MediaController](../src/bin/agenticos/android_direct/media_session.rs) 的權杖只在建立它的工作階段有效。Activity 與 Window 共用媒體控制器。播放、暫停和停止指令透過佇列傳給 APK 登記的回呼，實際播放狀態由 APK 提供。沒有接管主機的系統播放器或投放裝置。
- [AudioTrack](https://developer.android.com/reference/android/media/AudioTrack) 可經 Builder 建立靜態或串流緩衝區，接受 16 位元 PCM 的 byte[]、short[] 或 ByteBuffer。靜態音軌提供循環、暫停及定位。串流音軌依單調時鐘消耗樣本，按剩餘容量回報可寫入的完整聲道框數，暫停後可清空。現階段阻塞寫入也可能只接受部分資料。PlaybackParams 可在 0.25 至 4 倍間等比例調整速度和音高，尚無保留音高的獨立變速。AudioAttributes 保留擷取和觸覺設定，混音器不提供壓縮音訊卸載或硬體直通。每個工作階段最多 32 個來源，共用 4,194,304 個雙聲道取樣框的額度。音量只影響當前工作階段。[音訊焦點](../src/bin/agenticos/android_direct/audio/focus.rs)在 APK 工作階段內以接收者管理永久與暫時請求，經 Handler 派送焦點遺失及恢復事件，沒有跨應用程式音量控制。
- AudioManager 會列出工作階段唯一的 48 kHz 雙聲道 PCM 16 位元混音輸出。註冊 AudioDeviceCallback 時，將初始清單排入指定 Handler 或主佇列。重複註冊不重送，取消後舊事件失效。主機的麥克風和裝置插拔未接入。
- Linux 桌面與繪圖使用同一個單調時鐘。每 10 毫秒混合 480 個取樣框，以 48 kHz 雙聲道 S16_LE 輸出至既有的語音播放程序。管線塞滿時捨棄整批。尚未在 Linux 實機驗證喇叭輸出。命令列 JSON 測試不開啟裝置，獨立檢視器收到 PCM 後才開啟 SDL 音訊裝置，JSON 的 audio 記錄來源數量、播放數、輸出取樣率、峰值和 PCM 的 CRC-32。

### 架構與限制

| 主機 | 原生庫選取順序 | 驗證程度 |
|---|---|---|
| ARM64 | arm64-v8a，通過 AArch32 探測時再試 armeabi-v7a、armeabi | Apple Silicon 實機執行 ARM64，Linux ARM64 交叉建置 |
| x64 | x86_64 | Linux x64 交叉建置與機器碼反組譯，缺實機 |
| ARM64 上的 ARM32 | 獨立的 ARMv7 軟浮點呼叫慣例助手 | 交叉建置，缺可執行 AArch32 的 Linux 實機 |

純 DEX 不需要原生庫。單一套件不混合原生 ABI。檢查結果中的 `native_abi_matches` 反映主機架構是否吻合，`selected_native_abi` 含允許的 ARM32 選擇。路徑與 ELF 標頭不符時排除該 ABI。32 位元助手需要 [CPU 與核心均提供 AArch32](https://docs.kernel.org/arch/arm64/asymmetric-32bit.html)、4 KiB 分頁、安裝助手並通過探測。沒有模擬器備援。

### 原生介面

原生助手使用私有 socket 並限制執行時間。Linux 限制系統呼叫，macOS ARM64 開發助手要求系統能套用程序限制，失敗即停止。每個根函式庫有獨立程序，沒有跨程序共享原生狀態。單庫上限 64 MiB，64 位元每組映像上限 96 MiB。傳輸套件內原生庫時只使用同一 ABI，DEX 可以接收原生方法傳回的 long。桌面程序只當作數值處理，不能當作本機指標使用。

- [JNI 欄位存取](../src/bin/agenticos/android_direct/jni.rs) 依欄位宣告和接收物件核對型別。原生端可透過 `Set<Type>Field` 寫入已授權的 App 實例欄位，不提供平台私有欄位寫入。物件欄位只能寫入空參照或型別相容的已授權參照。byte、int、long、float、double 陣列可從欄位取回，在同一呼叫中依物件識別碼重用緩衝區。測試也檢查型別不符時保留原值，並由 DEX 讀回整數與浮點陣列。
- [JNI](https://developer.android.com/training/articles/perf-jni) 支援靜態匯出 `Java_` 和 `JNI_OnLoad` 的 `RegisterNatives`。依載入順序從根庫、其已載入的 DT_NEEDED 相依庫廣度優先尋找匯出的 Java 方法。JNI_OnLoad 僅呼叫根庫入口。不同根庫仍有各自的助手和相依庫實例。以 DEX 核對所屬類別、方法名稱、完整簽章與 native 標記，並檢查入口落在可執行區段。jni-sys 只提供 C 介面型別，沒有建立 Java 執行引擎。主程式與助手必須同時使用 JN14 通訊格式。Debug 的原生堆積統計只合計各助手登記中的 App 配置，不計宿主與橋接器，沒有另行保留的空閒池。long 與 double 陣列各元素分成低、高兩個 32 位元字傳送，再由助手重組。
- [直接緩衝區](../linux/android/native/src/bridge/direct.rs) 可用 NewDirectByteBuffer 建立，並透過 GetDirectBufferAddress、GetDirectBufferCapacity 存取。原生位址僅供助手在該次呼叫內使用。跨程序以授權參照和有界副本在回呼前後同步資料。每個緩衝區上限 4 MiB，每次呼叫至多 64 個、合計 16 MiB，當次累計傳輸上限 64 MiB。切片只同步自己的範圍，拒絕回寫變更至唯讀緩衝區。
- JNI 支援純量、具型別的物件參照、基本型別與物件靜態欄位、DEX 實例欄位讀取。可傳入、配置及回傳 boolean、byte、char、short、int、long、float、double 八種基本型別陣列，支援取得元素、釋放及區間讀寫。DEX 端驗證陣列長度及元素型別。支援讀取 DEX 字串，助手也能將新字串回傳給 DEX。父程序逐次核對型別和參照來源。除了空參照，本次可使用接收者、參數、物件陣列元素、已驗證的建構或回呼結果和該助手保留的全域參照。單次等待助手回應最多接收 65,536 則訊息，仍逐筆檢查資源與物件權限。測試套件在同一呼叫內連續核對 8,200 次欄位值。同一原生呼叫可持有最多 4,096 個基本型別陣列，另檢查每個陣列大小及傳輸總額。JNI 回呼可傳入基本型別及物件陣列。回呼前將傳入的基本型別陣列同步到 DEX 物件，同一物件只處理一次。回呼結束後將新內容寫回原配置，維持原生端借用的位址。PushLocalFrame、PopLocalFrame 管理巢狀區域參照。助手建立的字串依 [JNI 字串規格](https://docs.oracle.com/en/java/javase/21/docs/specs/jni/types.html)保留 UTF-16 碼元與 Modified UTF-8。呼叫結束後只保留全域參照。
- 64 位元助手提供 V、A 格式的建構子及靜態回呼，也支援回傳物件、布林值、int、long 或 void 的實例回呼。載入期間及正常呼叫中都可由 JNI 回呼 DEX，再進入同一助手的原生方法，最多 16 層。JNI 讀取 DEX 靜態欄位前，沿用 DEX 類別初始化流程。可重新拋出助手剛取得的例外。DEX 回呼拋出的例外只在當次原生呼叫中依索引保存，原生端可清除或重新拋出。工作執行緒可附加和卸離，獨立的 JNI 表格支援版本與參照操作，全域參照異動由主通道交付。背景工作仍無法同步回呼 DEX。ARM64 與 x64 依 ABI 分配整數、浮點暫存器及堆疊位置。64 位元直接呼叫最多接收 32 個 DEX 參數字組。以 23 個整數與布林值、9 個浮點數交叉檢查 Android 堆疊配置。
- [Bionic 緩衝區檢查](../linux/android/native/src/bionic/fortify.rs) 依 [AOSP fortify.cpp](https://github.com/aosp-mirror/platform_bionic/blob/main/libc/bionic/fortify.cpp) 與本機 NDK 標頭核對字串複製、搜尋與 fd_set 容量。超過宣告容量時助手退出，狀態碼為 125。fd_set 操作只更動傳入的位元，不操作主機檔案描述符。另支援部分寬字元、排序、搜尋、對齊配置、整數除法、時間差以及使用 Android va_list 的格式化與日誌。
- nanosleep、usleep 以單調時鐘及條件變數等待，檢查無效秒數和奈秒值。未支援以客體訊號中斷。NDK ATrace 依未啟用追蹤模式運作，不送出追蹤資料。
- [NDK 資產介面](https://developer.android.com/ndk/reference/group/asset) 接受已核對的 AssetManager 參照。取得授權的助手主執行緒可向主程序要求資產或目錄，單次 JNI 呼叫最多傳輸 64 MiB。每個助手最多保留 128 個資產及目錄控制代碼，共用 64 MiB 限額。64 位元助手能為未壓縮資產提供唯讀描述符，共用同一份記憶體。關閉資產後，已開啟的描述符仍能獨立讀取。用完兩者才歸還額度。
- 64 位元助手的 pread、pwrite、fgets 和強化版讀寫入口只處理助手內部檔案或描述符。強化入口依 NDK 標頭檢查容量。透過 libz-sys 靜態連入 [zlib](https://github.com/madler/zlib)，只公開記憶體壓縮、解壓、檢查碼和相關串流操作。未公開 gzopen 等接受主機路徑的函式。單雙精度數學函式依 [Bionic 宣告](https://android.googlesource.com/platform/bionic/+/master/libc/include/math.h) 對應，不將 long double 當成 double。
- 由 NDK 的 jni.h 建立 229 個 JNIEnv 及 5 個 JavaVM 入口的名稱和索引，編譯時核對偏移。未支援的表項會指出入口名稱並結束助手。保留欄仍為空。助手分別回報 ELF 載入、建構子、JNI_OnLoad 及原生方法階段。
- 64 位元助手支援 RELATIVE、GLOB_DAT、JUMP_SLOT、ABS64、[Android APS2](https://android.googlesource.com/platform/bionic/+/master/linker/linker_reloc_iterators.h) 與 [RELR](https://gabi.xinuos.com/elf/06-reloc.html)。支援同模組、分執行緒的部分 [ELF TLS](https://android.googlesource.com/platform/bionic/+/master/docs/elf-tls.md)，含 TLSDESC 與 x64 的動態位移。macOS ARM64 的 [TPIDR_EL0 用途](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/arm64/start.s)與 Android 不同。在含 PT_TLS 及本地 TLSDESC 的映像中，所有執行緒指標讀取均指向同一唯讀基址，解析器依各工作執行緒回傳對應的位移，包含編譯器移出迴圈的讀取。其他映像只接受已辨識的堆疊保護讀取，保留保護值比較與失敗處理。只重定位記憶體中的指令，原始 APK 與主機執行緒暫存器不變。
- 64 位元助手提供受限的 [dlopen 與 dlsym](https://android.googlesource.com/platform/bionic/+/refs/heads/main/libc/include/dlfcn.h)，查詢範圍限於已載入的 ELF 和明列的系統介面。部分檔案及目錄操作只使用每個助手自己的記憶體，限 16 MiB，不與 Java 檔案或其他助手共用。支援部分 [AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst) 與 x64 SysV 的可變參數格式化，限制輸出長度，拒絕 %n。日誌只送回本次工作階段。
- JNI 讀取受授權的 Java 字串時，以 UTF-16 碼元傳送，在助手內產生 Modified UTF-8。位元組陣列欄位若與方法引數為同一物件，沿用同一份可寫緩衝區。除回呼前後的同步外，原生方法成功返回時交回陣列內容。
- [libcore.io.Memory](https://android.googlesource.com/platform/libcore/+/refs/heads/main/luni/src/main/java/libcore/io/Memory.java) 的 byte、short、int、long 讀寫由原生助手處理。JNI 回傳的 long 或 long 陣列元素必須落在該助手登記的有效 Bionic 配置中，才能用於讀寫。64 位元助手回呼 DEX 時，若 long 引數指向有效配置，可在該次回呼內唯讀借用。回呼正常或因例外結束時，會一併撤銷此次借用及透過借用取得的間接參照。對齊且符合原生指標寬度與位元序的讀取，若指向同一助手的另一塊有效配置，可取得該區的唯讀參照。每個助手最多登記 1,048,576 塊 Bionic 配置，每個根庫最多保留 32,768 個可用範圍。未登記的配置無法透過此介面讀寫。每次操作都檢查唯一助手、範圍及配置編號。釋放或重新配置後舊編號失效。非對齊與大小端轉換都走相同檢查，未提供通用的程序記憶體存取。
- [Bionic 的跳轉緩衝區](https://github.com/aosp-mirror/platform_bionic/blob/main/libc/include/setjmp.h) 依 ARM64、x64 的大小分別儲存暫存器，限制在原執行緒內使用。工作階段未提供可變的訊號遮罩。getrandom 與 getentropy 使用助手套用程序限制前從系統取得的獨立種子。
- [未命名信號量](https://github.com/aosp-mirror/platform_bionic/blob/main/libc/bionic/semaphore.cpp)限同一助手內使用。支援執行緒屬性、成對清理回呼、[futex 相對等待](https://man7.org/linux/man-pages/man2/FUTEX_WAIT.2const.html)、[絕對等待與遮罩喚醒](https://man7.org/linux/man-pages/man2/FUTEX_WAIT_BITSET.2const.html)。傳入的系統呼叫編號與記憶體位址不轉交主機核心。
- 64 位元助手以四條原生工作執行緒提供有限的 pthread 建立、等待、分離、同步、執行緒私有資料及解構操作。入口須位於已載入的可執行範圍。主執行緒與每條工作執行緒各有獨立的 PT_TLS。每次重用工作執行緒前，重新複製初始化資料及清空未初始化區段。堆疊上限 2 MiB，主機另配置 1 MiB 保護區。只允許一般排程，不對主機送出訊號。Linux 在讀取 ELF 前透過 [seccomp TSYNC](https://man7.org/linux/man-pages/man2/seccomp.2.html) 同步限制所有執行緒，失敗即結束。Linux 實機測試會從 /proc 檢查五條執行緒的過濾狀態。本次只交叉建置，尚未在 Linux 實機驗證。
- 64 位元助手提供部分 [Bionic 語系](https://raw.githubusercontent.com/aosp-mirror/platform_bionic/master/libc/bionic/locale.cpp)、多位元組轉換和 [MediaFormat 鍵值](https://android.googlesource.com/platform/frameworks/av/+/refs/heads/main/media/ndk/NdkMediaFormat.cpp)。私有 mmap 僅接受匿名資料或工作階段檔案，最多 64 MiB 及 4,096 個區段，禁止固定位置及執行權限。mprotect 和 munmap 限於助手記錄的資料頁。
- 目前缺完整檔案系統、Binder、Google 服務、圖形及影音服務與純 NativeActivity。Bionic 的 syscall 只對應少數編號。gettid 和 getrandom 分別沿用助手執行緒識別碼與亂數來源。虛擬的唯讀 /dev/urandom 共用這個來源。工作階段檔案支援排他建立暫存檔與目錄、唯讀目錄描述符、fcntl 旗標和同一程序的 POSIX 記錄鎖。檔案不在助手之間共用，因此不會有其他程序持有相衝的鎖，不提供 OFD 鎖。pipe 與 pipe2 使用容量 64 KiB 的記憶體管線，阻塞最多兩秒。perror 寫入受限的工作階段日誌。直接使用 Linux 系統呼叫指令在 macOS 無相容性保證。

[NDK 函式表](../assets/android-ndk-functions.tsv)由 NDK 27.2 的 API 35 平台庫產生，包含 3,544 個函式名稱，分開記錄 ARM64 和 x64 的提供者。64 位元助手針對直接相依庫提供、無附加位移且明確標成函式的未實作強匯入，設置呼叫即終止的入口。第一次呼叫會回報函式名稱，不提供假回傳值。這些入口不列入 `--symbols` 或 dlsym。弱匯入仍可為空。對於未知強匯入、資料及其他必須立即解析的參照，64 位元載入器會彙整一個 ELF 所缺的必要符號，在執行建構子之前停止。命令列 JSON 的 `link_error` 會列出實際失敗的庫名、缺口總數及排序去重的符號名稱。回傳清單限制 2,048 筆、總長 256 KiB，單一名稱上限 4,096 位元組。若 `truncated` 為真，只能以清單估計共同缺口的下限。

## 補足 API 的流程

開發時使用 SDK／NDK 建立比對資料。一般啟動不載入 SDK、JAR 或 NDK。SDK 36 的 Java 公開宣告依目前的 `Build.VERSION.SDK_INT = 28` 過濾，涵蓋 android、java、javax、dalvik.system、org.json 和 org.xml.sax。這個值只是介面選擇的基準，沒有通過 Android API 28 相容性認證。

1. 先跑完整矩陣。把無入口、架構不符、原生庫問題與 Java 呼叫缺口分開。保留每個樣本的第一個停止點。
2. 用 SDK 的 `api-versions.xml` 核對類別、繼承、介面、方法完整簽章與欄位名稱。優先補能推進最多個樣本的共同方法。靜態引用數包含沒有走到的程式碼，不能當成功能覆蓋率。
3. 對原生庫依 ABI 比對 NDK 公開符號及 APK 自帶的直接相依庫。統計排除弱引用。間接相依庫、動態查找和符號版本仍需另查。NDK 的[連結用程式庫](https://android.googlesource.com/platform/ndk/+/master/docs/BuildSystemMaintainers.md)只用來核對介面。
4. 選用既有的 Rust 函式或依 Android 行為補實作，加入可觀察的畫面、數值或例外測試，再跑同一批樣本。SDK 的[方法宣告](https://developer.android.com/training/testing/local-tests)不能代替方法行為。

在本次固定版本下，SDK 篩出 4,316 個類別、35,019 個方法、22,010 個欄位。產生的 2,405 筆父型別與介面資料用於轉型、例外捕捉及 [Class.getInterfaces](https://developer.android.com/reference/java/lang/Class#getInterfaces())。API 28 版本表決定可見範圍，SDK 36 的 class 檔提供宣告順序，缺少的項目以 XML 順序接在最後。APK 自訂型別直接讀取 DEX 宣告順序。回傳的陣列各自獨立，基本型別沒有介面。SDK 36 另提供 2,979 筆[系統資源名稱與編號](../assets/android-resource-names.tsv)。其中可直接確定的[公開單值資源](../assets/android-resources.tsv)有 234 筆，含 185 個色彩、27 個字串、12 個布林值、6 個尺寸及 4 個整數。產生器排除需要條件旗標的數值。APK 內的資源則從 resources.arsc 的套件、型別和名稱池讀取，按查詢的型別建立反向索引。樣式、陣列等複合資源在 [Android 的參照解析](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-9.0.0_r1/libs/androidfw/AssetManager2.cpp)中保留資源編號。交叉比對 SDK 36 的 android.jar 後，有 4,267 筆[類別修飾旗標](../assets/android-class-flags.tsv)、21,954 筆欄位、34,729 筆直接匹配的方法宣告。另有 8,493 筆覆寫或介面實作可沿繼承關係找到同原型的 API 28 宣告，合計 43,222 筆。版本表會省略部分覆寫，無法確定 API 28 每個覆寫的實際旗標。這些筆數只表示可查詢的宣告。另有 652 筆經 SDK 核對過的 RustyDroid 常數、212 筆 SDK 公開單值資源（27 筆文字及 185 筆色彩）、135 種列舉的 894 個公開值、21 個目標 ABI 共用的 NDK 平台庫名稱。這份平台庫清單也用於建立函式表。API 35 的表格僅用於辨別可延後報錯的函式，API 28 仍是 SDK 與 NDK 覆蓋報告的共同基準。列舉值依 android.jar 的 [ACC_ENUM 欄位旗標](https://docs.oracle.com/javase/specs/jvms/se21/html/jvms-4.html#jvms-4.5)及版本表篩選，支援名稱與同一值的物件識別。SDK 的排列順序不能推論實際 ordinal。下列十一種圖形與排版列舉已核對 Android 9 宣告順序，提供 values 與對應序號，包括 [ImageView.ScaleType](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/widget/ImageView.java)、 [Layout.Alignment](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/text/Layout.java)、[TextUtils.TruncateAt](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/core/java/android/text/TextUtils.java)、[Paint.Align、Paint.Style、Paint.Cap、Paint.Join](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/graphics/java/android/graphics/Paint.java)、[Path.FillType、Path.Direction](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/graphics/java/android/graphics/Path.java)、[PorterDuff.Mode](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/graphics/java/android/graphics/PorterDuff.java) 和 [Region.Op](https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/android-9.0.0_r61/graphics/java/android/graphics/Region.java)。

資源編號可能直接寫入 DEX。工具使用 SDK 36 的 `public-final.xml` 核對公開編號，再從 `strings.xml`、`colors.xml`、`config.xml`、`dimens.xml` 取得單一常值，獨立於 API 28 的 Java 成員表。包含較新平台的系統色票，使用 SDK 預設色值，未按裝置桌布動態配色。

## 影音解碼測試

Linux 的媒體套件會將解碼器放在 `/opt/agenticos/agenticos-android-codec`。macOS ARM64 在主程式同一目錄尋找助手，使用 FFmpeg 開發標頭、pkg-config 和 C11 編譯器。先建置發行版，再以一般使用者執行以下測試。

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror linux/media/android-codec.c \
  -o target/release/agenticos-android-codec \
  $(pkg-config --cflags --libs libavcodec libavutil libswscale libswresample) \
  -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation
python3 tests/android_codec_smoke.py target/release/agenticos-android-codec
AOS_ANDROID_CODEC_SMOKE=1 python3 tests/android_activity_smoke.py target/release/agenticos
```

macOS 的視訊助手偵測 VideoToolbox 與 FFmpeg 後端是否支援 AVC 和 VP9。在隔離規則中只額外開放解碼服務的 Mach 查詢，軟體與音訊助手沿用原本的限制。透過 [FFmpeg 的 VideoToolbox 實作](https://ffmpeg.org/doxygen/trunk/videotoolbox_8c_source.html)取得硬體畫格、成功讀回才計入 `hardware_video_frames`。實際提交至 Surface 另計 `hardware_rendered`。色彩轉換與傳送 RGBA 仍使用 CPU。Linux 版仍採用軟體解碼。在支援兩種硬體格式的 Mac 上，測試命令可加上 `--require-hardware` 驗證實際輸出。

[解碼器測試](../tests/android_codec_smoke.py) 使用本機 FFmpeg 產生紅色色塊和正弦波。四種格式均驗證微秒時間戳、畫格數、清空和程序結束。啟用雙頁測試的影音選項後，測試 APK 另從資產讀取 H.264 和 AAC，呼叫 MediaCodec，驗證 PixelCopy 讀回像素、唯讀 PCM 緩衝區和結尾訊號。另用 [MediaCodec.Callback](https://developer.android.com/reference/android/media/MediaCodec.Callback) 測試非同步 AAC，核對清空後的重新啟動、輸入及輸出格式通知、時間戳與結尾訊號。JSON 的 `codec` 欄位分別計算交給 APK 的影像、音訊及已提交的影片畫格，並依媒體類型列出啟動次數與送入的封包數。命令列的 `--wait-video N` 等候累積提交 N 個影片畫格，和 `--wait-view` 共用 96 次重繪上限。預覽圖不計入。首末兩次提交影像的時間戳以微秒表示，未提交則是 null。執行中斷時，同樣的統計放在 `at_failure.codec`。這些本機測試不需要網路。

[解碼程序協定](../src/bin/agenticos/android_direct/decoder.rs) 僅接收編號、媒體參數及二進位編碼封包。程序會先套用 macOS 沙箱或 Linux seccomp，只保留本機 socket。解碼不讀取 APK 指定的路徑或網址，不向原生 JNI 助手新增權限。單一封包上限 4 MiB，每個解碼畫格最多 4,194,304 像素，單次回覆最多 32 個畫格且不超過 32 MiB。

## 驗證

使用 Rust 1.97 以上、Python 3 與一般桌面帳號。編譯 AgenticOS 不依賴 Android SDK。建立測試 APK 會使用 SDK 的 aapt、dexdump、android.jar、NDK 標頭與連結用程式庫、Zig 及 Rust 工具鏈內的 LLD。SDK 及 NDK 只在開發機產生比對資料與樣本。請先確認下載清單中的來源，完整測試會執行 APK。

在已設定 ANDROID_HOME 的開發機執行下列步驟。預設比對平台為 android-36，NDK 為 27.2.12479018，可用 ANDROID_NDK_HOME 指向已安裝版本。工具不會啟動 SDK 模擬器。雙頁與 JNI 回呼測試在建置 APK 時使用 JDK 17 的 javac 和 SDK 的 D8，雙頁測試另用 aapt。測試 APK 的 DEX 在 AgenticOS 直接執行。

```sh
cargo build --locked --bin agenticos
cargo build --locked -p agenticos-android-native
cargo build --release --locked --bin agenticos
cargo build --release --locked -p agenticos-android-native
cargo test --locked --bin agenticos android::
cargo test --locked -p agenticos-android-native
out=build/android-direct
mkdir -p "$out"
python3 -m pip install --target "$out/sdk-tools" pyelftools==0.32
python3 tests/android_native_smoke.py target/debug/agenticos "$out/fixtures" --build --require-native
cargo test --locked --bin agenticos android::direct::compatibility_tests -- --ignored
cargo test --locked --bin agenticos android::direct::concurrent:: -- --ignored
cargo test --locked --bin agenticos fixture_ -- --ignored
python3 tests/android_activity_smoke.py target/debug/agenticos --sdk "$ANDROID_HOME"
PYTHONPATH="$out/sdk-tools" python3 tests/android_compatibility.py target/release/agenticos \
  "$out/samples" "$out/compat-30" --download
cargo test --locked --bin agenticos android_x_path -- --ignored --nocapture
cargo test --locked --bin agenticos downloaded_assets -- --ignored --nocapture
cargo test --locked --bin agenticos android::direct::audio:: -- --include-ignored --nocapture
```

[儲存與圖像測試](../tests/android_activity/Storage.java) 與雙頁測試合併建置。驗證建表、版本升級、交易回滾、唯一鍵例外、重新開啟、二進位與長整數欄位、不可掛接第二個資料庫、RGB_565 量化與負列距、文字緩衝區、多維陣列及字集處理。

另外核對 QR Code 內容時，先在測試用 Python 環境安裝 Pillow 和 zxing-cpp，執行下列指令。一般測試僅比較桌面像素與輸入前後的變化。獨立解碼只讀取桌面傳回的畫格，不會開啟 QR Code 內的網址。

```sh
python3 tests/android_direct_smoke.py target/release/agenticos build/android-direct/samples --decode-qr
```

[雙頁測試](../tests/android_activity_smoke.py) 會臨時編譯[測試程式](../tests/android_activity/First.java)，並以直接執行模式驗證五個畫格。測試含清單停用元件、Intent 修改後的快照、生命週期順序、結果及取消、最後一頁結束、套件資訊、兩種主題、版面工廠、畫格排程、點陣圖與向量圖、動態捷徑、有序集合和主機環境變數隔離。此 APK 不計入網路樣本。

本機已有樣本後可省略 `--download`，之後只要重跑 `tests/android_compatibility.py`。同一平台與同一清單使用相同輸出目錄。程式先檢查互動回呼及畫面，接著依序產生 `matrix.log`、`sdk.json`、`symbols.txt`、`ndk.json`、`link-errors.json` 與 `android-compatibility.md`。若先前有畫面的樣本失敗，測試會以非零狀態結束，保留之前的 `baseline.json`。清單或主機改變時請另選輸出目錄。公開方法依 SDK 宣告類別與完整簽章合併，原生符號依 ABI、庫名與受影響的套件數統計。在 `link-errors.json` 裡，`failures` 記錄首次連結失敗的必要符號，`shared` 將同一 ABI 上至少兩個樣本實際缺少的符號合併。可能來源由 NDK 公開宣告比對。除了缺口數量，也要看 `matrix.log` 裡的實際啟動堆疊。

獨立資產測試先核對清單中的 SHA-256，從各套件取得合併後的檔案索引，再用 Java 串流與自行編譯的 [NDK 測試庫](../tests/android_native/assets.c) 分別讀取每個檔案。兩條路徑都與 ZIP 的檔案長度及 CRC-32 比對。測試只把外部套件當成資料來源，不啟動其 Activity 或載入其原生庫。可用 `AOS_ANDROID_SAMPLES` 與 `AOS_ANDROID_FIXTURES` 指定目錄。

這 30 份樣本中有 12 份含資產。3,169 個檔案共 281,900,003 位元組，在兩條路徑都通過比對。Pixio 有 342 個檔案、YouTube 有 546 個、LINE 有 51 個、Facebook 有 2,196 個。這些是資料讀取結果，與下方的首畫面判定分開。即使助手無法執行某個 ABI 的原生庫，仍可讀取套件內的資料。

獨立音效測試核對清單中 30 份套件的 SHA-256，掃描主檔和分割檔 res/ 下的音效。LINE 35 份、YouTube 14 份、Facebook 7 份、Chance 和 Sheepy Horn 各 1 份，共 58 份。10 份 WAV、3 份 MP3 和 45 份 Ogg 均能解碼，通過 48 kHz 混音非靜音、播放終點及結束後靜音測試。這項測試不執行套件程式碼。

另用 FFprobe 比對來源取樣率，58 份均相符。用 FFmpeg 輸出雙聲道 S16_LE，比對重新取樣前的取樣框數，39 份相同。19 份有差異的 Ogg，內建解碼長度均符合 [Vorbis 最後一頁的取樣位置](https://xiph.org/vorbis/doc/Vorbis_I_spec.html)。另外有一份 res/4f-.ogg，兩邊均輸出 78,016 框，較最後一頁標示少 128 框。上述檢查不保證兩種解碼器輸出的每個取樣值相同。

獨立 AndroidX 測試從有對應 ABI 的原始 APK 取得 DEX 宣告與原生庫，略過 Activity 啟動。可用 `AOS_ANDROID_SAMPLES` 指定其他樣本目錄。兩組輸入分別驗證不同權重下的曲線段數、端點、原始陣列與回寫結果。

Linux 桌面安裝在 `/opt/agenticos`，測試時請使用已安裝的主程式和助手。ARM64 Linux 可再加 `--require-arm32`，要求 32 位元實際通過。交叉建置前加入 `x86_64-unknown-linux-musl`、`aarch64-unknown-linux-musl` 與 `armv7-unknown-linux-musleabi` 三個 Rust 目標。macOS ARM64 的助手放在主程式旁。

更新型別、類別旗標、方法、欄位、列舉表及公開資源用 `python3 tests/android_sdk.py "$ANDROID_HOME/platforms/android-36/data/api-versions.xml" --generate`。更新 NDK 平台庫名稱和 JNI 函式表時以 `tests/android_ndk.py NDK目錄 樣本目錄 輸出.json --generate` 產生。更新常數用 `python3 scripts/import-android-constants.py "$RUSTYDROID" "$ANDROID_HOME/platforms/android-36/android-stubs-src.jar"`，其中 RUSTYDROID 指向上述固定提交。腳本校驗來源與授權。ARM64 可在原生測試加入 `--arm64-loader "$ANDROIDRECOMP"`，使用提交 `4a2004953e396fca04e940c300cad7c9f5fa77f3` 核對上游載入器和 256 組整數運算。

## 本次樣本

[完整相容性報告](android-compatibility.md)列出每個套件的第一個實際停止點。

[測試清單](../tests/android_samples.tsv)記錄 24 個 F-Droid、2 個 Androguard 與 4 個 APKPure 樣本的網址及 SHA-256。雜湊用於確認測試檔一致，不能證明發行者身分。原始 APKPure 的 .com 連結回傳 HTTP 403，下載改用 .net 相同路徑，核對套件名稱與版本碼。LINE 與 Pixio 的 latest 固定為本次取得的版本。

| 樣本 | ARM64 實測 |
|---|---|
| Bad Pixels、Red Screen | 滑動換色及紅色像素，另驗證桌面傳輸與關閉 |
| Dados、Eval、Bizzle | 點擊產生結果、兩個運算式得 14.0 與 9.25、繁中輸入與文字監聽 |
| Hello World、TestActivity | 點擊通知及 Toast 文字 |
| Numeric Riddle Generator | 說明頁、切換對話框與數字從 0 改成 1。外部寫入遭拒。補上 ZipInputStream 後尚未複測示範 ZIP |
| Android SDK Easter Egg Showcase | 顯示說明，關閉後載入向量圖與主畫面，點擊執行後顯示 false |
| Heading Calculator | 自訂元件、子版面及數值格式化，按鍵輸入 TAS 100、WD 90、WS 20 後顯示 TH 12、GS 97 |
| Bouncy | 桌面拖曳灰圓，驗證圓心從 (480, 270) 移至 (600, 330)，原位置恢復白色 |
| [Gloomy](https://f-droid.org/en/packages/io.github.mority.gloomy/) | 上滑調亮、左滑改色，再反向恢復。命令列核對中心 RGB 依序為 (49, 0, 0)、(189, 0, 0)、(189, 158, 0)、(189, 0, 0)、(49, 0, 0)。桌面另測連續拖曳與實際像素 |
| ChessClock | 初始雙方顯示 10:00。連續換手兩次，驗證三個畫面及兩側計時區的自動重繪。另測選單、兩位玩家不同時間、單位切換、輸入、重新開啟設定、關於及重設對話框。改為秒並設為 102 秒與 10 秒，返回時核對 1:42 與 0:10。另用桌面 Esc 驗證返回與取消後的畫格 |
| Ethic Notes | 從空清單新增繁中筆記，確認字數、儲存、從清單重開、修改、再讀及確認刪除後回到空清單，共檢查 14 個畫格 |
| QRShare | 由 APK 自行產生 QR Code。ZXing-C++ 2.3.0 從桌面像素讀出預設專案網址，輸入「A中」後讀回完全相同的 UTF-8 位元組。未驗證分享、匯出及長按選單 |
| Signboard | 長按、移動取消、開啟編輯視窗、反色、文字輸入與重繪。同一工作階段再次開啟時，核對編輯欄和歷史清單 |
| Sheepy Horn | 首畫面為黃色，初始靜音。矩陣測試連續點擊兩次，都取得非靜音的 48 kHz PCM 樣本。額外測試曾有一次 10 毫秒取樣為靜音，單獨重跑 12 輪共 24 次點擊均有訊號。尚未確認偶發靜音原因，未驗證實體喇叭 |
| Decibel | 兩次拖曳圓環，在桌面核對旋鈕從左上方移到正上方再到右側的像素。保持 Boost 關閉，未改動主機音量 |
| CPRBeat | 首畫面顯示 02:00，在 Compressions 和 30:2 之間來回切換，核對選取顏色及復原後的畫面。960 × 540 的下緣有選項未完整顯示，未驗證計時及節拍 |
| Operator 7 | 顯示 Compose 權限提示。點擊空白處後連按兩次 Try Again，檢查回呼工作量、繪製次數及桌面三列文字像素。沒有 root 或 Shizuku，未取得程序表 |
| Chance 2.5.2，版本碼 243137 | 載入 2 個 DEX，使用 APK 內的二進位 XML 建立 Compose 畫面。960 × 540 桌面畫格顯示 Setup、Rolls、Dice、Groups 及兩排骰子。CLI 首畫面有 1,465 次繪製，呼叫深度最高 422。桌面測試核對分頁底線、骰子顏色和關閉程序。未通過持續執行及點擊測試 |
| YouTube 1561325185 | 9 個 DEX，每個 ABI 有 37 個原生庫。啟動時另載入 1 個 DEX。libelements.so 與相依的 libgoogle3.so 已通過載入與 JNI_OnLoad。單獨執行時，MainActivity 完成 onCreate、onStart、onResume 及首次繪製，英文環境顯示「Device not compatible」，繁中環境顯示「裝置不相容」。按確認或返回鍵均結束 Activity。載入指定的 Google 套件並明確授權網路後，已驗證未登入首頁、搜尋與公開影片播放。詳見下方測試 |
| [Pixio 遊戲](https://play.google.com/store/apps/details?id=com.pixio.google.mtd) 1.115.0，版本碼 605 | 6 個 DEX、18 個 ARM64 原生庫。base 與 config.arm64_v8a 的版本一致，libpairipcore.so 先前缺少的 40 個必要符號已全部解析。通過 ELF 建構子、JNI_OnLoad 和 APK 資源讀取後，在 macOS ARM64 執行原生方法時助手收到 SIGSYS，未到達 UnityPlayerActivity |
| LINE 151510251 | 12 個 DEX、75 個 ARMv7 原生庫。本機無 AArch32，未進入 App |
| Facebook 708120026 | 1 個 DEX、15 個 ARMv7 原生庫。本機無 AArch32，未進入 App |

初期 Pixio 和 YouTube 共缺的 40 個符號對應 35 個 libc.so 與 5 個 libdl.so。本次核對兩份啟動清單及助手匯出名稱，40 個共同缺口均已補上。所有測試套件直接引用的 1,163 個 NDK 公開符號中，助手可提供的名稱由 293 個增至 396 個。這次比前版多出 5 個樣本有引用的符號，分別來自 libc 和 libandroid。先前新增的 20 個包含 19 個 libc 及 1 個 liblog 符號。自製格式化測試庫的 ARM64 與 x86_64 版本均直接引用這 20 個符號，已在 ARM64 執行並驗證輸出。這不能證明函式行為完整。僅憑 SIGSYS 無法確定具體系統呼叫。Pixio 尚無首畫面，YouTube 首畫面是相容性提示。

原版 YouTube 1561325185 單獨啟動時，會呼叫 [Google Play services 的可用性檢查](https://developers.google.com/android/reference/com/google/android/gms/common/GoogleApiAvailability)。在 macOS ARM64，點擊 OK 及按返回鍵的兩次測試都取得首個畫格，RGBA 的 CRC32 均為 562996909，操作後回報 `finished=true`。單獨驗簽後重測返回鍵，結果一致。9 個 DEX 有 286,344 個含程式碼的方法，其中 2 個超過原本的 16,384 個碼元上限。啟動所需的一個靜態初始化方法長 27,477 個碼元，已執行完畢。

另以已驗簽的 Play 商店（版本碼 85292100）和 Google Play 服務（版本碼 265031013）進行測試。原版可以比對簽署憑證並繼續初始化。這組測試以 `--with-apk` 加入額外套件，只供查詢宣告與簽章。在唯讀套件模式下已驗證可連續繪製五幀，第一幀為底色，接下來四幀顯示「No connection」。這組測試與下列單套件的相容性統計分開。

在同一台 macOS ARM64 主機改用 `--with-code-apk` 載入已驗簽的 Play 服務，Play 商店保留唯讀。原版應用程式載入 GmsCore_OpenSSL，libconscrypt_gmscore_jni.so 在 JNI_OnLoad 註冊了 336 個方法。帳戶查詢回傳空清單。開放 www.youtube.com 和 youtubei.googleapis.com 後，原版程式完成未登入首頁。畫面由原版 Litho、Yoga、libelements.so 與宿主的文字量測、繪製介面共同產生。搜尋欄輸入 Big Buck Bunny 後，按 Return 觸發原版 onEditorAction。另授權 i.ytimg.com 後，搜尋結果能顯示 WebP 縮圖。

在同一次工作階段另授權浮動影音節點的 /videoplayback 路徑，點擊縮圖後，原版播放器建立 Surface，取得 HTTP 200 的 application/vnd.yt-ump 串流，經 MediaCodec 送入 VP9 與 AAC 封包。測試以已提交影像的時間戳、實際畫面變化及非靜音 PCM 判讀播放。僅有預覽圖、成功連線或單一解碼畫格都不列為播放成功。直向視窗已核對結果標題和頻道。捲動、登入、DRM、直播與完整長片仍未驗證。工作階段沒有通用垃圾回收，網路、物件與資料量皆有上限。延遲較長的網路操作與繪圖仍可能使播放停頓。

YouTube 指定版本的 libgoogle3.so 最初有 744 個無法解析的必要符號。以本輪修正前的 592 個為基準，與助手匯出名單交集為 88 個，包含 28 個資料符號與 60 個函式。這是依名稱比對，部分函式僅支援特定參數。其餘 504 個在 NDK 函式表中，尚未實作。通過原生載入只表示這次啟動已走到後續 DEX，不能據此判定可播放。完整測試清單的增量另包含未列入這 592 個符號的介面。

可從專案根目錄執行以下命令，重新核對原始樣本與目前的啟動結果。

```sh
shasum -a 256 build/android-direct/samples/com.google.android.youtube_1561325185.apk
target/release/agenticos --android --direct build/android-direct/samples/com.google.android.youtube_1561325185.apk --json
```

使用相同的三份測試檔驗證未登入首頁時，先核對檔案版本。下列指令只供願意載入指定 Play 服務程式碼、允許原版 App 向兩個網域連線的測試環境使用。原生助手維持離線。使用者資料不會從宿主帳戶匯入，請勿在測試工作階段登入。每次重跑會建立新目錄，畫格檔從 0 起算。網路速度和非同步回呼順序會影響首頁出現的畫格。

```sh
(
  set -e
  shasum -a 256 -c - <<'SHA256'
b033d852f561093e128b9df68e05d7283271a1b0d6493b95ee9c0f5ce88c021c  build/android-direct/samples/com.google.android.youtube_1561325185.apk
444e41ee8ef6ec8c55815087c51c28e516ea32f93d856f8bdd0025bb6fc36bc2  build/android-direct/youtube/com.android.vending.apk
81a7cb9db9f6dd53f61b74be74592b2f41fccfc08aaed5f1c91318eb47624e77  build/android-direct/youtube/com.google.android.gms.apk
SHA256
  frames=$(mktemp -d build/android-direct/youtube/home.XXXXXXXX)
  echo "$frames"
  set -- --frame-png "$frames/0.png"
  for i in $(seq 1 15); do
    set -- "$@" --next-frame --frame-png "$frames/$i.png"
  done
  target/release/agenticos --android --direct build/android-direct/samples/com.google.android.youtube_1561325185.apk \
    --verify-sdk "$HOME/Library/Android/sdk/build-tools/36.0.0" \
    --with-apk build/android-direct/youtube/com.android.vending.apk \
    --with-code-apk build/android-direct/youtube/com.google.android.gms.apk \
    --https-host www.youtube.com --https-host youtubei.googleapis.com \
    "$@" --json > "$frames/result.json"
)
```

若要測試輸入，將上方設定 `set --` 與整段 `for` 迴圈替換為下列三行，保留驗簽、檔案核對與網域設定。兩個資源 ID 來自本次測試版本。這段操作在輸入完成後停止，不送出搜尋。畫格與輸入內容會留在測試目錄。

```sh
  set -- --wait-view 0x7f0b1259 --next-frame --next-frame --frame-png "$frames/home.png" \
    --tap 468 187 --wait-view 0x7f0b12d4 --next-frame --tap 260 23 \
    --text "Big Buck Bunny" --frame-png "$frames/input.png"
```

在 macOS ARM64 的發行版重跑時，這組操作等待 14 幀、回報 7 幀。結果檔確認三份套件均已驗簽、首頁清單出現，最後的搜尋欄包含完整的測試字串。

要送出搜尋並顯示縮圖，可使用 zsh 或 Bash。將上述範例的 `home.XXXXXXXX` 改成 `search.XXXXXXXX`，在執行器的網域選項加上 `--https-host i.ytimg.com`，並把 `set --` 和迴圈改成以下操作。這會送出公開搜尋詞，搜尋結果、回應時間和圖片都可能隨時間改變。

```sh
  set -- --wait-view 0x7f0b1259 --next-frame --next-frame --frame-png "$frames/home.png" \
    --tap 468 187 --wait-view 0x7f0b12d4 --next-frame --tap 260 23 \
    --text "Big Buck Bunny" --frame-png "$frames/input.png" --text $'\n'
  for i in $(seq 1 42); do
    set -- "$@" --next-frame
  done
  set -- "$@" --frame-png "$frames/results.png"
```

macOS ARM64 發行版首次重跑取得 50 幀，另等候 14 幀。三份套件均通過驗簽，搜尋結果第 30 幀已顯示縮圖。可在本次測試輸出目錄比對 home.png、input.png、results.png 與 result.json。此測試到搜尋結果為止，沒有點擊影片。

#### 互動播放測試

先依上方指令建置本機檢視器和隔離解碼器，核對三個 APK 的 SHA-256。以下操作會讓原版應用程式以未登入狀態連線，搜尋詞與播放要求會送往指定服務。請勿輸入私人資料。以已安裝 JDK 17 並可執行 apksigner 的帳號，在專案根目錄執行下列命令。各項授權只適用於這一次啟動。

```sh
build/android-direct/android-viewer target/release/agenticos \
    build/android-direct/samples/com.google.android.youtube_1561325185.apk \
    --portrait --verify-sdk "$HOME/Library/Android/sdk/build-tools/36.0.0" \
    --with-apk build/android-direct/youtube/com.android.vending.apk \
    --with-code-apk build/android-direct/youtube/com.google.android.gms.apk \
    --https-host www.youtube.com --https-host youtubei.googleapis.com \
    --https-host yt3.ggpht.com --https-host yt3.googleusercontent.com \
    --https-host i.ytimg.com --https-endpoint 'rr*---sn-*.googlevideo.com/videoplayback'
```

等到首頁顯示搜尋框，點擊後在頂端輸入 `Big Buck Bunny`，按 Return，確認縮圖符合預期再點擊。關閉視窗會結束工作階段。命令列自動測試可在同一份搜尋範例中增加上述影音節點參數，確認結果位置後再追加下列操作。下方命令列座標沿用橫向範例。若在 APK 路徑之後加上 `--portrait`，本次直向測試的首頁搜尋框位置為 `--tap 270 187`，第一筆結果為 `--tap 260 175`。畫面內容和位置可能隨服務調整，請先核對要點擊的項目。

```sh
  set -- "$@" --tap 454 285 --wait-video 1 --frame-png "$frames/first.png" \
    --wait-video 30 --frame-png "$frames/title.png" \
    --wait-video 60 --frame-png "$frames/playing.png"
```

2026-12-22 在 macOS ARM64 以發行版執行原版 APK 1561325185。測試從直向首頁送入搜尋和點擊事件，在隱藏的 SDL Metal 視窗讀回實際合成結果。從首個 PCM 區塊開始觀察 21.13 秒，633 個 VP9 畫格都由 VideoToolbox 解碼，607 個提交至 Surface。首末提交時間戳相差 21.03 秒。檢視器共收到 575 個畫面、2,027 個 10 毫秒音訊區塊，更新 509 次影片紋理、完成 510 次影片圖層合成後正常退出。音訊使用虛擬裝置，未驗證實體喇叭、長片穩定度或逐幀同步。檢視器在無 GPU 模式另通過啟動和關閉測試。

2026-12-22 的另一輪測試沒有指定語系，也沒有載入既有偏好。系統回報 zh-Hant-TW，原版 YouTube 的搜尋、首頁、訂閱內容、個人中心及留言均出現繁體中文。點擊搜尋結果後，播放中的影片和下方的推薦影片卡可同時顯示。已確認 XML 主題背景、透明度、文字片段顏色、頻道頭像和縮圖。當時播放頁主標題和部分按鈕標籤仍可能空白。

同輪的發行版桌面測試實際讀回 SDL Metal 合成畫面，從第一個影片圖層起觀察 22.99 秒。VideoToolbox 硬解全部 686 個 VP9 畫格，664 個提交給 Surface，首末提交時間戳相差 22.8 秒。檢視器收到 500 個畫面與 2,206 個音訊區塊，完成 432 次影片合成。第 1、3、5、8、12、16、20 秒相鄰取樣的影片區域像素均不同。音訊使用 SDL 虛擬裝置，未驗證實體喇叭。獨立命令列測試也顯示搜尋結果及播放下方包含頻道與觀看次數的推薦卡片。

修正子檢視繪製順序後，在同一台主機的發行版重測。原版可在 dispatchDraw 內透過 getChildDrawingOrder 交錯繪製文字、圖片和角標。搜尋結果顯示 10:35 和 9:57 兩張片長角標。播放畫面可見標題、頻道、觀看次數、發布時間、按讚數、下載、儲存、檢舉、留言內容和 Shorts 縮圖。這次觀察 22.574 秒，674 個 VP9 畫格全部使用 VideoToolbox，646 個提交給 Surface，首末時間差 22.4 秒。檢視器完成 405 次影片圖層合成，收到 475 個畫面和 2,147 個音訊區塊。第 1、3、5、8、12、16、20 秒的相鄰影片取樣均有像素變化。音訊使用虛擬裝置。測試結果與畫面留在本機 `build/android-direct/youtube/原版介面與服務驗證/`。

另一次發行版測試在隱藏的 SDL Metal 視窗讀回畫面並傳送點擊。控制列的上一支、暫停及下一支按鈕分開顯示。於播放器顯示 0:05 時暫停，間隔 1.966 秒取得兩張圖，影片左側 155 × 146 像素完全相同，音訊區塊停在 430。再按播放後 3.269 秒取樣，相同範圍的像素已變動，音訊區塊增為 612。整次觀察 24.485 秒，硬體解碼 626 幀，虛擬音訊裝置收到 1,765 個區塊。這次只操作中央按鍵，當時上方工具列有圖示重疊。

此測試使用未登入的原版 APK。YouTube 此時在首頁回傳「輸入搜尋字詞，開始使用 YouTube」，沒有提供首頁推薦影片。搜尋結果、影片下方的推薦與首頁分開判定。依 [YouTube 觀看記錄說明](https://support.google.com/youtube/answer/16089387?hl=zh-Hant)，首頁內容會受觀看記錄設定和累積資料影響。啟動器沒有自動登入、模擬觀看記錄或發送至額外的播放統計端點。此次未登入測試點擊探索圖示後，畫面仍停留在搜尋提示。首頁工具列更新後也曾缺少左側標誌。

重複測試中曾在搜尋或切換播放頁時遇到 `libelements.so` 呼叫 `abort()`，原生助手回報後結束工作階段。另有一次等候網路資料逾時，後續已允許傳輸工作在平台回呼等候佇列期間推進。上述單次成功紀錄不能推算播放成功率。完成文字元件尺寸、視窗回呼後重新配置與 PCM 連線關閉修正後，再以發行版測試三次。兩次搜尋 `Big Buck Bunny`，一次搜尋 `Big Buck Bunny 60fps 4K`。三次均在載入結果時於 `NodeTreeProcessorImpl.jniSetElement` 中止，未進入播放器。相同中止在這些修正前也曾出現，後續診斷發現其中一條中止路徑會呼叫簽章為 `(IJJ[J[JIIZJI)[I` 的量測方法，當時 JNI 回呼無法處理該組陣列。補上基本型別陣列同步、唯讀借用、字型載入與計時介面後，已能再度取得搜尋結果並播放。

#### 2026-12-22 修正後的直向播放

發行版在 macOS ARM64 直接執行 YouTube 原版 APK，依系統選擇 zh-Hant-TW。另以已驗簽的 Play 服務和商店 APK 供此次工作階段使用。在未登入的首頁點擊搜尋，輸入 `Big Buck Bunny`，辨識 Blender 官方短片縮圖後才點選。測試過程未點擊贊助內容或回答問卷。

播放器的收合箭頭顯示在左上，字幕與設定按鈕分列右上。相對版面支援指定的定位目標不存在時改靠父層。文字按鈕的預設外觀依實際繼承關係判斷，自訂 View 名稱以 Button 結尾時不會再被縮成藍色矩形。觀看頁可同時顯示影片、標題、頻道、操作列、留言及 Shorts 或其他推薦縮圖。

| 發行版實測項目 | 結果 |
| --- | --- |
| 首張影片合成後觀察時間 | 32.431 秒，包含暫停 |
| VP9 硬體解碼 | 871 幀，共 871 幀解碼 |
| 提交至 Surface | 844 幀，首末時間戳相距 28.966 秒 |
| SDL2 Metal | 更新影片紋理 520 次，GPU 合成 566 次 |
| 暫停 | 間隔 2.159 秒取樣，左側 155 × 146 像素無變化，虛擬音訊裝置沒有新增區塊 |
| 繼續播放 | 3.248 秒後相同區域已有變化，新增 297 個音訊區塊 |

本次合計收到 2,811 個音訊區塊，正常關閉。各階段的幀數分開計算，硬體解碼幀數不代表實際螢幕更新次數。截圖與數據保存在本機 `build/android-direct/youtube/原版介面與服務驗證/`，檔名以「修正後」開頭，另有 `結果.json`。未驗證實體音訊裝置、完整片長、投放或字幕切換。先前曾出現滿意度問卷擠壓列表的情形，最後一輪沒有出現問卷，無法確認該版面。部分表情符號可能缺字。未登入的首頁仍是搜尋提示。

先前的 macOS ARM64 橫向測試使用軟體解碼，命令列測試另等候到第 90 個已提交的影片畫格。三次影音請求都收到 HTTP 200，解碼 98 個 VP9 畫格和 157 個 AAC 音訊幀，首末提交時間戳相差 3.20 秒。另用桌面通道以滑鼠與鍵盤事件從首頁開啟相同影片，從第一個 PCM 區塊起觀察 30.02 秒。畫面從片頭前進至溪流和樹洞。共收到 2,912 個 10 毫秒區塊，其中 2,910 個有非零樣本，合計音訊長度 29.12 秒。這是桌面通道的資料量，無法證明全程無斷音或音畫完全同步。檢視器另以 SDL 虛擬裝置驗證啟動與關閉，未測實體喇叭。

#### 下載樣本回歸測試

使用相同的 30 份網路樣本和最佳化建置在 macOS ARM64 測試，本輪有 22 款出現首畫面（73.3%），含 Chance 與 YouTube 的提示框。其中 20 款通過指定操作，包含 Operator 的權限提示與重試。Gloomy 的 APK 帶有 ARM64 原生庫，這次啟動及滑動均未載入它。這是固定清單的成績，不能推算其他 APK 的相容率。Signboard 的歷史紀錄僅驗證同一工作階段內的讀寫。

Chance 在沒有操作時送出兩個桌面畫格，接著背景工作呼叫 `Xml.newPullParser()` 時停止。這條路徑需要讀取一般 XML 串流。另用 CLI 點擊 Groups 時停在 `RecordingCanvas.saveLayer`，點擊第一組骰子右方箭頭時，Protobuf 解碼器要求配置 110,384 個字元的陣列，超過單一 char[] 65,536 個元素的限制。

其餘 8 份中，Ethic QR Scanner 因未提供相機而呼叫 finish，清理時停在 CameraCaptureSession 的建構子。Tiny Music Player 要求以外部 Activity 選取音訊檔，工作階段沒有可用的選檔程式。其餘 6 份為 2 份缺少啟動 Activity、2 份只有 ARM32、1 份缺少 DEX、1 份 Pixio 在原生執行時停止。實測先確認子檢視完成掛接，以免將掛接失敗前的空白背景算成首畫面。

### 另測的 ARM64 分割套件

[補充清單](../tests/android_arm64_samples.tsv)有獨立的 SHA-256 與下載網址，不替換固定清單中的 ARMv7 樣本，也不納入上述 30 份。使用 ARM64 主機重跑時，指定另一個目錄。

```sh
python3 tests/android_direct_smoke.py target/release/agenticos build/android-direct/heap --arm64-variants --download
```

| 補測版本 | 選定 ABI | 本機實測停止點 |
|---|---|---|
| [Facebook 591.1.0.61.56](https://apkpure.net/facebook-app/com.facebook.katana/download) 708120027，與 708120026 同版號 | arm64-v8a，15 個原生庫 | 1 個標準 DEX，已在 attachBaseContext 排入主執行緒訊息。找不到啟動類別 `FbMainTabActivity`。資產中另有非標準的次要 DEX 儲存檔，未載入 |
| [LINE 15.2.1](https://apkpure.net/jp/line-calls-messages/jp.naver.line.android/download/15.2.1) 150210469，早於原樣本 15.15.1 | arm64-v8a，78 個原生庫 | 11 個 DEX，進入 `LineApplication.onCreate`，讀取設定、泛型父類別、套件資料與電信服務後，遇到未捕捉的 `IllegalStateException`，訊息為 `TrackingServiceContext`。尚未確認例外根因 |

兩份都尚未出現首畫面。測試時另用 SDK 的 `apksigner` 驗證原版與補測版的每個 APK。同一套件的主檔及分割檔簽署者憑證摘要相符。一般執行路徑不會呼叫 SDK 驗簽。

### 其他驗證

先前另測本機 Adaptive Icon、Netflix、DBZ。Adaptive Icon 載入兩個 DEX 並顯示藍色中心。Netflix 有七個 x64 目錄下的 ELF 架構不符，ARM64 路徑停在排程執行緒池。DBZ 經過 ClassLoader，曾停在缺少 libOpenSLES.so，當時重跑則遇到 ELF 同一分頁需要同時寫入與執行，助手拒絕載入。

[自製雙頁 APK](../tests/android_activity_smoke.py) 同時測試 [DEX 註解](../tests/android_activity/Annotations.java)、[工作階段行為](../tests/android_activity/RuntimeChecks.java)、[平台介面](../tests/android_activity/PlatformChecks.java)、[二進位 XML 與樣式](../tests/android_activity/XmlChecks.java) 和 [SQLite 游標工廠和參數繫結](../tests/android_activity/Storage.java)。平台測試包含巢狀泛型與萬用字元、子清單、列舉集合、位元組操作、混合模式、主佇列訊息順序及取消、重複排程、立即關閉、檔案映射與隔離、集合修改、設定型別、反射和視窗邊界。工作階段測試包括背景暫停與主執行緒喚醒、文字讀寫、鎖衝突、刪除後同名重建、檔案移動、拒絕跨套件寫入、取消回呼、UTF-16 代理對與 SHA-256。測試使用 JDK 和 Android SDK 建置 APK，執行時只啟動 AgenticOS。另以 Rust 驗證損毀 XML、共享欄位、逾時、錄製圖層與輪廓裁切的像素。

48 組本機產生的測試 APK 另搭配一份分割 XAPK。新增的 [JNI 回呼測試](../tests/android_native/arraycallback.c) 用 JDK 17、SDK d8 和 NDK 建置，核對八種陣列值、long 陣列的雙向更新與別名，並確認借用期間拒絕寫入和越界，回呼結束後拒絕直接與間接讀取。NDK 測試另查核計時與未啟用追蹤的回傳值。整體測試涵蓋 Java 與原生資產、超過 20,000 個碼元的 DEX 方法、數學與壓縮、焦點及工作回呼、控制項重排、桌面畫格自動喚醒、背景連續等待與睡眠、同架構選取、跨庫符號及建構子、混合整數和浮點引數的堆疊傳遞、JNI 配置與回傳陣列、ThrowNew 在原生端清除再拋回例外並由 DEX 父型別捕捉、非對齊原生像素讀寫、間接配置讀取及寫入拒絕、巢狀 setjmp 與 longjmp、NDK 延後報錯與未知符號拒絕、私有資料映射、JNI 靜態與實例回呼、同庫巢狀呼叫、直接緩衝區同步、建構子、巢狀區域參照、欄位、例外與字串、JNI 動態註冊、方法及欄位查詢、未實作入口、位元組與物件參照往返、非法參照拒絕、記憶體檔案、格式化、字串容量超限拒絕、執行緒、動態查找、TLS、壓縮重定位、損毀資料與不相容架構。30 個下載樣本中有 13 個帶目標架構的 ELF，13 個均相依 libc、libdl 和 libm，11 個匯出 JNI_OnLoad。8 個 ARM64 APK 的 [AndroidX Path 原生庫](https://github.com/androidx/androidx/blob/androidx-main/graphics/graphics-path/src/main/cpp/pathway.cpp)各註冊 8 個方法，對圓錐曲線轉換的兩組測試均得到 1 段與 8 段。這包含 YouTube 的獨立圖形元件，不納入首畫面成功數。

[獨立的 RustJava 比對](../tests/android_rustjava_coverage.py)只列出註冊的方法原型，未建立 JVM。30 個樣本的 4,973 個 java.* 不重複方法引用，有 1,144 個直接符合，另有 227 個可能透過繼承符合，合計 27.6%。未計 abstract，未驗證每個方法的行為。RustJava 沒有加入產品相依性。
