use super::Tool;
use std::collections::BTreeSet;

pub(super) fn core(namespace: &str, name: &str) -> bool {
    matches!(
        (namespace, name),
        ("system", "ls" | "cat" | "write")
            | ("desktop", "find_tools" | "system_info" | "create_plan" | "ask_user")
    )
}

fn namespace(name: &str) -> Option<&'static str> {
    ["cli", "system", "desktop"]
        .into_iter()
        .find(|ns| name.eq_ignore_ascii_case(ns))
}

pub(super) fn qualified(name: &str) -> Option<(&'static str, &str)> {
    let (ns, name) = name
        .split_once('.')
        .filter(|(ns, _)| namespace(ns).is_some())
        .or_else(|| name.split_once("__"))?;
    if !name.starts_with(|c: char| c.is_ascii_alphabetic())
        || !name
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_.-".contains(&c))
    {
        return None;
    }
    Some((namespace(ns)?, name))
}

pub(super) fn scope(query: &str) -> (Option<&'static str>, &str) {
    let query = query.trim();
    if let Some((prefix, text)) = query.split_once(':')
        && let Some(ns) = namespace(prefix.trim())
    {
        return (Some(ns), text.trim());
    }
    (None, query)
}

fn aliases(name: &str) -> &'static str {
    match name {
        "calculate" => "計算機 計算算式 四則運算 數值計算 算出結果 小數運算 百分比算式 開根號算式 calculator evaluate expression arithmetic 電卓 계산기",
        "unicode_character" => "字元檢視器 unicode codepoint 碼位 字符 特殊符號 文字 尋找 數學符號 根號 分數 character map",
        "plan_status" => "計畫進度 計畫狀態 背景任務進度 長任務進度 計畫等待原因 計画の進捗 계획 진행 상황 plan status background task progress",
        "current_identity" => {
            "執行身分 執行身份 使用者身分 使用者身份 目前使用者 目前帳號 有效使用者 所屬群組 主要群組 補充群組 群組成員 身分識別 id uid gid euid egid groups whoami identity"
        }
        "host_memory" => {
            "主機記憶體 主機RAM Linux記憶體 主機可用記憶體 主機交換空間 實體記憶體 可用RAM buff/cache available RAM host memory free -k"
        }
        "kernel_memory" => {
            "核心記憶體 核心堆疊 核心快取 可回收快取 不可回收快取 分頁表 頁表 髒頁 寫回中 回寫中 記憶體承諾量 已承諾記憶體 kernel breakdown meminfo slab sreclaimable sunreclaim pagetables kernelstack dirty writeback commitlimit committed_as"
        }
        "swap_devices" => {
            "交換裝置 交換檔 交換分割區 交換優先順序 啟用的交換區 active swap devices swapfiles priority"
        }
        "swap_status" => {
            "交換狀態 交換頻率 交換速率 交換壓力 交換讀入速率 交換寫出速率 分頁交換速率 壓縮交換 壓縮交換記憶體 zram zram占用ram 壓縮率 壓縮率與實際用量 交換區用量 swap-status swap in out rate swap usage pswpin pswpout zram compression ratio zram allocated ram"
        }
        "memory_cgroup" => {
            "控制群組記憶體 群組記憶體上限 容器記憶體限額 容器記憶體限制 容器記憶體上限 容器記憶體不足事件 容器記憶體用量 cgroup cgroups memcg container memory limit quota oom oom_kill memory.current memory.max memory.events memory.failcnt memory-cgroup"
        }
        "process_memory_cgroup" => {
            "所在群組的記憶體 所屬群組的記憶體 程序群組記憶體 行程群組記憶體 程序記憶體控制群組 記憶體群組上限 pid記憶體限額 指定程序oom事件 記憶體節流 上層群組記憶體上限 process pid memory cgroup limit specific specified target memory.high throttling memory.peak source_parent_levels"
        }
        "cpu_cgroup" => {
            "控制群組cpu上限 容器cpu額度 容器cpu限額 容器cpu上限 容器cpu節流 cpu配額 cpu額度 cpu限額 cpu節流 cpu限速 cpu頻寬 節流次數 受限週期 cgroup container cpu quota throttled throttling bandwidth nr_throttled throttled_usec cpu.max cpu.stat cpu.cfs_quota_us cpu-cgroup"
        }
        "io_cgroup" => {
            "控制群組磁碟I/O 群組磁碟限速 容器磁碟頻寬 容器磁碟限額 容器磁碟限速 容器磁碟壓力 程序群組磁碟限速 容器IO限速 cgroup block io pressure container disk throttle quota blkio io.max io.stat io.pressure rbps wbps riops wiops io-cgroup"
        }
        "cgroup_pressure" => {
            "控制群組壓力 群組資源等待 程序群組等待壓力 程序的群組壓力 容器資源壓力 容器psi 群組psi 群組壓力取樣 群組壓力容器 cgroup container psi stalls stall cpu.pressure memory.pressure cgroup-pressure コンテナのリソース圧力 컨테이너리소스압력"
        }
        "vmstat" => "虛擬記憶體 交換空間 排程佇列 swap paging performance",
        "memory_reclaim" => {
            "記憶體回收 記憶體頁面回收 頁面回收 背景回收 直接回收 掃描頁面 配置停滯 記憶體配置停頓 回收速率 kswapd reclaim reclamation pgscan_direct pgscan_kswapd pgsteal_direct pgsteal_kswapd allocstall memory-reclaim"
        }
        "iostat" => "磁碟吞吐量 磁碟讀寫 磁碟效能 throughput iops",
        "disk_latency" => {
            "磁碟延遲 磁碟等待時間 讀寫延遲 平均等待 平均佇列 磁碟佇列 佇列深度 磁碟忙碌率 裝置使用率 磁碟忙碌時間 區塊裝置 I/O延遲 iostat-x await r_await w_await latency aqu-sz avgqu-sz queue depth in-flight"
        }
        "storage_health" => {
            "磁碟健康 磁碟壽命 儲存健康 儲存壽命 SSD磨耗 NVMe健康 NVMe磨耗 eMMC磨耗 eMMC壽命 媒體錯誤 剩餘備援區 磁碟老化 nvme smart-log ssd wear endurance pre_eol_info life_time ストレージ寿命 저장장치수명"
        }
        "mpstat" => "每核使用率 各核心負載 每核負載 utilization",
        "get_weather" => "天氣 天候 氣溫 下雨 降雨 預報 天気 날씨 forecast rain temperature",
        "hardware_sensors" => {
            "裝置溫度 硬體溫度 晶片溫度 平板溫度 處理器溫度 cpu時脈 gpu時脈 時脈 thermal thermals clocks"
        }
        "thermal_status" => {
            "熱區門檻 溫度門檻 過熱門檻 散熱門檻 熱管理 冷卻狀態 散熱裝置 冷卻裝置 過熱降頻 溫控策略 熱區綁定 熱節流 溫度通道原始值 溫度感測器故障 風扇實際轉速 風扇目標轉速 風扇警報 thermal-status thermal trip point overheating trip_point thermal governor cooling device cur_state max_state thermal throttling headroom thermal_zone hwmon raw temp input temp fault fan target rpm fan alarm 温度しきい値 冷却状態 ファン回転数 발열 임계값 냉각 상태 팬 속도"
        }
        "sensors" => {
            "主機板感測器 風扇轉速 主機板電壓 硬體警報 hwmon lm-sensors fan rpm voltage voltages"
        }
        "curl" => "wget http https api 網頁 網址 下載 網站 取得網頁 fetch download",
        "resolve_host" => {
            "主機名稱解析 名稱解析 網域解析 網域名稱查詢 解析主機名稱 查詢網域IP DNS解析 DNS查詢 dns hostname resolver getent ahosts dscacheutil"
        }
        "network_ping" => "ping ICMP echo 網路連通性 連線測試 主機回覆 封包延遲 封包遺失 往返時間 reachable round trip latency packet loss 疎通確認 연결 테스트",
        "network_trace" => "路由追蹤 路徑追蹤 封包經過哪些節點 逐跳 網路跳數 traceroute tracert trace route intermediate hops 経路追跡 경로 추적",
        "dns_config" => {
            "dns設定 dns伺服器設定 系統dns設定 dns伺服器清單 解析器設定 搜尋網域 搜尋後綴 resolv.conf nameserver nameservers configuration configured ndots resolv search suffix stub"
        }
        "dns_query" => {
            "指定dns伺服器 指定解析器 dns回覆 dns查詢逾時 dns查詢失敗 dns紀錄 dns記錄 查dns伺服器回應 nxdomain servfail noerror rcode dig aaaa"
        }
        "grep" => "搜尋文字 搜尋 比對 過濾 關鍵字 match filter",
        "file_search" => {
            "工作區檔案搜尋 搜尋工作區檔案內容 搜尋檔案內容 在檔案中搜尋 目錄關鍵字搜尋 查找檔案內容 檔案命中行號 find text in files search files grep files file content agenticfs"
        }
        "host_text_search" => "本機檔案 主機檔案 檔案內容搜尋 文字內容 搜尋文件 行號 host text search local file content grep",
        "host_name_search" => "搜尋檔名 尋找檔名 按檔名找檔案 本機檔案名稱 本機資料夾名稱 本機目錄 快速搜尋 個人資料夾 find local filename search file names find directories quick launch home folder",
        "cut" => "擷取欄位 取出欄位 欄位擷取 分隔文字 分隔欄位 分割欄位 tabular delimiter columns",
        "lsmod" => "核心模組 已載入模組 核心模組清單 核心模組列表 模組使用次數 loaded modules",
        "lsusb" => "USB裝置 USB周邊 USB裝置清單 USB主機周邊 usb peripherals",
        "lspci" => "PCI裝置 PCI裝置清單 PCI驅動 PCIe裝置 PCI控制器 pcie pci",
        "nproc" => "可用處理器數 程序可用核心數 平行工作數 available parallelism",
        "cpu_activity" => {
            "邏輯CPU 邏輯核心負載 邏輯核心使用率 各核心即時負載 每核心忙碌率 CPU活動監視 每核心時脈 各核心時脈 各核心頻率 cpu上線 cpu離線 cpu調頻 調頻策略 p-state cpufreq scaling governor cpu frequency per-core clocks offline logical cpus logical processor utilization cpu周波数 cpuガバナー cpu클럭 주파수 조정"
        }
        "getconf" => {
            "記憶體分頁大小 每秒時脈刻度 檔案描述元上限 參數長度上限 POSIX系統參數 pagesize clk_tck open_max arg_max long_bit"
        }
        "sysctl" => {
            "核心參數 核心設定 Linux核心參數 核心可調參數 記憶體交換傾向 最大pid 程序編號上限 監聽佇列上限 inotify監看上限 sysctl proc/sys swappiness vm.swappiness kernel.pid_max net.core.somaxconn fs.inotify.max_user_watches"
        }
        "service_status" => {
            "服務運作狀態 系統服務清單 系統服務狀態 服務是否啟動 開機服務狀態 rc-status systemctl systemd openrc runlevel service status units"
        }
        "service_logs" => {
            "查服務日誌 系統服務日誌 服務日誌 服務記錄 sshd日誌 服務錯誤日誌 journalctl syslog logread service logs"
        }
        "kernel_log" => {
            "核心日誌 核心訊息 核心警告 核心錯誤 開機核心日誌 驅動日誌 驅動錯誤 韌體載入錯誤 顯示卡驅動日誌 dmesg kernel log firmware loading errors driver logs カーネルログ 커널 로그"
        }
        "wc" => "統計 行數 字數 位元組 計數 count",
        "head" => "開頭 前幾行 首行 first",
        "tail" => "結尾 最後幾行 末行 last",
        "sort" => "排序",
        "uniq" => "去重 重複",
        "sha256sum" => {
            "雜湊 校驗 校驗碼 雜湊值 文字雜湊 文字校驗碼 checksum sha256 sha 256 hash text string"
        }
        "host_file_sha256" => {
            "檔案雜湊 檔案的雜湊 檔案校驗 檔案校驗碼 檔案摘要 檔案指紋 檔案的sha256 檔案的sha-256 檔案sha256 檔案sha-256 二進位檔案 file binary checksum sha256 sha 256 hash digest"
        }
        "host_file_compare" => {
            "比較兩個檔案 檔案比較 比對檔案內容 檔案是否相同 第一個不同位元組 compare files identical binary cmp ファイル比較 파일 비교"
        }
        "host_git_status" => {
            "git status git worktree repository status staged unstaged untracked ahead behind merge conflicts 工作樹狀態 儲存庫狀態 目前分支 追蹤分支 已暫存 未暫存 未追蹤 合併衝突 是否有未提交的修改 作業ツリーステータス 작업 트리 상태"
        }
        "host_text_diff" => {
            "文字檔差異 逐行比對 逐行差異 行數增刪 新增刪除幾行 差異區段 文字差異摘要 diff -u text diff changed lines line comparison テキスト差分 텍스트 차이"
        }
        "host_archive_list" => {
            "列出壓縮檔內容 封存檔清單 預覽壓縮檔裡面有哪些檔案 不解壓縮 tar -tf unzip -l list archive contents inspect ZIP TAR TGZ アーカイブの一覧 압축 파일 목록"
        }
        "host_font_info" => {
            "查字型檔資訊 字型名稱 字型樣式 TTF OTF TTC 字型集合 字形數量 字體資料 font file information font metadata inspect typeface fc-scan フォント情報 글꼴 정보"
        }
        "host_file_tags" => {
            "讀取單一檔案標籤 檔案有哪些色標 資料夾的彩色標籤 read file color tags ファイルのタグを読む 파일 태그 조회"
        }
        "host_tag_search" => {
            "依標籤搜尋 依顏色找檔案 找紅色標籤的檔案 搜尋彩色標籤 find files by color tag タグでファイルを検索 색상 태그 파일 검색"
        }
        "host_rename_undo_status" => {
            "查更名復原狀態 批次更名復原 撤銷重新命名 查詢原檔名是否被占用 undo rename status restore original filenames 名前の変更を取り消せるか 이름 변경 취소 상태"
        }
        "host_directory_compare" => {
            "資料夾差異 比較資料夾 比較目錄 比對兩個資料夾 目錄比較 遞迴比較 compare directories folders recursive diff diff -qr フォルダー比較 폴더 비교"
        }
        "desktop_display" => {
            "螢幕輸出 顯示資訊 桌面解析度 目前解析度 合成器 繪圖後端 Vulkan 硬體加速 軟體合成 旋轉 輸出色深 framebuffer compositor display resolution GPU rendering backend desktop display rotation 画面解像度 디스플레이 해상도"
        }
        "display_color_filter" => {
            "色彩濾鏡 灰階反相 色彩反相 螢幕變成黑白 黑白畫面 灰階模式 display color filter inverted color invert grayscale black and white screen カラーフィルタ グレイスケール 화면 색상 필터 회색조 색 반전"
        }
        "display_magnifier" => {
            "桌面放大鏡 螢幕放大 放大倍率 放大鏡狀態 局部放大 screen magnifier zoom lens magnification 拡大鏡の状態 화면 돋보기 상태"
        }
        "terminal_directory" => {
            "終端機工作資料夾 終端機目前的工作資料夾 目前終端機的工作資料夾 終端機目前工作目錄 終端機目前目錄 終端機工作目錄 終端機目前所在資料夾 終端機分頁位置 Shell目前目錄 terminal directory active tab shell cwd current working folder 端末作業ディレクトリ 터미널작업폴더"
        }
        "notification_mode" => {
            "勿擾狀態 勿擾模式 勿擾到期 通知免打擾 桌面通知 do not disturb notification focus state silence notifications 通知停止 방해 금지"
        }
        "desktop_timers" => {
            "計時器 倒數計時 倒數還有多久 剩餘計時 幾個倒數 倒數時間 timer timers countdown countdowns remaining countdown time タイマー カウントダウン 타이머 카운트다운"
        }
        "desktop_windows" => {
            "視窗清單 開啟的對話框 已開啟的設定視窗 列出所有視窗 視窗置頂 永遠置頂 哪些視窗置頂 視窗最小化 作用中視窗 桌面視窗 open dialog settings windows pinned windows always on top active window minimized window ウィンドウ最前面 常に手前 열린 창 항상 위"
        }
        "terminal_tabs" => "終端機分頁 分頁名稱 終端機標籤 終端機窗格 終端機頁籤 터미널탭 ターミナルのタブ|terminal tabs|terminal panes",
        "screen_idle" => {
            "閒置熄屏 螢幕閒置 螢幕逾時 自動鎖定 關閉螢幕等待時間 idle screen timeout lock screen display power タイムアウト 유휴 화면"
        }
        "app_package_info" => {
            "aosapp app-info 套件檢視 套件資訊 套件版次 套件版本 套件分類 驗證套件 檢查應用程式套件 application package manifest metadata アプリパッケージ 앱패키지"
        }
        "crc32" => "檔案完整性 檔案校驗 循環冗餘檢查 crc32 file integrity",
        "ip" | "netinfo" => "網路 網卡 介面 位址 ip address",
        "ip_link" => {
            "鏈路詳情 網卡鏈路 介面旗標 網卡旗標 網卡mtu 介面mtu 網卡佇列 網卡硬體位址 mtu qdisc txqueuelen"
        }
        "network_link_status" => {
            "網卡速率 網卡協商速率 乙太網路協商速率 網卡雙工 乙太網路雙工 網路雙工 載波切換 網卡載波 網線反覆斷線 實體連線速率 無線頻道 無線頻段 無線雜訊 wi-fi頻道 wi-fi頻段 wi-fi協商速率 wi-fi雜訊 wi-fi噪音 無線鏈路速率 wi-fi射頻 carrier carrier_changes ethtool duplex ethernet link speed link flaps wi-fi channel band wifi radio noise transmit link rate 무선 채널 チャネル"
        }
        "network_counters" => {
            "網卡計數 網路計數 網卡錯誤 收發封包 封包丟棄 丟包 累計流量 rx tx drops packets"
        }
        "network_receive" => {
            "網路接收壓力 網路接收佇列 網路接收積壓 核心網路接收 網路軟中斷 接收預算 核心網路丟包 每核網路接收 softnet softnet_stat softirq net_rx netdev_budget netdev_max_backlog time_squeeze softnet drops receive backlog budget"
        }
        "interrupt_load" => {
            "硬體中斷 次數 中斷風暴 中斷來源 中斷分布 IRQ分布 IRQ親和性 IRQ綁定 軟中斷排行 軟中斷次數 硬中斷 MSI-X irq affinity interrupt counts interrupt storm hardware irq busiest CPU interrupts softirqs IPI apic gic"
        }
        "wireless_blocks" => "無線電封鎖 飛航模式 硬體封鎖 軟體封鎖 無線關閉 藍牙封鎖 rfkill airplane mode wireless soft blocked hard blocked",
        "ip_route" => "預設閘道 預設路由 路由表 路由列表 網路閘道 gateway routes",
        "ip_route_get" => "目的位址路由 目的地路由 出口介面 走哪張網卡 指定IP路由 來源位址 route get route lookup outgoing interface",
        "ip_rule" => "策略路由 規則優先序 路由規則 政策路由 routing policy rules",
        "ip_neigh" => {
            "鄰居快取 鄰居表 鄰居狀態 芳鄰快取 ARP快取 IPv6鄰居 arp ndp neighbors neighbours"
        }
        "ss" => "socket 連線 通訊端",
        "nstat" => "網路協定計數 tcp重傳 tcp重送 tcp重傳次數 tcp重送次數 udp收包錯誤 udp緩衝區錯誤 ip丟棄 icmp錯誤 protocol counters tcp retransmissions retransmitted segments udp receive buffer errors tcpretranssegs udpinerrors udprcvbuferrors ipindiscards",
        "tcp_activity" => {
            "TCP活動 TCP重送速率 TCP重傳速率 TCP重傳取樣 TCP逾時 TCP連線失敗率 監聽佇列溢位 監聽佇列丟棄 TCP再送率 TCPタイムアウト TCP재전송률 TCP시간초과 TCP activity retransmission rate tcp timeouts listen queue overflows listen queue drops ListenOverflows ListenDrops TCPTimeouts"
        }
        "udp_activity" => {
            "udp活動 udp取樣 udp丟包率 udp收包速率 udp接收緩衝區丟包 接收緩衝區丟包率 udp緩衝區溢位 udp目的埠未監聽 dns封包丟棄 quic收包丟棄 udpパケット損失 udp受信バッファ udp패킷손실 udp수신버퍼 udp activity packet loss receive buffer drops socket no port rcvbuferrors sndbuferrors noports udp6"
        }
        "listening_ports" => {
            "監聽埠 監聽連接埠 監聽位址 監聽 本機開放埠 通訊埠 連接埠 哪個程序占用 哪個程序佔用 連接埠被占用 連接埠被佔用 本機服務埠 listening listeners bound ports port owner tcp udp unconn"
        }
        "free" => "ram memory 記憶體 可用記憶體",
        "list_block_devices" => "lsblk block devices 分割區 區塊裝置 實體磁碟",
        "filesystem_usage" => "掛載容量 剩餘磁碟空間 檔案系統用量 disk usage capacity",
        "du" => {
            "資料夾 目錄占用空間 目錄佔用空間 目錄用量 資料夾大小 目錄大小 檔案實際用量 磁碟佔用量 佔了多少 占了多少 用了多少空間 allocated disk space directory size usage"
        }
        "directory_disk_usage" => {
            "磁碟占用排行 磁碟佔用排行 目錄用量排行 子目錄占用 子目錄佔用 最大的資料夾 哪些資料夾最占空間 哪些資料夾最佔空間 磁碟用量來源 rank disk usage largest directories largest subdirectories top disk usage space hogs"
        }
        "mounted_volumes" => {
            "掛載位置 磁碟區 外接磁碟 外接硬碟 網路磁碟 網路磁碟機 已掛載磁碟 mounted volume external disk network drive SMB NFS マウント場所 네트워크드라이브"
        }
        "filesystem_inodes" => {
            "inode inodes 索引節點 可用索引節點 索引節點用量 檔案節點 磁碟有空間卻無法建立檔案"
        }
        "filesystem_capacity_for_path" => {
            "路徑剩餘空間 路徑可用空間 指定路徑容量 路徑索引節點 一般使用者可用空間 保留區塊 可用檔案節點 statvfs unprivileged reserved blocks available inodes for path"
        }
        "system_load" => "平均負載 系統負載 load averages uptime",
        "boot_status" => "開機耗時 開機多久 開機進桌面 開機至桌面 冷啟動速度 桌面啟動時間 桌面首幀 開機動畫時序 運作時間 核心清醒時間 休眠多久 boot time timing first frame bootstatus uptime suspend Vulkan 起動時間 가동 시간|desktop startup|system startup|startup time",
        "clock_status" => {
            "時鐘同步 校時狀態 網路校時 時鐘偏移 時間誤差 時鐘飄移 時鐘漂移 時鐘來源 系統時間不準 clock synchronization clock drift clock offset NTP time sync clocksource adjtimex sta_unsync time_error 時刻同期 시간동기화"
        }
        "system_file_handles" => {
            "核心檔案表 全系統開檔數 系統開檔總數 系統開檔上限 系統檔案控制代碼 檔案句柄 系統檔案表耗盡 已配置檔案物件 systemwide allocated handles table exhaustion enfile fs.file-nr file-nr fs.file-max file-max"
        }
        "system_pressure" => {
            "psi stall stalls pressure runnable blocked scheduler runqueue procs_running procs_blocked 資源壓力 核心資源壓力 記憶體壓力 處理器壓力 磁碟壓力 資源等待 可執行工作 等待io的工作 阻塞工作 排程負載"
        }
        "memory_status" => {
            "記憶體狀態 記憶體用量 可用記憶體 記憶體壓力 交換空間 RAM 用量 檔案快取 共享記憶體 核心快取 system memory usage memory pressure memory PSI memory swap usage file cache available RAM メモリ使用量 메모리 사용량"
        }
        "power_status" => "電池電量 充電狀態 外部供電 電源 充電器 battery charger AC power supply",
        "battery_health" => "電池健康 電池壽命 最大容量 充滿時容量 設計容量 循環次數 battery health wear maximum capacity cycle count",
        "df" | "lsblk" => "disk storage 磁碟 容量 空間 儲存",
        "ps" => "程序 行程 進程 process",
        "pgrep" => {
            "程序名稱 行程名稱 程序名稱查詢 查找程序 尋找程序 搜尋程序 查找行程 尋找行程 名稱找pid process lookup pgrep"
        }
        "process_status" => {
            "程序詳情 程序狀態 指定程序 指定行程 指定PID 父程序 執行緒數 執行緒數量 累積讀寫 累計讀寫 累積io 累計io 讀寫呼叫數 磁碟讀寫總量 累積缺頁 累計缺頁 缺頁次數 缺頁總數 已回收子程序的缺頁 累積分頁錯誤 pid ppid threads rchar wchar syscr syscw read_bytes write_bytes cancelled_write_bytes minflt majflt cminflt cmajflt cumulative lifetime faults"
        }
        "process_open_files" => {
            "程序開啟的檔案 程序開啟的文件 行程開啟的檔案 開啟哪些檔案 開啟的檔案描述元 程序描述元 lsof lsfd descriptors handles"
        }
        "process_locations" => {
            "程序執行檔路徑 行程執行檔路徑 程序工作目錄 行程工作目錄 執行檔位置 工作目錄 目前目錄 調查程序從哪裡啟動 process executable path binary location current working directory proc exe cwd"
        }
        "process_sockets" => {
            "程序通訊端 程序網路連線 行程網路連線 pid通訊端 pid的tcp連線 pid的udp連線 pid的連線 pid目前連到 程序連到哪裡 程序socket 程序連線目的地 通訊端端點 本機端點 遠端端點 通訊端佇列 tcp通訊端 udp通訊端 unix通訊端 通訊端路徑 process sockets per-process tcp udp connections endpoints"
        }
        "process_deleted_files" => {
            "已刪除仍占空間 已刪除仍佔空間 已刪除但仍開啟 刪除後空間沒回來 刪除後未釋放空間 未連結檔案 已刪除檔案 解除連結 deleted unlinked lsof+L1"
        }
        "process_threads" => {
            "執行緒列表 執行緒清單 列出執行緒 各執行緒 每個執行緒 等待位置 等待通道 執行緒狀態 執行緒名稱 threads pid tid lwp wchan"
        }
        "process_namespaces" => {
            "程序命名空間 程序名稱空間 容器命名空間 網路命名空間 掛載命名空間 命名空間編號 lsns namespaces pidns netns mountns"
        }
        "process_identity" => {
            "程序執行身分 程序有效UID 程序有效使用者 程序權限 行程權限 程序沙箱 沙箱狀態 程序補充群組 程序能力遮罩 有效能力 process credentials effective UID GID supplementary groups capability getpcaps capeff nonewprivs seccomp seccomp_filters"
        }
        "process_cgroups" => {
            "程序所屬控制群組 行程所屬控制群組 程序控制群組 程序cgroup 程序資源群組 程序cgroup階層 cgroup membership control group hierarchy proc pid cgroup"
        }
        "pidstat" => {
            "程序切換率 執行緒切換 自願切換 非自願切換 上下文切換 排程切換 每秒切換 每秒缺頁 缺頁率 程序取樣 thread context switches voluntary involuntary per-process io i/o fault faults rate rates"
        }
        "kvm_status" => {
            "KVM 虛擬化能力 硬體虛擬化 硬體輔助虛擬化 虛擬機加速 虛擬化加速 虛擬機權限 KVM權限 軟體模擬 kvm virtualization acceleration hypervisor acceleration tcg virtual machine accelerator /dev/kvm"
        }
        "task_scheduling" => {
            "CPU親和性 親和性 核心限制 綁核 核心綁定 允許的核心 允許在哪些核心 允許的cpu cpu綁定 排程策略 排程政策 即時優先序 排程優先序 磁碟i/o優先序 i/o優先序 磁碟優先序 磁碟優先權 儲存排程類別 cpu affinity allowed cores cpu pinning scheduler scheduling policy realtime priority io i/o ioprio taskset chrt ionice renice"
        }
        "top_io_processes" => {
            "程序磁碟讀寫 行程磁碟讀寫 程序io排行 行程io排行 磁碟讀寫排行 磁碟讀寫最多 磁碟讀寫速率排行 哪個程序正在讀寫磁碟 哪個程序在讀寫磁碟 哪個行程在讀寫磁碟 哪個行程正在讀寫磁碟 哪個程序正在用磁碟 哪個程序最吃磁碟 磁碟吞吐量排行 目前誰在寫磁碟 iotop top-io busiest writers readers disk io i/o"
        }
        "top_cpu_processes" => {
            "程序cpu 行程cpu 處理器用量排行 程序占用cpu 程序佔用cpu 程式吃cpu busiest processes top cpu usage"
        }
        "top_memory_processes" => {
            "程序記憶體 記憶體最多 記憶體排行 行程記憶體 memory rss processes"
        }
        "process_memory" => {
            "程序記憶體分類 行程記憶體分類 記憶體分類 記憶體分攤 私有髒頁 共享髒頁 私有頁 共享頁 匿名記憶體 分攤記憶體 pss smaps rollup dirty breakdown"
        }
        "process_gpu" => {
            "程序GPU 行程GPU 程序顯示卡 程序顯卡 GPU用量 顯示卡使用率 顯卡使用率 顯示記憶體 顯存 每程序GPU 程序顯存 硬體加速 繪圖引擎 Vulkan GPU engine process gpu per-process vram drm fdinfo kgsl hardware acceleration graphics engine"
        }
        "gpu_status" => {
            "整機 GPU 主機 GPU 顯示卡清單 GPU 裝置 顯示卡型號 顯卡使用率 VRAM 顯存用量 GPU 溫度 顯示卡時脈 host GPU adapters system graphics cards device utilization dedicated memory VRAM GTT GPU temperature graphics driver GPU全体 그래픽 카드 목록"
        }
        "process_tree" => {
            "程序樹 行程樹 祖先程序 祖先行程 子孫程序 子孫行程 子程序樹 子行程樹 所有子程序 所有子行程 子程序 子行程 父程序鏈 父行程鏈 子孫 祖先 descendants descendant ancestors ancestor children grandchildren ancestry lineage pstree tree"
        }
        "process_limits" => {
            "程序資源限制 程序資源上限 軟限制 硬限制 檔案描述元上限 開檔上限 堆疊上限 soft hard resource limits prlimit ulimit nofile"
        }
        "cpuinfo" | "lscpu" => "cpu 處理器 核心數",
        "findmnt" => "掛載 掛載點 根檔案系統 mount mounts filesystem",
        "mount_policy" => {
            "唯讀掛載 唯讀檔案系統 檔案系統唯讀 掛載唯讀 掛載傳播 掛載傳遞 共享掛載 私有掛載 綁定掛載 超級區塊 底層唯讀 erofs read-only readonly superblock propagation unbindable rshared rslave rprivate mount-policy"
        }
        "ext4_copy_help" => {
            "離線映像 稀疏副本 映像精簡 複製映像 ext4 稀疏映像 建立稀疏副本 精簡設定碟 sparse image copy compact clone offline ext4 agenticos-ext4-copy"
        }
        "mount_for_path" => {
            "路徑的掛載點 路徑所在掛載點 路徑所在分割區 所在檔案系統 路徑屬於哪個磁碟 檔案所在磁碟 所在掛載點 containing mountpoint path"
        }
        "host_file_stat" => {
            "檔案屬性 檔案權限 檔案大小 檔案擁有者 檔案所有者 檔案修改時間 最後修改時間 檔案中繼資料 符號連結屬性 metadata permissions ownership mtime lstat stat"
        }
        "readlink" => "讀取符號連結 符號連結目標 讀取連結目標 symlink target",
        "realpath" => "解析實際路徑 標準絕對路徑 真實路徑 canonical path",
        "namei" => {
            "路徑逐層權限 路徑每層權限 路徑哪一層不存在 路徑元件 路徑解構 父目錄權限 斷掉的符號連結 path components parent directory permissions broken symlink"
        }
        "getfacl" => {
            "檔案存取控制清單 存取控制清單 檔案acl 預設acl acl遮罩 acl權限 acl facl access control list effective permissions default"
        }
        "lslocks" => {
            "檔案鎖定 檔案鎖 檔案鎖持有者 檔案鎖等待者 鎖住檔案 鎖住檔案的程序 flock locks blockers"
        }
        "jq" => "json 格式化 排版 結構化資料",
        "list_hardware" => {
            "硬體 設備 裝置 驅動 韌體 型號 版本 匯流排 hardware devices drivers firmware peripherals chipset pci usb ハードウェア デバイス ドライバ 하드웨어 장치 드라이버"
        }
        "uptime" => "開機時間 運作時間",
        "vault_entries" => "憑證金庫 金庫項目 金庫清單 授權項目 credential vault list aliases",
        "vault_check" => "憑證金庫 金庫連線 驗證金庫連線 代用憑證 授權連線 credential vault check connection",
        "vault_request" => "憑證金庫 請求憑證 輸入帳密 輸入密碼 輸入金鑰 請使用者輸入 需要登入 open credential vault request password key credentials",
        "local_time" => "date time 日期 時間 時鐘",
        "list_tool_results" => "工具紀錄 歷史工具結果 前次工具結果 先前查詢紀錄 工具執行紀錄 previous tool results history",
        "read_conversation" => "先前對話 舊訊息 歷史對話 較早訊息 找回之前說過的內容 earlier messages previous conversation history",
        "design_app" | "build_native_app" => "設計 開發 編譯 應用程式 build app",
        "install_app" => "安裝",
        "uninstall_app" => "卸載 移除",
        "list_apps" => "應用程式 程式庫",
        "set_language" => "語言 語系 language locale",
        "ls" | "cat" => "檔案 目錄 檔案系統",
        _ => "",
    }
}

