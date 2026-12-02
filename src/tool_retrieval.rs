use super::Tool;
use std::collections::{BTreeMap, BTreeSet};

pub(super) fn core(name: &str) -> bool {
    matches!(
        name,
        "find_tools" | "ls" | "cat" | "write" | "system_info" | "create_plan"
    )
}

fn aliases(name: &str) -> &'static str {
    match name {
        "vmstat" => "虛擬記憶體 交換空間 排程佇列 swap paging performance",
        "iostat" => "磁碟吞吐量 磁碟讀寫 磁碟效能 throughput iops",
        "mpstat" => "每核使用率 各核心負載 每核負載 utilization",
        "get_weather" => "天氣 天候 氣溫 下雨 降雨 預報 天気 날씨 forecast rain temperature",
        "hardware_sensors" => {
            "裝置溫度 硬體溫度 晶片溫度 平板溫度 處理器溫度 cpu時脈 gpu時脈 時脈 thermal thermals clocks"
        }
        "sensors" => {
            "主機板感測器 風扇轉速 主機板電壓 硬體警報 hwmon lm-sensors fan rpm voltage voltages"
        }
        "curl" => "wget http https api 網頁 網址 下載 網站 取得網頁 fetch download",
        "grep" => "搜尋文字 搜尋 比對 過濾 關鍵字 match filter",
        "cut" => "擷取欄位 取出欄位 欄位擷取 分隔文字 分隔欄位 分割欄位 tabular delimiter columns",
        "lsmod" => "核心模組 已載入模組 核心模組清單 核心模組列表 模組使用次數 loaded modules",
        "lsusb" => "USB裝置 USB周邊 USB裝置清單 USB主機周邊 usb peripherals",
        "lspci" => "PCI裝置 PCI裝置清單 PCI驅動 PCIe裝置 PCI控制器 pcie pci",
        "nproc" => "可用處理器數 程序可用核心數 平行工作數 available parallelism",
        "getconf" => {
            "記憶體分頁大小 每秒時脈刻度 檔案描述元上限 參數長度上限 POSIX系統參數 pagesize clk_tck open_max arg_max long_bit"
        }
        "wc" => "統計 行數 字數 位元組 計數 count",
        "head" => "開頭 前幾行 首行 first",
        "tail" => "結尾 最後幾行 末行 last",
        "sort" => "排序",
        "uniq" => "去重 重複",
        "sha256sum" => "雜湊 校驗 校驗碼 雜湊值 checksum sha256 hash",
        "crc32" => "檔案完整性 檔案校驗 循環冗餘檢查 crc32 file integrity",
        "ip" | "netinfo" => "網路 網卡 介面 位址 ip address",
        "network_counters" => {
            "網卡計數 網路計數 網卡錯誤 收發封包 封包丟棄 丟包 累計流量 rx tx drops packets"
        }
        "ip_route" => "預設閘道 預設路由 路由表 路由列表 網路閘道 gateway routes",
        "ip_rule" => "策略路由 規則優先序 路由規則 政策路由 routing policy rules",
        "ip_neigh" => {
            "鄰居快取 鄰居表 鄰居狀態 芳鄰快取 ARP快取 IPv6鄰居 arp ndp neighbors neighbours"
        }
        "ss" => "socket 連線 通訊端",
        "free" => "ram memory 記憶體 可用記憶體",
        "list_block_devices" => "lsblk block devices 分割區 區塊裝置 實體磁碟",
        "filesystem_usage" => "掛載容量 剩餘磁碟空間 檔案系統用量 disk usage capacity",
        "filesystem_inodes" => {
            "inode inodes 索引節點 可用索引節點 索引節點用量 檔案節點 磁碟有空間卻無法建立檔案"
        }
        "system_load" => "平均負載 系統負載 load averages uptime",
        "system_pressure" => {
            "psi stall stalls pressure 資源壓力 核心資源壓力 記憶體壓力 處理器壓力 磁碟壓力 資源等待"
        }
        "power_status" => "電池電量 充電狀態 外部供電 電源 充電器 battery charger AC power supply",
        "df" | "lsblk" => "disk storage 磁碟 容量 空間 儲存",
        "ps" => "程序 行程 進程 process",
        "process_status" => {
            "程序詳情 程序狀態 指定程序 指定行程 指定PID 父程序 執行緒數 執行緒數量 pid ppid threads"
        }
        "top_cpu_processes" => {
            "程序cpu 行程cpu 處理器用量排行 程序占用cpu 程序佔用cpu 程式吃cpu busiest processes top cpu usage"
        }
        "top_memory_processes" => {
            "程序記憶體 記憶體最多 記憶體排行 行程記憶體 memory rss processes"
        }
        "cpuinfo" | "lscpu" => "cpu 處理器 核心數",
        "findmnt" => "掛載 掛載點 根檔案系統 mount mounts filesystem",
        "jq" => "json 格式化 排版 結構化資料",
        "list_hardware" => {
            "硬體 設備 裝置 驅動 韌體 型號 版本 匯流排 hardware devices drivers firmware peripherals chipset pci usb ハードウェア デバイス ドライバ 하드웨어 장치 드라이버"
        }
        "uptime" => "開機時間 運作時間",
        "local_time" => "date time 日期 時間 時鐘",
        "design_app" | "build_native_app" => "設計 開發 編譯 應用程式 build app",
        "install_app" => "安裝",
        "uninstall_app" => "卸載 移除",
        "list_apps" => "應用程式 程式庫",
        "set_language" => "語言 語系 language locale",
        "ls" | "cat" => "檔案 目錄 檔案系統",
        _ => "",
    }
}

