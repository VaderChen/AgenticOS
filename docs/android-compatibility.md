# Android 網路樣本相容性

本輪共檢查 30 個樣本，22 個產生首個畫面。測試只涵蓋指定操作，未測登入、網路服務或完整功能。樣本版本與雜湊見[下載清單](../tests/android_samples.tsv)，測試環境及驗證步驟見[直接執行說明](android-direct.md)。

## 共通停止原因

只統計實際啟動中第一個未通過的操作。同一套件只計一次。

| 套件數 | 原因 |
|---:|---|
| 2 | `主機 arm64-v8a 無可用的同架構原生庫，套件包含 ["armeabi-v7a"]，ARM32 原生支援 false` |
| 2 | `沒有可啟動的 MAIN／LAUNCHER Activity` |

## 各套件結果

ABI 欄顯示本輪選用的架構，無相容架構時改列檔內架構。載入數只計算首畫面回報的根函式庫，未計入間接相依庫。「—」代表未取得計數，啟動中途停止時也可能已載入原生庫。

| 套件 | 版本碼 | DEX 數 | ABI | 原生庫載入數 | 首個畫面或停止原因 |
|---|---:|---:|---|---:|---|
| `com.byarchitect.operator` | 7 | 1 | arm64-v8a | 0 | 已顯示 |
| `com.chessclock.android` | 31 | 1 | 無 | 0 | 已顯示 |
| `com.github.jameshnsears.chance` | 243137 | 2 | arm64-v8a | 0 | 已顯示 |
| `com.google.android.youtube` | 1561325185 | 9 | arm64-v8a | 2 | 已顯示對話框 `裝置不相容` |
| `com.mendhak.sheepyhorn` | 5 | 1 | arm64-v8a | 0 | 已顯示 |
| `com.page.bizzle` | 2 | 1 | 無 | 0 | 已顯示 |
| `com.rr.numio.decibel` | 1 | 1 | arm64-v8a | 0 | 已顯示 |
| `com.tmendes.dadosd` | 4 | 1 | 無 | 0 | 已顯示 |
| `com.trianguloy.isUserAMonkey` | 3 | 1 | 無 | 0 | 已顯示對話框 `AndroidSDK easter egg showcase` |
| `com.trianguloy.numericriddlegenerator` | 7 | 1 | 無 | 0 | 已顯示對話框 `Readme` |
| `com.veszelovszki.signboard` | 7 | 1 | 無 | 0 | 已顯示 |
| `com.wchung.qrshare` | 22 | 1 | arm64-v8a | 0 | 已顯示 |
| `de.rhab.helloworld` | 1 | 1 | 無 | 0 | 已顯示 |
| `dev.alcini.cprbeat` | 6 | 1 | arm64-v8a | 0 | 已顯示 |
| `dudeofx.eval` | 102 | 1 | 無 | 0 | 已顯示 |
| `io.github.ebraminio.bouncy` | 1 | 1 | 無 | 0 | 已顯示 |
| `io.github.mority.gloomy` | 5 | 1 | arm64-v8a | 0 | 已顯示 |
| `org.debian.eugen.headingcalculator` | 4 | 1 | 無 | 0 | 已顯示 |
| `org.jpi59.ethicnotes` | 3 | 1 | 無 | 0 | 已顯示 |
| `org.vi_server.red_screen` | 3 | 1 | 無 | 0 | 已顯示 |
| `tests.androguard` | 1 | 1 | 無 | 0 | 已顯示 |
| `tk.al54.dev.badpixels` | 4 | 1 | 無 | 0 | 已顯示 |
| `com.dosse.clock31` | 5 | 1 | 無 | — | `沒有可啟動的 MAIN／LAUNCHER Activity` |
| `com.facebook.katana` | 708120026 | 1 | 未選用 armeabi-v7a | — | `主機 arm64-v8a 無可用的同架構原生庫，套件包含 ["armeabi-v7a"]，ARM32 原生支援 false` |
| `com.martinmimigames.tinymusicplayer` | 4 | 1 | 無 | — | `未處理的 Java 例外 Landroid/content/ActivityNotFoundException; 沒有可處理 android.intent.action.GET_CONTENT audio/* 的 Activity` |
| `com.pixio.google.mtd` | 605 | 6 | arm64-v8a | — | `JNI com/pairip/VMRunner.executeVM([B[Ljava/lang/Object;)Ljava/lang/Object;: libpairipcore.so 執行原生方法時原生助手退出（signal: 12 (SIGSYS)）` |
| `com.zinaro.cachecleanerwidget` | 1 | 1 | 無 | — | `沒有可啟動的 MAIN／LAUNCHER Activity` |
| `jp.naver.line.android` | 151510251 | 12 | 未選用 armeabi-v7a | — | `主機 arm64-v8a 無可用的同架構原生庫，套件包含 ["armeabi-v7a"]，ARM32 原生支援 false` |
| `org.jpi59.ethicqrscanner` | 4 | 1 | arm64-v8a | — | `android.hardware.camera2.CameraCaptureSession.<init>()V` |
| `org.rayg.streaktracker` | 12 | 0 | arm64-v8a | — | `套件沒有 DEX，尚未支援純原生入口` |

## 介面缺口

實測平台為 arm64-v8a，SDK 公開介面基準為 API 28。依實際停止的套件數排序，同一個繼承方法依 SDK 的宣告類別合併。靜態引用只用於排定優先順序。

| 停止套件數 | 靜態引用套件數 | 平台宣告 |
|---:|---:|---|
| 1 | 2 | `android.hardware.camera2.CameraCaptureSession.<init>()V` |

## 原生函式庫

13 個樣本含目標架構原生庫，合計直接引用 1,163 個不重複的 NDK 公開符號。助手提供其中 396 個名稱。統計涵蓋所有目標 ABI，未納入弱引用、間接連結或動態查找，也未驗證每個函式的行為。

| NDK 函式庫 | 缺少的公開符號數 | 引用函式庫的套件數 |
|---|---:|---:|
| `libc.so` | 304 | 13 |
| `libGLESv3.so` | 184 | 3 |
| `libGLESv2.so` | 141 | 3 |
| `libvulkan.so` | 86 | 1 |
| `libGLESv1_CM.so` | 72 | 2 |
| `libmediandk.so` | 64 | 3 |
| `libandroid.so` | 60 | 8 |
| `libEGL.so` | 28 | 5 |
| `libnativewindow.so` | 11 | 2 |
| `libOpenSLES.so` | 10 | 2 |
| `libz.so` | 6 | 3 |
| `libdl.so` | 3 | 13 |
| `libjnigraphics.so` | 3 | 4 |
| `liblog.so` | 2 | 8 |
| `libm.so` | 2 | 13 |
| `libstdc++.so` | 2 | 2 |
