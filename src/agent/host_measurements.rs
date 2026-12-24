//! 本機模型查詢設備資源時，先透過既有的唯讀工具取得證據。
use super::*;
use crate::models::responses::Round;

// 指定單一 PCI 位址時，不能以第一頁的其他卡代替。多卡比較沿用裝置清單。
fn gpu_probe(query: &str) -> (&'static str, Value) {
    #[cfg(target_os = "linux")]
    {
        let mut ids = query.split(|c: char| !c.is_ascii_hexdigit() && c != ':' && c != '.')
            .filter_map(|word| crate::monitor::gpu_devices::pci_address(word.trim_matches([':', '.'])));
        if let Some(adapter) = ids.next() && ids.all(|id| id == adapter) {
            return ("gpu_adapter_status", json!({"adapter":adapter}));
        }
    }
    #[cfg(not(target_os = "linux"))]
    let _ = query;
    ("gpu_status", json!({"cursor":"0"}))
}

fn requested(query: &str) -> Vec<(&'static str, Value)> {
    let q = query.to_lowercase();
    let has = |words: &[&str]| words.iter().any(|word| q.contains(word));
    if q.len() > 768
        || has(&[
            "不要查",
            "什麼是",
            "是什麼意思",
            "解釋一下",
            "とは何",
            "무엇인가",
            "don’t",
            "不要使用",
            "不執行",
            "do not",
            "don't",
            "without",
            "how to",
            "如何",
            "範例",
            "教學",
            "假設",
            "翻譯",
            "遠端主機",
            "遠端的",
            "遠端電腦",
            "其他裝置",
            "remote computer",
            "remote machine",
            "another device",
            "他の端末",
            "リモート側",
            "원격 컴퓨터",
            "不要讀取",
            "不要呼叫",
            "不要執行",
            "how do i",
            "使い方",
            "사용 방법",
            "remote host",
            "別台",
            "其他電腦",
            "ブラウザ側",
            "다른 컴퓨터",
        ])
    {
        return vec![];
    }
    let inference = has(&[
        "本地 ai", "本地ai", "本機 ai", "本機ai", "本地模型", "本機模型", "推論服務", "推論後端",
        "local ai", "local model", "inference backend", "ローカルai", "ローカルモデル", "로컬 ai", "로컬 모델",
    ]) && has(&[
        "cuda", "vulkan", "rocm", "gpu", "cpu", "後端", "加速", "哪張卡", "backend", "accelerat",
        "バックエンド", "アクセラレータ", "백엔드", "가속",
    ]);
    let free_vram = has(&["顯存", "顯示記憶體", "vram", "video ram", "gpu memory"])
        && has(&["剩", "可用", "還有", "free", "available", "remaining", "空き", "남은"]);
    // 以明確的設備與量測詞搭配，避免把單純提到應用名稱或一般教學當成即時量測。
    let sharing = has(&["yourdesk", "your desk"]) && has(&[
        "共享狀態", "共享中", "有開共享", "有開啟共享", "連線狀態", "有連上", "幀率", "fps",
        "編碼器", "串流格式", "硬體編碼", "硬編", "encoder", "hardware encoding", "エンコーダー", "인코더",
        "解碼器", "硬體解碼", "硬解", "decoder", "hardware decoding", "デコーダー", "디코더",
        "sharing status", "is sharing", "sharing enabled", "connection status", "is yourdesk sharing",
        "共有状態", "共有中", "接続状態", "공유 상태", "공유 중", "연결 상태",
    ]);
    let cache = has(&["暫存快取", "記憶體磁碟", "ram disk", "ramdisk", "ラムディスク", "램디스크"]);
    let disks = ["記憶體磁碟", "ram disk", "ramdisk", "ラムディスク", "램디스크"]
        .iter().fold(q.clone(), |text, name| text.replace(name, ""));
    let storage = [
        "磁碟", "硬碟", "儲存空間", "檔案系統", "disk", "drive space", "storage space",
        "ディスク", "ストレージ", "디스크", "저장 공간",
    ].iter().any(|name| disks.contains(name)) && has(&[
        "可用", "剩", "還有", "使用率", "用了多少", "用量", "available", "free", "remaining",
        "disk usage", "空き", "남은", "사용량",
    ]);
    let battery = has(&["電池", "battery", "バッテリー", "배터리"]);
    let health = battery && has(&[
        "健康", "循環", "設計容量", "續航", "還能用多久", "health", "cycle count", "design capacity",
        "time remaining", "劣化", "サイクル", "残り時間", "수명", "사이클", "남은 시간",
    ]);
    let power = has(&[
        "電量", "正在充電", "外部供電", "battery level", "battery percentage", "on ac power",
        "バッテリー残量", "充電中", "배터리 잔량", "충전 중",
    ]) || (battery && has(&["剩多少", "充電狀態", "charging", "charge level"]));
    let rates = has(&[
        "網路流量", "網路傳輸速率", "網路吞吐量", "上傳速度", "下載速度", "network throughput",
        "network traffic", "upload speed", "download speed", "ネットワーク転送速度", "通信速度",
        "네트워크 처리량", "업로드 속도", "다운로드 속도",
    ]);
    let resource_question = (cache || sharing || storage || health || power || rates)
        && (has(&["查詢", "查看", "檢查", "多少", "顯示", "show me", "check ", "how much",
                  "my ", "this device", "教えて", "確認", "알려", "확인"])
            || (has(&["?", "？"]) && !q.trim_start().starts_with("what is ")));
    if !inference && !free_vram && !resource_question && !has(&[
        "目前",
        "現在",
        "當前",
        "本機",
        "這台",
        "這臺",
        "此設備",
        "這部",
        "系統的",
        "この",
        "いま",
        "현재",
        "이 컴퓨터",
        "이 장치",
        "지금",
        "current",
        "this machine",
        "this host",
        "this computer",
        "this system",
        "my pc",
        "my gpu",
        "right now",
        "how many",
        "幾張",
        "各為",
        "使用率",
        "使用状況",
        "cpu usage",
        "cpu utilization",
        "점유율",
        "사용률",
        "使用量",
    ]) {
        return vec![];
    }
    let mut probes = vec![];
    if inference {
        probes.push(("local_ai_status", json!({})));
    }
    let web_chat = has(&["網頁對話", "對話網頁", "web chat", "ウェブチャット", "웹 대화"]);
    if has(&[
        "gpu",
        "顯示卡",
        "顯卡",
        "顯示記憶體",
        "顯存",
        "vram",
        "video ram",
        "graphics card",
        "graphics adapter",
        "video memory",
        "グラフィック",
        "ビデオメモリ",
        "그래픽",
        "비디오 메모리",
    ]) {
        probes.push(gpu_probe(&q));
    }
    // VRAM 與 VIDEO RAM 不是主記憶體。混合問題仍要保留獨立的 RAM 讀值。
    let ram = q.replace("video ram", " ").replace("gpu ram", " ")
        .split(|c: char| !c.is_ascii_alphabetic()).any(|w| w == "ram");
    if ram || cache || has(&[
        "大頁面", "巨大頁面", "huge pages", "hugepages", "hugetlb",
        "巨大ページ", "ヒュージページ", "대용량 페이지", "휴지 페이지",
        "活動頁面",
        "匿名頁面",
        "active pages",
        "anonymous pages",
        "file-backed pages",
        "アクティブページ",
        "활성 페이지",
        "主記憶體",
        "系統記憶體",
        "實體記憶體",
        "system memory",
        "system ram",
        "メインメモリ",
        "시스템 메모리",
    ]) || (!probes.iter().any(|(name, _)| matches!(*name, "gpu_status" | "gpu_adapter_status"))
        && has(&["記憶體", "memory", "メモリ", "메모리"]))
    {
        probes.push(("memory_status", json!({})));
    }
    if has(&["cpu", "處理器", "プロセッサ", "프로세서"])
        && has(&[
            "使用率",
            "負載",
            "負荷",
            "부하",
            "usage",
            "utilization",
            "load",
            "使用状況",
            "사용률",
            "점유율",
        ])
    {
        probes.push(("cpu_activity", json!({"cursor":"0","mode":"sample"})));
        if has(&["負載", "load", "壓力", "pressure", "psi", "負荷", "부하"]) {
            probes.push(("system_pressure", json!({})));
        }
    }
    if sharing {
        probes.push(("desktop_yourdesk_status", json!({})));
    }
    if storage {
        probes.push(("filesystem_usage", json!({})));
    }
    if health {
        probes.push(("battery_health", json!({})));
    }
    if power {
        probes.push(("power_status", json!({})));
    }
    if rates {
        probes.push(("network_rates", json!({})));
    }
    if web_chat && has(&[
        "狀態", "網址", "開啟", "啟用", "執行中", "開關", "http", "status", "url",
        "running", "enabled", "状態", "アドレス", "상태", "주소",
    ]) {
        probes.push(("chat_web_status", json!({})));
    }
    probes
}