pub(super) fn search<'a>(
    tools: &'a BTreeMap<String, Tool>,
    query: &str,
    limit: usize,
) -> Vec<&'a Tool> {
    let q: String = query.chars().take(4096).collect::<String>().to_lowercase();
    let compact: String = q.chars().filter(|c| !c.is_whitespace()).collect();
    let words: BTreeSet<_> = q
        .split(|c: char| !c.is_alphanumeric() || !c.is_ascii())
        .filter(|s| !s.is_empty())
        .collect();
    let names: BTreeSet<_> = q
        .split(|c: char| !(c.is_ascii_alphanumeric() || c == '_'))
        .filter(|s| !s.is_empty())
        .collect();
    let qualified = q.contains('.');
    let keywords: BTreeSet<_> = words
        .iter()
        .copied()
        .filter(|w| {
            w.len() > 2
                && !matches!(
                    *w,
                    "the" | "and" | "for" | "with" | "use" | "this" | "what" | "please" | "from"
                )
        })
        .collect();
    let mut scores = Vec::new();
    for t in tools.values() {
        let mut score = 0;
        let mut longest_alias = 0;
        if q.trim() == t.name || (qualified && q.contains(&format!("{}.{}", t.namespace, t.name))) {
            score += 100;
        }
        if names.contains(t.name.as_str()) {
            score += 50;
        }
        for alias in aliases(&t.name).split_whitespace() {
            if (alias.is_ascii() && words.contains(alias))
                || (!alias.is_ascii() && compact.contains(alias))
            {
                score += 10;
                longest_alias = longest_alias.max(alias.chars().count());
            }
        }
        if !keywords.is_empty() {
            let desc = t.description.to_ascii_lowercase();
            let matched: BTreeSet<_> = desc
                .split(|c: char| !c.is_alphanumeric())
                .filter(|token| keywords.contains(token))
                .collect();
            score += matched.len();
        }
        if score > 0 {
            scores.push((
                std::cmp::Reverse((score, longest_alias)),
                t.name.as_str(),
                t,
            ));
        }
    }
    scores.sort_by_key(|(score, name, _)| (*score, *name));
    scores.into_iter().take(limit).map(|(_, _, t)| t).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn process_queries_resolve_to_the_requested_metric() {
        let catalog = ["lscpu", "ps", "top_cpu_processes", "top_memory_processes"]
            .into_iter()
            .map(|name| (name.to_owned(), Tool::new("cli", name, "", &[])))
            .collect();
        for (query, expected) in [
            ("處理器用量排行", "top_cpu_processes"),
            ("哪個程序占用 CPU？", "top_cpu_processes"),
            ("程序記憶體", "top_memory_processes"),
            ("處理器核心數", "lscpu"),
        ] {
            assert_eq!(search(&catalog, query, 1)[0].name, expected, "{query}");
        }
    }
}