fn is_keyword(word: &str) -> bool {
    word.len() > 2
        && !matches!(
            word,
            "the" | "and" | "for" | "with" | "use" | "this" | "what" | "please" | "from"
        )
}

fn description_terms(description: &str) -> Box<str> {
    let normalized = description.to_ascii_lowercase();
    // 查詢描述時只用英文及數字詞。保留各詞一次，使用一段緊密的字串保存。
    let mut terms = normalized
        .split(|c: char| !c.is_alphanumeric())
        .filter(|word| word.is_ascii() && is_keyword(word))
        .collect::<Vec<_>>();
    terms.sort_unstable();
    terms.dedup();
    terms.join(" ").into_boxed_str()
}

fn description_matches(terms: &str, keywords: &BTreeSet<&str>) -> usize {
    let mut terms = terms.split_ascii_whitespace().peekable();
    keywords
        .iter()
        .filter(|&&word| {
            while terms.next_if(|&term| term < word).is_some() {}
            terms.next_if_eq(&word).is_some()
        })
        .count()
}

fn contains_phrase(query: &str, phrase: &str) -> bool {
    query.match_indices(phrase).any(|(start, _)| {
        let bytes = query.as_bytes();
        (start == 0 || !bytes[start - 1].is_ascii_alphanumeric())
            && bytes
                .get(start + phrase.len())
                .is_none_or(|byte| !byte.is_ascii_alphanumeric())
    })
}

