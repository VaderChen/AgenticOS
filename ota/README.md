# TB-X705F 的 Linux 救援與 OTA

這台平板的主系統已安裝 Alpine Linux 3.24.4 ARM64。原廠 Bootloader 從 `boot` 載入 Lenovo 的 Linux 核心與 Alpine initramfs，再進入內部 eMMC 上可寫入的根檔案系統。獨立的 `recovery` 仍是 Lenovo 原廠版本。Mac 可透過 USB Fastboot 重裝已在此機開機驗證的 Linux。

## 這台平板已驗證的範圍

| 項目 | 結果 |
| --- | --- |
| 型號與儲存 | 實機回報 `X705F`、`msm8953`、eMMC。原廠系統是 Android 9，版號 `TB-X705F_S210214_220725_ROW` |
| 開機配置 | 原廠 Fastboot 回報已解鎖。`boot`、`recovery` 各 64 MiB，分別位於 `mmcblk0p21`、`mmcblk0p22`。持久化 `cache` 位於 `mmcblk0p26`。板型設定以分割區標籤尋址 |
| Linux 與根檔案系統 | `uname` 回報 `3.18.120-perf-g829252a-dirty aarch64`。根檔案系統位於 ext4 的 `/cache/agenticos-linux/rootfs`。重開機後，開機識別值改變，先前寫入的檔案仍可讀回 |
| 畫面 | 背光與 framebuffer 持續啟用。依實機校正順時針 90 度，前鏡頭朝上時以 1920 × 1200 橫向顯示。重開機後會套用板型預設值。目前固定橫向，姿態感測器的自動旋轉尚未啟用 |
| USB 更新與登入 | 已配對實機，經原廠 Fastboot 寫入 Linux 的 `boot`，重開機後可從 Mac 的 USB 序列埠登入。此 Bootloader 對 `fastboot boot` 回覆 `unknown command`，也不支援用 `fastboot fetch` 讀回映像 |
| 原廠分割區 | 沿用原廠分割表。原 Android `userdata`（`mmcblk0p52`）已依持有者決定格式化為 ext4，標籤為 `AGENTICDEV`，掛載於 `/var/lib/agenticos-dev`。從實機讀回的原廠 recovery 映像與相同版號的備份 SHA-256 一致 |
| 網路與回復 | 原廠 Android 下已驗證 Rust 更新器經平板自己的 Wi-Fi 直接以 HTTPS 取得套件，並用普通檔案完成更新與回復。Alpine 已載入 Qualcomm 無線驅動，可掃描基地台。獨立救援的實體按鍵入口仍待實測 |