// 自動量測與模型發出的工具呼叫遵守同一個每輪上限，保留原順序與呼叫 ID。
pub(super) fn next_batch(pending: &mut Option<Round>) -> Option<Round> {
    let mut batch = pending.take()?;
    if batch.items.len() > MAX_CALLS_PER_ROUND {
        *pending = Some(Round {
            text: String::new(),
            items: batch.items.split_off(MAX_CALLS_PER_ROUND),
        });
    }
    Some(batch)
}

impl Agent<'_> {
    pub(super) fn measurement_round(&mut self, history: &[Value]) -> Option<Round> {
        let question = history.iter().rev().find(|v| v["role"] == "user")?["content"].as_str()?;
        let mut available = cli::Availability::default();
        let mut items = Vec::new();
        for (name, args) in requested(question) {
            let namespace = if name == "local_ai_status" { "desktop" } else { "cli" };
            let Some(tool) = self
                .tool(namespace, name)
                .filter(|tool| available.includes(tool))
            else {
                continue;
            };
            self.revealed.insert(tool.id());
            items.push(json!({"type":"function_call","namespace":namespace,"name":name,
                "call_id":format!("measure_{}",uuid::Uuid::new_v4().simple()),"arguments":args.to_string()}));
        }
        (!items.is_empty()).then(|| Round {
            text: String::new(),
            items,
        })
    }
}

