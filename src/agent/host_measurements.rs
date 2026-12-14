//! 本機模型查詢設備資源時，先透過既有的唯讀工具取得證據。
use super::*;
use crate::responses::Round;

fn requested(query: &str) -> Vec<(&'static str, Value)> {
    let q = query.to_lowercase();
    let has = |words: &[&str]| words.iter().any(|word| q.contains(word));
    if q.len() > 768
        || has(&[
            "不要查",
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
            "remote host",
            "別台",
            "其他電腦",
            "ブラウザ側",
            "다른 컴퓨터",
        ])
    {
        return vec![];
    }
    if !has(&[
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
        probes.push(("gpu_status", json!({"cursor":"0"})));
    }
    if has(&[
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
    ]) || (probes.is_empty()
        && (has(&["記憶體", "memory", "メモリ", "메모리"])
            || q.split(|c: char| !c.is_ascii_alphabetic())
                .any(|w| w == "ram")))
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
    if web_chat && has(&[
        "狀態", "網址", "開啟", "啟用", "執行中", "開關", "http", "status", "url",
        "running", "enabled", "状態", "アドレス", "상태", "주소",
    ]) {
        probes.push(("chat_web_status", json!({})));
    }
    probes
}

impl Agent<'_> {
    pub(super) fn measurement_round(&mut self, history: &[Value]) -> Option<Round> {
        let question = history.iter().rev().find(|v| v["role"] == "user")?["content"].as_str()?;
        let mut available = cli::Availability::default();
        let mut items = Vec::new();
        for (name, args) in requested(question) {
            let Some(tool) = self
                .tool("cli", name)
                .filter(|tool| available.includes(tool))
            else {
                continue;
            };
            self.revealed.insert(tool.id());
            items.push(json!({"type":"function_call","namespace":"cli","name":name,
                "call_id":format!("measure_{}",uuid::Uuid::new_v4().simple()),"arguments":args.to_string()}));
        }
        (!items.is_empty()).then(|| Round {
            text: String::new(),
            items,
        })
    }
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
    assert_eq!(requested("目前非活動頁面用量"), [("memory_status", json!({}))]);
    assert_eq!(requested("目前 CPU 負載")[1].0, "system_pressure");
    assert!(requested("如何查 CPU 使用率？").is_empty());
    assert_eq!(requested("目前系統記憶體與 GPU 狀態").len(), 2);
    assert!(requested("如何查詢目前 GPU 使用率？").is_empty());
    assert_eq!(requested("目前網頁對話 HTTP 和 HTTPS 的狀態"), [("chat_web_status", json!({}))]);
    assert!(requested("目前對外 API 狀態").is_empty());
    assert!(requested("目前天氣").is_empty());
    assert!(requested("不要查這台 GPU").is_empty());
}