pub(super) fn search<'a>(
    tools: impl IntoIterator<Item = &'a Tool>,
    query: &str,
    limit: usize,
    mut available: impl FnMut(&Tool) -> bool,
) -> Vec<&'a Tool> {
    let (scope, query) = scope(query);
    let q: String = query.chars().take(4096).collect::<String>().to_lowercase();
    // 工具識別碼必須以英文字母起首，所有搜尋詞也都含有字母或數字。
    if limit == 0 || !q.chars().any(char::is_alphanumeric) {
        return Vec::new();
    }
    if let Some((ns, name)) = qualified(q.trim()) {
        // 完整識別碼只查該工具。不存在或不可用時由呼叫端提供目錄提示。
        return tools
            .into_iter()
            .filter(|t| scope.is_none_or(|s| s == ns) && t.namespace == ns && t.name == name)
            .filter(|t| available(t))
            .take(1)
            .collect();
    }
    let compact =
        (!q.is_ascii()).then(|| q.chars().filter(|c| !c.is_whitespace()).collect::<String>());
    let words: BTreeSet<_> = q
        .split(|c: char| !c.is_alphanumeric() || !c.is_ascii())
        .filter(|s| !s.is_empty())
        .collect();
    let names: BTreeSet<_> = q
        .split(|c: char| !(c.is_ascii_alphanumeric() || c == '_'))
        .filter(|s| !s.is_empty())
        // 保留 sysctl 名稱與檔名中的標點，讓別名能精確比對完整的識別碼。
        .chain(
            q.split(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.')))
                .map(|s| s.trim_matches('.'))
                .filter(|s| s.contains(['-', '.'])),
        )
        // 同時保留 I/O 等含斜線的術語，以及路徑內本來就可查找的檔名。
        .chain(
            q.split(|c: char| !(c.is_ascii_alphanumeric() || c == '/'))
                .filter(|s| s.contains('/')),
        )
        .collect();
    let qualified: BTreeSet<_> = q
        .split(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, '_' | '.' | '-')))
        .filter_map(|part| self::qualified(part.trim_matches('.')))
        .collect();
    let exact = q.trim();
    let keywords: BTreeSet<_> = words
        .iter()
        .copied()
        .filter(|w| is_keyword(w))
        .collect();
    let mut scores = Vec::new();
    let mut spans = Vec::new();
    let mut matched_ascii = Vec::new();
    for t in tools {
        if scope.is_some_and(|ns| t.namespace != ns) {
            continue;
        }
        let mut score = 0;
        let mut longest_alias = 0;
        let named = qualified.contains(&(t.namespace, t.name.as_str()));
        if exact == t.name || named {
            score += 100;
        }
        if names.contains(t.name.as_str()) {
            score += 50;
        }
        spans.clear();
        matched_ascii.clear();
        // 詞組用「|」區隔，保留完整語意。只計一次最具體的詞組命中。
        let mut entries = aliases(&t.name).split('|');
        for alias in entries.next().unwrap_or_default().split_whitespace() {
            if alias.is_ascii() {
                // 重複列出的英文別名只計一次，避免一般術語蓋過具體用途。
                if (words.contains(alias) || names.contains(alias))
                    && !matched_ascii.contains(&alias)
                {
                    matched_ascii.push(alias);
                    score += 10;
                    longest_alias = longest_alias.max(alias.len());
                }
            } else if let Some(compact) = &compact
                && let Some(start) = compact.find(alias)
            {
                // 完整用途（例如「IP丟棄」）優先於其中單獨出現的工具名稱（ip）。
                if compact == alias {
                    score += 50;
                }
                // 同一次提及的「掛載點」與「掛載」只算一次，保留涵蓋範圍較大的詞。
                let end = start + alias.len();
                if !spans.iter().any(|&(a, b)| a <= start && b >= end) {
                    spans.retain(|&(a, b)| !(start <= a && end >= b));
                    spans.push((start, end));
                    longest_alias = longest_alias.max(alias.chars().count());
                }
            }
        }
        if let Some(phrase) = entries
            .filter(|phrase| contains_phrase(&q, phrase))
            .max_by_key(|phrase| phrase.len())
        {
            score += 10 * phrase.split_ascii_whitespace().count();
            longest_alias = longest_alias.max(phrase.len());
        }
        score += 10 * spans.len();
        let description_matches = if keywords.is_empty() {
            0
        } else {
            let terms = t.description_terms.get_or_init(|| description_terms(&t.description));
            description_matches(terms, &keywords)
        };
        if score > 0 || description_matches > 0 {
            scores.push((
                // 名稱及別名命中相同時，較具體的別名優先，描述中的通用字詞最後比較。
                std::cmp::Reverse((named, score, longest_alias, description_matches)),
                t.name.as_str(),
                t,
            ));
        }
    }
    scores.sort_by_key(|(score, name, tool)| (*score, *name, tool.namespace));
    // 先對用途排序，再查主機是否提供該工具。缺少的工具不占搜尋名額。
    scores
        .into_iter()
        .map(|(_, _, t)| t)
        .filter(|t| available(t))
        .take(limit)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "需在已安裝 agenticos-monitor 的 Linux 環境執行"]
    fn mounted_volumes_tool_dispatches_the_monitor_query() -> anyhow::Result<()> {
        use super::super::cli;
        use std::collections::BTreeMap;

        let found = search(cli::tools(), "網路磁碟機", 1, |_| true);
        assert_eq!(found.first().map(|tool| tool.name()), Some("mounted_volumes"));
        assert!(cli::plan_diagnostic("mounted_volumes"));
        let reply = cli::run("mounted_volumes", &BTreeMap::new(), None)?;
        assert_eq!(reply["exit_code"], 0);
        let rows: Vec<serde_json::Value> = serde_json::from_str(reply["stdout"].as_str().unwrap())?;
        assert!(rows.iter().all(|row| row["id"].is_number() && row["path"].is_string()));
        if let Ok(path) = std::env::var("AGENTICOS_TEST_VOLUME_PATH") {
            assert!(rows.iter().any(|row| row["path"] == path));
        }
        Ok(())
    }

    #[test]
    fn exact_and_scoped_queries_do_not_return_a_different_tool() {
        let catalog = [
            Tool::new("cli", "ip", "Linux addresses", &[]),
            Tool::new("cli", "ip_link", "Linux link information", &["interface"]),
            Tool::new("system", "ip_link", "Guest link information", &[]),
        ];
        for (query, expected) in [
            ("CLI.ip_link", ("cli", "ip_link")),
            ("cli__ip_link", ("cli", "ip_link")),
            ("請用 cli.ip_link 查連線", ("cli", "ip_link")),
            ("system:link", ("system", "ip_link")),
        ] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found[0].id(), expected, "{query}");
        }
        assert!(search(&catalog, "cli.ip_link_missing", 6, |_| true).is_empty());
        assert!(search(&catalog, "cli.ip_link", 6, |tool| tool.name != "ip_link").is_empty());
        assert!(search(&catalog, "system:cli.ip_link", 6, |_| true).is_empty());
    }

    #[test]
    fn distinguishes_socket_summary_from_process_endpoints() {
        let catalog = [
            Tool::new("cli", "ss", "Show socket statistics", &[]),
            Tool::new("cli", "process_sockets", "List TCP or UDP socket endpoints for a PID", &[]),
            Tool::new("cli", "listening_ports", "List TCP listeners and unconnected UDP sockets", &[]),
        ];
        for (query, expected) in [
            ("socket", "ss"),
            ("查這個 PID 的通訊端與遠端端點", "process_sockets"),
            ("show TCP socket endpoints for this process", "process_sockets"),
            ("哪個程序佔用連接埠", "listening_ports"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[test]
    fn punctuation_and_mixed_language_queries_preserve_name_and_alias_matches() {
        let catalog = [
            Tool::new("system", "device.info-v2", "", &[]),
            Tool::new("cli", "host_file_sha256", "", &["path"]),
        ];
        for query in ["", "  ~~ . --", "！？…"] {
            assert!(search(&catalog, query, 6, |_| panic!("無搜尋詞不應探測工具")).is_empty());
        }
        for (query, expected) in [
            ("device.info-v2", "device.info-v2"),
            ("請執行 system.device.info-v2。", "device.info-v2"),
            ("BINARY file", "host_file_sha256"),
            ("檔案的 SHA-256", "host_file_sha256"),
        ] {
            assert_eq!(
                search(&catalog, query, 1, |_| true)[0].name,
                expected,
                "{query}"
            );
        }
    }

    #[test]
    fn file_comparison_queries_select_the_comparator() {
        let catalog = [
            Tool::new("cli", "host_file_sha256", "", &["path"]),
            Tool::new("cli", "host_text_search", "", &["path", "query"]),
            Tool::new("cli", "host_file_compare", "", &["left", "right"]),
            Tool::new("cli", "host_text_diff", "", &["left", "right"]),
        ];
        for query in ["比較兩個檔案", "compare two binary files", "cmp"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_file_compare");
        }
        for query in ["文字差異摘要", "逐行差異", "diff -u"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_text_diff");
        }
    }
    #[test]
    fn git_worktree_queries_find_the_repository_status() {
        let catalog = [
            Tool::new("cli", "host_git_status", "", &["path"]),
            Tool::new("cli", "host_text_diff", "", &["left", "right"]),
            Tool::new("cli", "host_directory_compare", "", &["left", "right"]),
        ];
        for query in ["Git 工作樹狀態", "查目前分支和未暫存的檔案", "git status", "합병 작업 트리 상태"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_git_status");
        }
    }

    #[test]
    fn filename_queries_discover_the_name_search() {
        let catalog = [
            Tool::new("cli", "host_text_search", "", &["path", "query"]),
            Tool::new("system", "file_search", "", &["path", "query"]),
            Tool::new("cli", "host_name_search", "", &["path", "query"]),
        ];
        for query in ["搜尋檔名", "find local filename", "cli.host_name_search"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "host_name_search");
        }
    }

    #[test]
    fn host_gpu_queries_prefer_adapters_over_process_counters() {
        let catalog = [
            Tool::new("cli", "process_gpu", "Inspect GPU counters for a PID", &["pid"]),
            Tool::new("cli", "gpu_status", "Read graphics adapter utilization for the host", &["cursor"]),
        ];
        for (query, expected) in [
            ("整機 GPU 裝置與顯存用量", "gpu_status"),
            ("list host GPU adapters", "gpu_status"),
            ("PID 123 的程序 GPU", "process_gpu"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[test]
    fn logical_cpu_activity_queries_find_the_shared_sampler() {
        let catalog = [
            Tool::new("cli", "mpstat", "Sample per-core CPU utilization", &[]),
            Tool::new("cli", "cpu_activity", "Read per-core utilization and CPUFreq policies", &["cursor","mode"]),
        ];
        for query in ["各個邏輯核心使用率與調頻策略", "logical processor utilization and scaling governor"] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "cpu_activity", "{query}");
        }
    }

    #[test]
    fn connectivity_queries_discover_the_ping_tool() {
        let catalog: Vec<_> = super::super::cli::tools().cloned()
            .chain((!cfg!(target_os = "linux")).then(|| Tool::new("cli","network_ping","",&["hostname"])))
            .collect();
        for query in ["Ping 封包延遲", "ICMP echo round trip latency", "cli.network_ping"] {
            assert_eq!(
                search(&catalog, query, 1, |_| true).first().map(|tool| tool.name.as_str()),
                Some("network_ping"),
                "{query}"
            );
        }
    }

    #[test]
    fn wifi_radio_queries_find_link_status() {
        let catalog: Vec<_> = super::super::cli::tools().cloned()
            .chain((!cfg!(target_os = "linux")).then(|| {
                Tool::new("cli", "network_link_status", "", &["interface", "cursor"])
            }))
            .collect();
        for query in ["查 Wi-Fi 頻段和無線頻道", "Wi-Fi 協商速率和雜訊", "wifi channel bandwidth and radio noise"] {
            assert_eq!(
                search(&catalog, query, 1, |_| true).first().map(|tool| tool.name.as_str()),
                Some("network_link_status"),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn file_tag_queries_discover_the_read_only_tools() {
        let catalog: Vec<_> = super::super::cli::tools().cloned().collect();
        for (query, expected) in [
            ("讀取單一檔案標籤", "host_file_tags"),
            ("找紅色標籤的檔案", "host_tag_search"),
            ("find files by color tag", "host_tag_search"),
            ("タグでファイルを検索", "host_tag_search"),
            ("파일 태그 조회", "host_file_tags"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected, "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn undo_rename_queries_discover_the_read_only_status_tool() {
        let mut available = super::super::cli::Availability::default();
        for query in ["查更名復原狀態", "undo rename status", "名前の変更を取り消せるか", "이름 변경 취소 상태"] {
            let found = search(super::super::cli::tools(), query, 1, |tool| available.includes(tool));
            assert_eq!(found.first().map(|tool| tool.name()), Some("host_rename_undo_status"), "{query}");
        }
    }

    #[test]
    fn skips_unavailable_matches_before_applying_the_limit() {
        let catalog = ["pgrep", "process_status", "unused"]
            .map(|name| Tool::new("cli", name, "pgrep", &[]));
        let mut checked = Vec::new();
        let found = search(&catalog, "pgrep", 1, |tool| {
            checked.push(tool.name.clone());
            tool.name != "pgrep"
        });
        assert_eq!(found[0].name, "process_status");
        assert_eq!(checked, ["pgrep", "process_status"]);
    }

    #[test]
    fn process_queries_resolve_to_the_requested_metric() {
        let catalog = ["lscpu", "ps", "top_cpu_processes", "top_memory_processes"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("處理器用量排行", "top_cpu_processes"),
            ("哪個程序占用 CPU？", "top_cpu_processes"),
            ("程序記憶體", "top_memory_processes"),
            ("處理器核心數", "lscpu"),
        ] {
            assert_eq!(
                search(&catalog, query, 1, |_| true)[0].name,
                expected,
                "{query}"
            );
        }
    }

    #[test]
    fn repeated_aliases_do_not_outweigh_specific_receive_diagnostics() {
        let catalog = ["task_scheduling", "network_receive", "interrupt_load"]
            .map(|name| Tool::new("cli", name, "", &[]));
        let query = "查各 CPU 的網路接收壓力和軟中斷";
        assert_eq!(search(&catalog, query, 1, |_| true)[0].name, "network_receive");
        assert_eq!(
            search(&catalog, "CPU affinity policy", 1, |_| true)[0].name,
            "task_scheduling"
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_tcp_activity_from_cumulative_protocol_counters() {
        for (query, expected) in [
            ("查詢 TCP 重傳次數", "nstat"),
            ("UDP receive buffer errors", "nstat"),
            ("取樣 TCP 重送速率與監聽佇列溢位", "tcp_activity"),
            ("sample TCP activity and listen queue overflows", "tcp_activity"),
            ("取樣 UDP 接收緩衝區丟包率", "udp_activity"),
            ("sample UDP activity and receive buffer drops", "udp_activity"),
        ] {
            let results = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(results.first().map(|tool| tool.name()), Some(expected), "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_dns_configuration_dns_replies_and_system_resolution() {
        for (query, expected) in [
            ("查系統 DNS 伺服器設定與搜尋網域", "dns_config"),
            ("查指定 DNS 伺服器回應 NXDOMAIN", "dns_query"),
            (
                "DNS status NXDOMAIN or SERVFAIL from a specific nameserver",
                "dns_query",
            ),
            (
                "resolve a hostname with the system DNS resolver",
                "resolve_host",
            ),
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(
                found.first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_process_memory_cgroup_from_container_and_pid_limits() {
        for (query, expected) in [
            ("這個容器記憶體限額是多少", "memory_cgroup"),
            ("查 PID 42 所屬群組的記憶體峰值", "process_memory_cgroup"),
            ("cgroup memory limit for a specific PID", "process_memory_cgroup"),
            ("cgroup membership for this PID", "process_cgroups"),
            ("查指定 PID 的開檔上限", "process_limits"),
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(
                found.first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_kernel_and_service_logs_in_the_full_catalog() {
        // 測試容器可能未執行日誌服務，補入服務工具才能核對兩種查詢的排序。
        static SERVICE: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
            Tool::new("cli", "service_logs", "Read recent log lines from a service.", &[])
        });
        for (query, expected) in [
            ("dmesg", "kernel_log"),
            ("查顯示卡驅動的核心日誌", "kernel_log"),
            ("查韌體載入錯誤和核心警告", "kernel_log"),
            ("kernel logs for firmware loading errors", "kernel_log"),
            ("查 sshd 的服務日誌", "service_logs"),
        ] {
            let catalog = super::super::cli::tools()
                .filter(|tool| tool.name() != SERVICE.name())
                .chain(std::iter::once(&*SERVICE));
            let results = search(catalog, query, 1, |_| true);
            assert_eq!(
                results.first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn distinguishes_threads_from_the_process_and_its_thread_count() {
        for (query, expected) in [
            ("list threads and last CPU for a PID", "process_threads"),
            ("列出這個程序的執行緒清單與等待位置", "process_threads"),
            ("查指定 PID 的執行緒數量", "process_status"),
            ("read_bytes and write_bytes", "process_status"),
            ("累積缺頁次數以及已回收子程序的缺頁", "process_status"),
            (
                "total minor and major page faults since startup",
                "process_status",
            ),
            ("how long did desktop startup take", "boot_status"),
            ("這個 PID 的每秒缺頁率", "pidstat"),
            ("sample the page fault rate for this PID", "pidstat"),
            ("disk latency by major:minor device number", "disk_latency"),
            (
                "which process is using the most disk I/O right now",
                "top_io_processes",
            ),
            ("哪個程序正在用磁碟", "top_io_processes"),
            ("/proc/sys/fs/file-max", "system_file_handles"),
            ("per device disk throughput", "iostat"),
            ("sample per-process I/O rates for this PID", "pidstat"),
            ("查指定程序與執行緒的自願切換率", "pidstat"),
            ("查這個執行緒的磁碟 I/O 優先序", "task_scheduling"),
            (
                "show this thread's configured I/O scheduling priority",
                "task_scheduling",
            ),
        ] {
            assert_eq!(
                search(super::super::cli::tools(), query, 1, |_| true)[0].name,
                expected,
                "{query}"
            );
        }
    }

    #[test]
    fn memory_status_queries_find_the_summary_without_displacing_general_pressure() {
        let catalog = ["memory_status", "system_pressure", "swap_status", "kernel_memory"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("查看本機記憶體用量、檔案快取與交換空間", "memory_status"),
            ("memory pressure and available RAM", "memory_status"),
            ("查 CPU、記憶體和磁碟的資源壓力", "system_pressure"),
        ] {
            let matches = search(&catalog, query, 1, |_| true);
            assert_eq!(matches.first().map(|item| item.name()), Some(expected), "{query}");
        }
    }

    #[test]
    fn desktop_focus_queries_find_the_notification_tool() {
        let catalog = [
            Tool::new("cli", "notification_mode", "Read the desktop Do Not Disturb status", &[]),
            Tool::new("cli", "desktop_display", "Read the desktop display status", &[]),
            Tool::new("cli", "screen_idle", "Read the idle display timeout and auto-lock status", &[]),
        ];
        for query in ["查目前的勿擾狀態", "when does do not disturb end", "cli.notification_mode"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("notification_mode"), "{query}");
        }
        for query in ["查閒置熄屏與自動鎖定設定", "what is the screen idle timeout", "cli.screen_idle"] {
            let found = search(&catalog, query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("screen_idle"), "{query}");
        }
    }

    #[test]
    fn timer_queries_find_countdowns_among_similar_clock_tools() {
        let catalog = [
            Tool::new("cli", "desktop_timers", "Read running, paused or finished countdown timers", &[]),
            Tool::new("cli", "system_clock", "Read Linux clock synchronization status", &[]),
            Tool::new("cli", "screen_idle", "Read the idle display timer", &[]),
            Tool::new("cli", "notification_mode", "Read desktop notification mode", &[]),
        ];
        for query in [
            "幫我查倒數還有多久",
            "show remaining countdown time",
            "タイマーの残り時間",
            "카운트다운 남은 시간",
            "cli.desktop_timers",
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name(), "desktop_timers", "{query}");
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn window_inventory_queries_find_desktop_windows() {
        for query in [
            "列出所有視窗，包括開啟的對話框",
            "list open dialog and settings windows",
            "現在有哪些視窗置頂",
            "which window is always on top",
            "ウィンドウ最前面",
            "항상 위 창",
            "cli.desktop_windows",
        ] {
            assert_eq!(
                search(super::super::cli::tools(), query, 1, |_| true).first().map(|tool| tool.name()),
                Some("desktop_windows"),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn terminal_tab_and_directory_queries_find_their_respective_tools() {
        for (query, expected) in [
            ("列出終端機分頁的名稱", "terminal_tabs"),
            ("which terminal panes are open", "terminal_tabs"),
            ("查終端機目前的工作資料夾", "terminal_directory"),
        ] {
            assert_eq!(
                search(super::super::cli::tools(), query, 1, |_| true)
                    .first().map(|tool| tool.name()),
                Some(expected),
                "{query}"
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn color_queries_find_the_display_filter_in_the_complete_catalog() {
        for query in [
            "螢幕變成黑白，查目前的色彩濾鏡",
            "which color filter is active, inverted or grayscale",
            "カラーフィルタ グレイスケール",
            "화면 색상 필터 회색조",
            "cli.display_color_filter",
        ] {
            let found = search(super::super::cli::tools(), query, 1, |_| true);
            assert_eq!(found.first().map(|tool| tool.name()), Some("display_color_filter"), "{query}");
        }
    }

    #[test]
    fn a_specific_alias_precedes_incidental_description_words() {
        let catalog = [
            Tool::new("cli", "pgrep", "Find matching processes", &["pattern"]),
            Tool::new(
                "cli",
                "process_status",
                "Read a PID and its parent PID",
                &["pid"],
            ),
        ];
        assert_eq!(
            search(&catalog, "依程序名稱查找 PID", 1, |_| true)[0].name,
            "pgrep"
        );
        assert_eq!(
            search(&catalog, "查 PID 的父程序", 1, |_| true)[0].name,
            "process_status"
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn magnifier_queries_find_the_desktop_status_tool() {
        let mut availability = super::super::cli::Availability::default();
        for query in [
            "查螢幕放大鏡狀態",
            "screen magnifier zoom lens",
            "拡大鏡の状態",
            "화면 돋보기 상태",
        ] {
            let found = search(super::super::cli::tools(), query, 1, |tool| availability.includes(tool));
            assert_eq!(found.first().map(|tool| tool.name()), Some("display_magnifier"), "{query}");
        }
    }

    #[test]
    fn nested_aliases_do_not_outweigh_a_specific_mount_query() {
        let catalog = ["findmnt", "mount_for_path", "mount_policy"]
            .map(|name| Tool::new("cli", name, "", &[]));
        for (query, expected) in [
            ("列出所有掛載點", "findmnt"),
            ("這個掛載點的掛載傳播設定", "mount_policy"),
            ("mount superblock read-only", "mount_policy"),
            ("查 /var/lib/agenticos-dev 所在掛載點", "mount_for_path"),
        ] {
            assert_eq!(search(&catalog, query, 1, |_| true)[0].name, expected);
        }
    }

    #[test]
    fn refreshed_guest_descriptions_have_their_own_index() -> anyhow::Result<()> {
        let old = super::super::kernel_tools(
            "guest_info\t\tReport bandwidth and bandwidth history\n",
        )?;
        let current = super::super::kernel_tools(
            "guest_info\t\tReport temperature and sensor voltage\n",
        )?;
        assert_eq!(search(&old, "bandwidth", 1, |_| true)[0].name, "guest_info");
        assert!(search(&current, "bandwidth", 1, |_| true).is_empty());
        assert_eq!(
            search(&current, "sensor voltage", 1, |_| true)[0].name,
            "guest_info"
        );
        assert_eq!(
            old[0].description_terms.get().unwrap().as_ref(),
            "bandwidth history report"
        );
        Ok(())
    }
}