#[cfg(target_os = "linux")]
#[test]
fn station_gpu_probe_targets_an_explicit_pci_adapter() {
    let device = ("gpu_adapter_status", json!({"adapter":"0000:ab:00.0"}));
    assert_eq!(requested("目前 GPU 0000:AB:00.0 的顯示記憶體"), [device.clone()]);
    assert_eq!(requested("Free VRAM on 00000000:AB:00.0?"), [device]);
    assert_eq!(requested("目前 GPU 0000:01:00.0 和 0000:02:00.0"),
        [("gpu_status", json!({"cursor":"0"}))]);
    assert!(requested("不要查 GPU 0000:01:00.0 剩餘顯存").is_empty());
}

#[test]
fn station_measurements_select_current_host_only() {
    for q in [
        "目前有幾張顯示卡，VIDEO RAM 各為多少？",
        "How many GPUs on this host?",
        "このPCのグラフィックカード",
        "현재 그래픽 카드",
    ] {
        assert_eq!(requested(q), [("gpu_status", json!({"cursor":"0"}))]);
    }
    for q in [
        "請告訴我目前的 CPU 使用率",
        "CPU usage",
        "このCPUの使用率",
        "현재 CPU 점유율",
    ] {
        assert_eq!(
            requested(q),
            [("cpu_activity", json!({"cursor":"0","mode":"sample"}))]
        );
    }
    for query in ["暫存快取還剩多少", "current RAM disk usage", "目前記憶體磁碟用量", "本機匿名大頁面用量", "current HugeTLB pool", "この巨大ページの使用量", "현재 대용량 페이지 사용량"] {
        assert_eq!(requested(query), [("memory_status", json!({}))]);
    }
    assert_eq!(requested("目前非活動頁面用量"), [("memory_status", json!({}))]);
    assert_eq!(requested("目前 CPU 負載")[1].0, "system_pressure");
    assert!(requested("如何查 CPU 使用率？").is_empty());
    assert_eq!(requested("目前系統記憶體與 GPU 狀態").len(), 2);
    assert!(requested("如何查詢目前 GPU 使用率？").is_empty());
    assert_eq!(requested("目前網頁對話 HTTP 和 HTTPS 的狀態"), [("chat_web_status", json!({}))]);
    assert!(requested("目前對外 API 狀態").is_empty());
    assert!(requested("目前天氣").is_empty());
    for q in ["本地 AI 是使用 CUDA 還是 Vulkan", "local model inference backend",
              "ローカルモデルのバックエンド", "로컬 모델 백엔드"] {
        assert_eq!(requested(q), [("local_ai_status", json!({}))]);
    }
    for q in ["顯存還剩多少", "free VRAM", "空き VRAM", "남은 VRAM"] {
        assert_eq!(requested(q), [("gpu_status", json!({"cursor":"0"}))]);
    }
    assert_eq!(requested("目前 RAM 與 VRAM 還有多少？"), [
        ("gpu_status", json!({"cursor":"0"})), ("memory_status", json!({}))
    ]);
    assert_eq!(requested("本地模型使用 GPU 還是 CPU？")[0].0, "local_ai_status");
    assert!(requested("如何設定本地 AI 的 CUDA 後端？").is_empty());
    assert!(requested("不要查本地模型的 GPU").is_empty());
    assert!(requested("不要查這台 GPU").is_empty());
}

