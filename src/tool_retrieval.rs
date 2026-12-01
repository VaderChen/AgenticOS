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
        "get_weather" => "天氣 天候 氣溫 下雨 降雨 預報 天気 날씨 forecast rain temperature",
        "curl" => "wget http https api 網頁 網址 下載 網站 取得網頁 fetch download",
        "grep" => "搜尋文字 搜尋 比對 過濾 關鍵字 match filter",
        "wc" => "統計 行數 字數 位元組 計數 count",
        "head" => "開頭 前幾行 首行 first",
        "tail" => "結尾 最後幾行 末行 last",
        "sort" => "排序",
        "uniq" => "去重 重複",
        "sha256sum" => "雜湊 校驗 校驗碼 雜湊值 checksum sha256 hash",
        "ip" | "netinfo" => "網路 網卡 介面 位址 ip address",
        "ss" => "socket 連線 通訊端",
        "free" => "ram memory 記憶體 可用記憶體",
        "df" | "lsblk" => "disk storage 磁碟 容量 空間 儲存",
        "ps" => "程序 行程 進程 process",
        "cpuinfo" => "cpu 處理器 核心數",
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
    let words: BTreeSet<_> = q
        .split(|c: char| !c.is_alphanumeric() || !c.is_ascii())
        .filter(|s| !s.is_empty())
        .collect();
    let mut scores = Vec::new();
    for t in tools.values() {
        let mut score = 0;
        if q.trim() == t.name || q.contains(&format!("{}.{}", t.namespace, t.name)) {
            score += 100;
        }
        if q.split(|c: char| !(c.is_ascii_alphanumeric() || c == '_'))
            .any(|s| s == t.name)
        {
            score += 50;
        }
        for alias in aliases(&t.name).split_whitespace() {
            if (alias.is_ascii() && words.contains(alias))
                || (!alias.is_ascii() && q.contains(alias))
            {
                score += 10;
            }
        }
        let desc = t.description.to_ascii_lowercase();
        let tokens: BTreeSet<_> = desc.split(|c: char| !c.is_alphanumeric()).collect();
        score += words
            .iter()
            .filter(|w| {
                w.len() > 2
                    && !matches!(
                        **w,
                        "the"
                            | "and"
                            | "for"
                            | "with"
                            | "use"
                            | "this"
                            | "what"
                            | "please"
                            | "from"
                    )
                    && tokens.contains(**w)
            })
            .count();
        if score > 0 {
            scores.push((std::cmp::Reverse(score), t.name.as_str(), t));
        }
    }
    scores.sort_by_key(|(score, name, _)| (*score, *name));
    scores.into_iter().take(limit).map(|(_, _, t)| t).collect()
}