平板採用與原廠 `boot.img`、`recovery.img` 相符的核心與裝置樹，搭配官方 Alpine ARM64 minirootfs。原廠映像使用實機取得的 recovery ID 與同版韌體交叉核對。AgenticOS 的 `AgenticOS-ARM64.img` 是 QEMU virt 的 UEFI 磁碟格式，平板更新器會拒絕此格式。[Alpine 官方 ARM64 發行檔](https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/aarch64/) · [Lenovo TB-X705F 核心原始碼](https://support.lenovo.com/bg/en/downloads/ds506312-open-source-code-tab-p10-smart-tab-10-tablet-tb-x705f)

## 平板上的 Agent 桌面

初次使用時可選擇附近的 Wi-Fi。點選基地台或輸入名稱，再於密碼鍵盤按「連線」。視窗會顯示驗證、取得 IP 或錯誤原因。日後可由狀態列的 Wi-Fi 圖示重新開啟設定。板上 Rust 服務可從權限為 0600 的 `/etc/agenticos/provider.json` 載入 HTTPS 端點、模型與金鑰。安裝包不含裝置憑證。

GCC、G++、rustc 與 Cargo 位於開發資料卷。第一版使用 sysroot 目錄，新的工具鏈安裝器透過 toolchains/current 選取版本。系統 shell 可用 `agenticos-dev g++ --version` 或 `agenticos-dev cargo --version` 查詢版本。Agent 透過 `build_native_app` 建置 C、C++ 或 Rust App，使用者可在「應用程式」安裝、執行與卸載。桌面服務、WebKit 客體與編譯器皆可從 eMMC 啟動。

桌面套件可使用開發資料卷上的 `system/desktop` 目錄。完成已有檔案的複製與核對後，開機時由 `/sbin/tablet-data` 把這個目錄掛載到 `/opt/agenticos`，APK 沿用原有安裝路徑。救援環境中的系統分割區可使用原有程式。開發平板已透過這項配置完成 OTA，重開後確認桌面啟用 Adreno Vulkan，正式 OTA 索引回報沒有待安裝元件。

### 原生 WebView 核心組態

平板現在以 Lenovo 的 3.18.120 核心開機。從實機 `/proc/config.gz` 解壓得到板級原始組態後，可在 Linux 建置主機產生候選組態。指令用所選 Linux 原始碼的 Kconfig 檢查 WebKit 沙箱所需的命名空間與 seccomp，核對模組版本及簽章設定，並列出候選來源停用或缺少的原設定。

```sh
scripts/prepare-tablet-webview-kernel.sh /path/to/linux p10-current.config p10-native-webview.config
```

Lenovo 公開的 `S000018_20180913_ROW` 封包已核對 SHA-256，內含 3.18.71 原始碼。已用該份原始碼及社群 3.18.120 參考版本各解析一次實機組態，兩者均可啟用所需的沙箱功能並保留 `MODVERSIONS`、強制模組簽章與 SHA-512 設定。兩份來源均少了實機啟用的 `CONFIG_INPUT_T316` 與 `CONFIG_CAMERA_TAB5_P10`。平板正在使用的 Qualcomm Wi-Fi 模組另帶現行核心的 `vermagic` 和模組簽章。候選核心仍須配對 WLAN 模組與驗證觸控、顯示、eMMC 和 USB 後，才能作為 P10 開機版本。[Lenovo 原始碼下載](https://support.lenovo.com/bs/en/downloads/ds506312-open-source-code-tab-p10-smart-tab-10-tablet-tb-x705f) · [社群 3.18.120 參考版本](https://github.com/greipfrut/android_kernel_lenovo_X705F/tree/d159af961ea4863fa971edbd0f00ea4117b9c0ea)

上游 SDM450 可參考 TB-X605F 的裝置樹。P10 實機裝置樹的觸控同樣使用 I²C `0x38`、GPIO 65 中斷和 GPIO 64 重設。TB-X605F 的上游板檔採 `boe,tv101wum-ll2`，P10 的原廠開機參數選用 `boe_ft8201_1080p_video` 面板序列。移植顯示時須核對面板初始化、時序與供電。[Linux 上游 TB-X605F 裝置樹](https://linux.googlesource.com/linux/kernel/git/torvalds/linux/+/refs/heads/master/arch/arm64/boot/dts/qcom/sdm450-lenovo-tbx605f.dts)

已核對 Linux `6.18.66` 與 `7.3.7` 的 Qualcomm 裝置樹建置清單。兩版都有 MSM8953 系列板型，P10 的 TB-X705F 板檔仍需移植。平板核心更新以面板、觸控、WLAN、eMMC 與 USB 救援通過實機驗證為準。[Linux 6.18.66 板檔清單](https://github.com/gregkh/linux/blob/v6.18.66/arch/arm64/boot/dts/qcom/Makefile) · [Linux 7.3.7 板檔清單](https://github.com/gregkh/linux/blob/v7.3.7/arch/arm64/boot/dts/qcom/Makefile)

社群 3.18.120 參考來源已用 Lenovo 封包內的 GCC 4.9 編出 ARM64 `Image.gz`，並核對 ARM64 表頭、內嵌組態和強制模組簽章。另一次建置直接呼叫 GCC，並同時加入 Pronto WLAN 模組。該模組在 `wlan_hdd_assoc.c` 使用目前組態未提供的管理訊框保護欄位，建置未產生可簽署的 WLAN 模組。這份核心映像用於離線比對。

## 用 SSH 更新 P10 桌面與系統套件

在 IntegTerm 選 `Local_P10`，或從已設定主機別名的 Mac 執行 `ssh P10`。使用授權的 `mars` 帳號登入後，執行下列指令。

```sh
agenticos-ota check
agenticos-ota status
```

`check` 只啟動查詢。等 `running=0` 再讀取結果。連線中斷後可以重新登入並查詢。當 `state=current` 時，沒有適用的更新。`installed` 是已安裝版號，`release` 是簽章目錄中的發行版號。若裝有較新的測試版，兩者可能不同。

當 `state=available` 時，先核對 `release`、`packages`、`bytes` 和剩餘空間。確認要安裝後，把下方的 PLAN_ID 換成該次 `plan` 欄位的完整 64 位十六進位識別碼。

```sh
agenticos-ota apply PLAN_ID
agenticos-ota status
```

收到「已啟動安裝」後可重複查詢進度，不要重複送出安裝。等待 `running=0` 和 `state=done`，核對 `installed` 與 `apk info -v | grep '^agenticos-desktop-'`。請先保存工作，桌面程式或核心更新後重開機，再次登入並檢查版本。若出現 `error`，先讀取 `message`，排除問題後重新檢查。更新服務沿用既有 OTA 的簽章、計畫核對、安裝鎖與歷史紀錄。桌面 APK 和下方說明的板級開機映像各有安裝流程及空間需求。

### 管理員設定

已配置的平板不必重做以下步驟。使用相同來源重新建置時，可在專案根目錄執行 `zig cc -target aarch64-linux-musl -static -Os -Wall -Wextra -Werror linux/tablet/tablet-ota.c -o build/agenticos-ota`。先在隔離容器執行 `sh tests/tablet_ota_smoke.sh`。由管理員將核對過雜湊的執行檔安裝至 `/usr/local/bin/agenticos-ota`，擁有者為 root，模式 0755。平板須已有 `/usr/local/sbin/agenticos-package-update` 和已配置的 OTA 信任金鑰。

授權檔 `/etc/agenticos/ota-user` 由 root 持有，模式 0600。只放一行帳號和數字 UID，以空白分隔，UID 以該裝置的 `id -u` 為準。BusyBox init 使用一行 `::respawn:/usr/local/bin/agenticos-ota --serve`。本機 Unix socket 依連線程序的 UID 和授權檔再次檢查身分。同群組的其他帳號無法執行更新。服務只接收上述三種操作，未開啟新的網路連接埠。移除授權檔可撤銷後續請求，停用服務時也要移除對應的 init 項目。

### 儲存配置

P10 使用 `/sbin/tablet-data` 在啟動服務前掛載資料分割區。已經遷移的 `/usr` 和 `/opt/agenticos` 分別來自 `/var/lib/agenticos-dev/system/usr` 及 `/var/lib/agenticos-dev/system/desktop`。兩者沿用 `nosuid,nodev`。不要清除這些目錄。可用 `df -h /usr /opt/agenticos /cache` 核對空間，開機救援映像仍在 `/cache`。

舊安裝若已將桌面搬到資料分割區，管理員可在維護時段先確認救援環境與空間可用，部署新版 `linux/tablet/tablet-data`，再執行 `linux/tablet/tablet-migrate-usr`。腳本取得更新鎖，複製並核對內容與權限，成功掛載後寫入 `.usr-ready`。只釋放已遷移的原始 TrueType 字型副本，保留啟動和救援工具。仍使用舊字型的程序結束後才會歸還空間。重開機後須核對掛載、SSH、GPU 及 OTA 狀態。

## 登入這台已安裝的平板

在 Mac 連接 USB 後執行下列命令，以 `root` 登入。密碼保存在本機的 `dist/TB-X705F-Linux/access/console-password`。平板直接顯示 AgenticOS 觸控桌面，USB 另提供互動式 shell。離開時先執行 `exit`，再按 Control-A、反斜線，確認離開 `screen`。

```sh
screen /dev/cu.usbmodemAgenticOS_P101 115200
```

在平板的 shell 可讀取以下狀態。`tablet-root` 在持久安裝開機時會顯示 `emmc`，`tablet-display` 會列出旋轉角度與畫面寬高。板型的預設角度保存在 [TB-X705F.rotation](boards/TB-X705F.rotation)。

```sh
cat /etc/alpine-release /run/tablet-root /run/tablet-display
/agenticos/update status
```

**清除或格式化 `cache` 會刪除已安裝的 Linux 根檔案系統、使用者檔案與本機 OTA 紀錄。** 下列 USB 救援包能重裝開機映像。使用者檔案需另外備份。本節的板級更新套件只替換 `boot`，已安裝的根檔案系統由 eMMC 獨立保存。

## 從 Mac 還原本機驗證過的 Linux

這台平板的離線救援目錄是 `dist/TB-X705F-Linux/linux-rescue`，內含裝置配對資料、驗章公鑰與第 3 版 Linux 套件。在 Mac 上可以隨時執行第一條指令驗章。需要還原時，先讓平板進入原廠 Fastboot，再執行第二條指令。Linux 主控台可用 `/usr/sbin/tablet-control bootloader` 進入 Fastboot。還原會寫入 `boot` 並重新開機。

```sh
kit=dist/TB-X705F-Linux/linux-rescue
./dist/agenticos-update verify "$kit/release.pub" TB-X705F "$kit/good.aos"
FASTBOOT="$HOME/Library/Android/sdk/platform-tools/fastboot" ./dist/agenticos-update usb-restore "$kit"
```

同版原廠 `boot.img`、`recovery.img` 與校驗檔另存於 `dist/TB-X705F-Linux/factory`。平板版 initramfs 由 [建置腳本](../scripts/build-tablet-linux.sh) 封裝，使用 Zig、bsdtar、jq、支援 `passwd -6` 的 OpenSSL、Rust 更新器及專案字型。腳本核對 Alpine 的官方 SHA-256、實機 recovery ID 與原廠映像元件，才以本機持有者金鑰簽署新的開機映像。

## 建置與裝置配對

以下命令從專案根目錄執行。`adb` 與 `fastboot` 可放在 PATH，也可用 `ADB`、`FASTBOOT` 指定執行檔。主機工具與 recovery 更新器都以 Rust 實作。建置靜態 Linux 執行檔需 Zig、cargo-zigbuild 與對應的 Rust musl target。封裝腳本使用 jq 從板型設定選取 ARM64 或 X64 更新器。

```sh
./build.sh
rustup target add aarch64-unknown-linux-musl
./scripts/build-recovery-updater.sh ARM64
tool=./dist/agenticos-update
board=ota/boards/TB-X705F.json
"$tool" keygen release-keys
```

`release.pk8` 保存在發佈端。平板和 USB 救援目錄只需 `release.pub`。這台開發平板已經透過原廠 Android 的 USB 做過唯讀配對，Linux 裝置指紋保存在 `dist/TB-X705F-storage.id`，可備份到 Mac。首次為另一台同型平板建置時執行下列命令，指定新的輸出檔。它核對板型並讀取 eMMC，檔案只含 SHA-256 指紋。

```sh
"$tool" bind-linux "$board" dist/TB-X705F-storage.id
```

**Fastboot 配對會重開平板。** 在目前仍有已授權 USB ADB 的 Android 上執行一次，保持同一實體埠，工具依序確認板型、Fastboot 身分、解鎖狀態、`boot` 容量，以及返回 Android 後的開機狀態。這一步可先於取得 Linux 映像進行。請保存整個救援目錄供日後離線使用。

```sh
"$tool" usb-pair "$board" release-keys/release.pub p10-usb
```

## 為其他映像準備獨立 Linux recovery

以可在 TB-X705F 開機的 ARM64 Linux 救援根檔案樹為基底。下例使用 systemd、udev 與獨立的 ext4 `cache`。省略網址即可只啟用本機回復。私有 CA 可作為網址後的最後一個參數傳入。

```sh
./scripts/prepare-recovery.sh --linux dist/TB-X705F-storage.id \
  ./p10-linux-root ./p10-linux-recovery TB-X705F release-keys/release.pub \
  https://updates.example.org/p10/stable.aos
```

腳本建立新目錄，加入 `/agenticos/update`、板型、公鑰、裝置指紋、`cache.mount` 及已啟用的 systemd 服務。服務在啟動時先處理中斷的分割區寫入，再讀取發佈網址。沒有網路時仍能做本機回復。Linux 透過 sysfs 的實體 eMMC 指紋和 GPT 分割區辨識本機，不依賴 Android 屬性服務。若已有移植妥當的 Android 相容獨立 recovery，可省略 `--linux` 與指紋，改以帶有根 `init.rc` 的 ramdisk 整合更新器。原廠 recovery 的 `adb sideload` 使用它自己信任的簽章格式。[AOSP 的 recovery 簽章驗證](https://source.android.com/docs/core/ota/sign_builds)

這一步輸出的是根檔案樹。製作可啟動的 `recovery.img` 還需要該板可用的核心、裝置樹、正確的映像表頭與開機參數，封裝成品須放得進 64 MiB。如採用較小的 initramfs，可由板級 `/init` 建立 GPT 標籤連結、掛載 `/cache`，再啟動相同的 `/agenticos/update auto`。若要走純網路救援，該環境須能自行設定 Wi-Fi、取得 IP 並提供 TLS 所需的正確時間。Wi-Fi 韌體與設定需能在主系統損壞時取得。

## 發佈、試用與回復

`linux-good.img` 代表已在這台平板實際開機、可由主 `boot` 獨立啟動的 Linux 救援版本。`p10-next.img` 代表同板型的下一版。兩者均需符合此 Bootloader 的傳統 Android boot **容器格式**，其中可裝 Linux 核心與 initramfs。發佈端用 Ed25519 簽署板型、版本、大小及 SHA-256。簽署前仍須自行核實映像來源、板型與可開機性。範例版本依序為 1、2。

```sh
"$tool" pack release-keys/release.pk8 TB-X705F 1 linux-good.img linux-good.aos
"$tool" verify release-keys/release.pub TB-X705F linux-good.aos
"$tool" usb-baseline p10-usb linux-good.aos
"$tool" pack release-keys/release.pk8 TB-X705F 2 p10-next.img p10-next.aos
```

**USB Fastboot 會寫入實體 `boot` 並重開機。** 平板先進入原廠 Fastboot。更新工具核對配對身分、板型、簽章與容量後，才提交映像。獨立 `recovery` 保留作為另一個入口。主系統和網路均無法使用時，Mac 仍可提交已配對的 Linux 救援版本。Fastboot 回報完成之後，還要觀察平板實際開機。

```sh
"$tool" usb-update p10-usb p10-next.aos
# 需要離線救援時，改用這個命令
"$tool" usb-restore p10-usb
```

在 Linux recovery 的本機終端操作時，以下路徑代表已送到 recovery 的簽章套件。首次安裝完成，或從 Fastboot 在外部替換了 `boot`，均可使用 `adopt` 登記已確認可開機的版本。它核對整個分割區的內容後才更新狀態紀錄。若回復較舊的版本，已使用過的版本上限仍會保留。

```sh
/agenticos/update adopt /mnt/usb/linux-good.aos
/agenticos/update pull https://updates.example.org/p10/stable.aos
/agenticos/update status
```

更新器在驗證完整套件後，先將整個舊 `boot` 備份到實機 `/cache/agenticos-ota` 並讀回核對，再寫入新版、補齊分割區及核對整區雜湊。請保留可容納兩份完整 `boot` 與交易紀錄的空間。寫入中斷時，下次進入獨立救援環境會依持久紀錄回復。完整寫入後屬於試用狀態，裝置可由操作人員重新開機。新版能正常啟動後，再進入 recovery 確認版本。卡在開機畫面時，由實體入口進 recovery 執行回復，也可從 Mac 走 Fastboot。這台尚未實測硬體看門狗自動切換救援。

```sh
/agenticos/update confirm 2
# 需要回到上一個已確認版本時
/agenticos/update rollback
```

本機可用 `apply /mnt/usb/p10-next.aos` 從已掛載的 USB 儲存裝置更新。具備授權 ADB shell 的開發 recovery 也可從 Mac 執行 `adb -d shell -T /agenticos/update apply - < p10-next.aos`。HTTPS 與 USB 串流共用同一套驗章與交易紀錄。原廠 Fastboot 本身無法讀取 recovery 的交易紀錄，Mac 會另外記住該配對目錄已嘗試的版本。兩端共用同一套遞增的發佈編號。

## 重現 Smoke 測試

```sh
cargo test --locked --release -p agenticos-update --all-targets
./scripts/ota-tablet-smoke.sh <Mac區網IPv4> <平板Wi-Fi的IPv4>
```

實機腳本適用於仍執行 Android 且可用 ADB 的裝置。它使用測試專用板型與臨時金鑰，在 `/data/local/tmp` 建立及清除普通檔案。HTTPS 伺服器只接受指定平板 IP，並核對測試結束時回復的完整映像。主機整合測試另涵蓋錯誤的金鑰或板型、損壞套件、版本重放、寫入中斷、備份損壞、模擬 Fastboot 寫入失敗，以及從外部回復 Linux 後再接回網路更新。

另在 QEMU 以 Debian ARM64 核心啟動獨立 initramfs，使用虛擬 eMMC、GPT 的 `boot` 以及 ext4 的 `cache`。正式分割區模式拒絕錯誤的裝置指紋。第一次開機完成簽章更新後，測試模擬寫入中斷，並破壞虛擬 `boot` 的前 4 KiB。第二次冷開機由 `auto` 讀取持久紀錄並回復，整個 1 MiB 虛擬分割區與基準映像逐位元組相同。平板實機的 USB 開機、顯示與根檔案系統驗證列於本文開頭。