#[test]
fn station_resource_queries_route_read_only_tools() {
    for (q, name) in [
        ("這台 YourDesk 有開共享嗎？", "desktop_yourdesk_status"),
        ("查詢 YourDesk 串流格式與編碼器", "desktop_yourdesk_status"),
        ("YourDesk 目前用哪個解碼器？", "desktop_yourdesk_status"),
        ("Check my YourDesk decoder", "desktop_yourdesk_status"),
        ("YourDesk のデコーダーを確認", "desktop_yourdesk_status"),
        ("YourDesk 디코더 확인", "desktop_yourdesk_status"),
        ("Is YourDesk sharing?", "desktop_yourdesk_status"),
        ("YourDesk の共有状態を確認", "desktop_yourdesk_status"),
        ("YourDesk 연결 상태 알려줘", "desktop_yourdesk_status"),
        ("目前外接硬碟還剩多少空間", "filesystem_usage"),
        ("How much free disk space?", "filesystem_usage"),
        ("このディスクの空き容量", "filesystem_usage"),
        ("남은 디스크 공간 알려줘", "filesystem_usage"),
        ("這台電池還能用多久", "battery_health"),
        ("Check battery health", "battery_health"),
        ("What is my battery health?", "battery_health"),
        ("バッテリー残量を教えて", "power_status"),
        ("현재 배터리 잔량", "power_status"),
        ("目前網路吞吐量", "network_rates"),
        ("Show me network throughput", "network_rates"),
    ] {
        assert_eq!(requested(q), [(name, json!({}))], "{q}");
    }
    assert_eq!(requested("目前電量和電池健康、磁碟可用空間及網路流量"), [
        ("filesystem_usage", json!({})), ("battery_health", json!({})),
        ("power_status", json!({})), ("network_rates", json!({})),
    ]);
    for q in [
        "如何檢查電池健康？", "目前遠端電腦的硬碟剩多少？", "不要查目前電量",
        "翻譯 YourDesk 連線狀態", "YourDesk 裝置 ID 是多少？", "這台電腦有 YourDesk 嗎？",
        "What is the disk usage of another device?", "how do I check battery health?",
        "什麼是網路吞吐量？", "What is battery health?", "請說明網路吞吐量", "本機網路連線中斷了", "這台目前在播放影片",
    ] {
        assert!(requested(q).is_empty(), "{q}");
    }
}

#[test]
fn combined_measurements_keep_order_across_rounds() {
    let probes = requested("本機模型的 GPU、RAM、CPU 負載、網頁對話 HTTP、磁碟用量、電池健康與電量、網路流量、YourDesk 連線狀態");
    let expected: Vec<_> = probes.into_iter().map(|(name, args)| json!([name, args])).collect();
    assert!(expected.len() > MAX_CALLS_PER_ROUND);
    let mut pending = Some(Round { text: String::new(), items: expected.clone() });
    let mut observed = vec![];
    while let Some(batch) = next_batch(&mut pending) {
        assert!((1..=MAX_CALLS_PER_ROUND).contains(&batch.items.len()));
        observed.extend(batch.items);
    }
    assert_eq!(observed, expected);
}
