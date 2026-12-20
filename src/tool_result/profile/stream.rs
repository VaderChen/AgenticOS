// 僅用執行識別碼配對通知。每次處理一筆，丟棄參數、輸出和對話原文。
use super::{LIMIT, Profile, Rank, identifier, millis};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::collections::{BTreeMap, btree_map::Entry};

#[derive(PartialEq)]
struct Call {
    server: Option<String>,
    name: String,
    state: &'static str,
    ms: Option<u32>,
}

pub(super) fn is_sse(text: &str) -> bool {
    [":", "data:", "event:", "id:", "retry:"]
        .iter()
        .any(|p| text.trim_start().starts_with(p))
}

pub(super) fn calculate(input: &str, rank: Rank) -> Result<Value> {
    let (source, calls, events, partial) = if is_sse(input) {
        let (calls, events, partial) = local_ai(input)?;
        ("localai_sse", calls, events, partial)
    } else {
        let (calls, events) = codex(input)?;
        let partial = calls.iter().any(|c| c.state == "running");
        ("codex_jsonl", calls, events, partial)
    };
    ensure!(!calls.is_empty(), "串流沒有可辨認的工具呼叫");
    let mut profile = Profile::default();
    for c in &calls {
        let kind = if c.server.is_some() {
            "mcp"
        } else {
            "function"
        };
        profile.record((Some(kind), c.server.as_deref(), &c.name), c.state, c.ms);
    }
    let mut report = profile.ranked(rank, false);
    report["stream"] = json!({"source":source,"events":events});
    report["partial"] = json!(partial);
    Ok(report)
}

fn token(v: &Value) -> Result<String> {
    v.as_str()
        .filter(|s| !s.is_empty() && s.len() <= 256)
        .map(str::to_owned)
        .context("缺少或無效的串流識別碼")
}

fn codex(input: &str) -> Result<(Vec<Call>, usize)> {
    let mut calls = BTreeMap::new();
    let mut events = 0;
    for (i, line) in input.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        let event: Value = serde_json::from_str(line)
            .map_err(|_| anyhow::anyhow!("第 {} 行 JSON 格式錯誤", i + 1))?;
        let method = event["method"]
            .as_str()
            .context("請提供 Codex 通知的逐行 JSON")?;
        events += 1;
        if !matches!(method, "item/started" | "item/completed") {
            continue;
        }
        let params = &event["params"];
        let item = &params["item"];
        if item["type"].as_str().context("缺少項目類型")? != "mcpToolCall" {
            continue;
        }
        let key = (
            token(&params["threadId"])?,
            token(&params["turnId"])?,
            token(&item["id"])?,
        );
        let (state, ms) = if method == "item/started" {
            ensure!(item["status"] == "inProgress", "開始通知狀態無效");
            ("running", None)
        } else {
            (super::mcp_status(item)?, millis(&item["durationMs"])?)
        };
        let call = Call {
            server: Some(identifier(&item["server"])?.into()),
            name: identifier(&item["tool"])?.into(),
            state,
            ms,
        };
        match calls.entry(key) {
            Entry::Vacant(entry) => {
                entry.insert(call);
            }
            Entry::Occupied(mut entry) => {
                let prev = entry.get();
                ensure!(
                    prev.name == call.name && prev.server == call.server,
                    "同一筆呼叫的工具資訊不一致"
                );
                if state != "running" {
                    ensure!(
                        prev.state == "running" || *prev == call,
                        "同一筆呼叫有不同的完成紀錄"
                    );
                    entry.insert(call);
                }
            }
        }
        ensure!(calls.len() <= LIMIT, "工具紀錄超過 512 筆");
    }
    Ok((calls.into_values().collect(), events))
}

#[derive(Default)]
struct Delta {
    id: Option<String>,
    name: Option<String>,
}
fn merge(slot: &mut Option<String>, value: String) -> Result<()> {
    ensure!(
        slot.as_ref().is_none_or(|s| s == &value),
        "串流呼叫識別碼或名稱不一致"
    );
    *slot = Some(value);
    Ok(())
}
fn index(value: &Value) -> Result<u32> {
    value
        .as_f64()
        .filter(|n| (0.0..=u32::MAX as f64).contains(n) && n.fract() == 0.0)
        .map(|n| n as u32)
        .context("串流索引須為非負 32 位整數")
}

// 一次只分析一份 Chat Completions 回應。不同選項各自從工具索引 0 開始。
fn local_ai(input: &str) -> Result<(Vec<Call>, usize, bool)> {
    let mut calls: BTreeMap<(u32, u32), Delta> = BTreeMap::new();
    let mut finished = BTreeMap::new();
    let mut response = None;
    let mut events = 0;
    let mut done = false;
    let mut packet = String::new();
    let normalized = input.replace("\r\n", "\n").replace('\r', "\n");
    for line in normalized.trim().lines().chain([""]) {
        if let Some(payload) = line.strip_prefix("data:") {
            if !packet.is_empty() {
                packet.push('\n')
            }
            packet.push_str(payload.strip_prefix(' ').unwrap_or(payload));
            continue;
        }
        if !line.is_empty() {
            ensure!(
                [":", "event:", "id:", "retry:"]
                    .iter()
                    .any(|p| line.starts_with(p)),
                "無效的 SSE 欄位"
            );
            continue;
        }
        if packet.is_empty() {
            continue;
        }
        ensure!(!done, "請一次提供一份 SSE 回應");
        if packet.trim() == "[DONE]" {
            done = true;
            packet.clear();
            continue;
        }
        events += 1;
        let row: Value = serde_json::from_str(&packet)
            .map_err(|_| anyhow::anyhow!("第 {events} 筆 SSE 資料格式錯誤"))?;
        packet.clear();
        ensure!(row["error"].is_null(), "串流回傳錯誤");
        if !row["id"].is_null() && row["id"] != "" {
            merge(&mut response, token(&row["id"])?)?;
        }
        for choice in row["choices"].as_array().context("無效的 SSE 選項")? {
            let n = index(&choice["index"])?;
            let delta = &choice["delta"];
            ensure!(
                delta.is_object() || (!choice["finish_reason"].is_null() && delta.is_null()),
                "缺少串流增量"
            );
            if !delta["tool_calls"].is_null() {
                for call in delta["tool_calls"].as_array().context("串流工具須為陣列")? {
                    ensure!(!finished.contains_key(&n), "選項結束後仍有工具資料");
                    let part = calls.entry((n, index(&call["index"])?)).or_default();
                    ensure!(
                        call["type"].is_null() || call["type"] == "function" || call["type"] == "",
                        "僅支援函式要求"
                    );
                    if !call["id"].is_null() && call["id"] != "" {
                        merge(&mut part.id, token(&call["id"])?)?
                    }
                    let f = &call["function"];
                    ensure!(f.is_object() || f.is_null(), "工具函式格式錯誤");
                    if !f["name"].is_null() && f["name"] != "" {
                        merge(&mut part.name, identifier(&f["name"])?.into())?
                    }
                    ensure!(calls.len() <= LIMIT, "工具紀錄超過 512 筆");
                }
            }
            if !choice["finish_reason"].is_null() && choice["finish_reason"] != "" {
                let reason = choice["finish_reason"]
                    .as_str()
                    .context("串流結束狀態無效")?;
                let success = matches!(reason, "tool_calls" | "stop");
                ensure!(
                    finished.insert(n, success).is_none_or(|old| old == success),
                    "結束狀態不一致"
                );
            }
        }
    }
    let mut rows = Vec::with_capacity(calls.len());
    let mut partial = !done;
    for ((choice, _), call) in calls {
        ensure!(
            done || finished.contains_key(&choice),
            "SSE 尚未結束，請補齊資料"
        );
        partial |= finished.get(&choice) == Some(&false);
        rows.push(Call {
            server: None,
            name: call.name.context("串流缺少函式名稱")?,
            state: "requested",
            ms: None,
        });
    }
    Ok((rows, events, partial))
}

#[cfg(test)]
mod tests {
    use super::super::calculate;
    use serde_json::json;

    #[test]
    fn codex_replay_and_interleaved_turns() {
        let event = |thread: &str, turn: u8, state: &str, ms: u32| {
            let method = if state == "inProgress" {
                "item/started"
            } else {
                "item/completed"
            };
            json!({"method":method,"params":{"threadId":thread,"turnId":turn.to_string(),"item":{
              "id":"private-id","type":"mcpToolCall","server":"files","tool":"read","status":state,
              "durationMs":ms,"arguments":{"private":1},"result":{"isError":ms==23}}}})
            .to_string()
        };
        let open = event("private", 1, "inProgress", 93);
        let done = event("private", 1, "completed", 23);
        let other = event("private", 2, "completed", 0);
        let pending = event("second", 1, "inProgress", 100);
        let data = [
            open.clone(),
            other,
            done.clone(),
            open.clone(),
            done.clone(),
            pending,
            r#"{"method":"thread/started"}"#.into(),
        ]
        .join("\n");
        let report = calculate(&data).unwrap();
        assert_eq!(report["stream"], json!({"source":"codex_jsonl","events":7}));
        assert_eq!(
            report["status_counts"],
            json!({"failed":1,"returned":1,"running":1})
        );
        assert_eq!(report["partial"], true);
        assert_eq!(report["timed"], 2);
        assert_eq!(report["p50_ms"], 0);
        assert_eq!(report["p95_ms"], 23);
        assert!(!report.to_string().contains("private"));
        assert_eq!(calculate(&open).unwrap()["timed"], 0);
        for conflict in [
            done.replace("read", "other"),
            event("private", 1, "completed", 45),
            done.replace("private-id", ""),
        ] {
            assert!(calculate(&format!("{done}\n{conflict}")).is_err());
        }
    }

    #[test]
    fn sse_choices_and_incomplete_responses() {
        let prefix = r#": keepalive
event: message
data: {"id":"private","choices":[
data: {"index":0,"delta":{"tool_calls":[{"index":0,"id":"x","function":{"name":"read"}},{"index":1,"function":{"name":"search"}}]}},
data: {"index":1,"delta":{"tool_calls":[{"index":0,"function":{"name":"read"}}]}}]}

data: {"id":"private","choices":[{"index":0,"delta":{"tool_calls":[{"index":1,"function":{"arguments":"private"}},{"index":0,"id":"x","function":{"name":"read"}}]},"finish_reason":"tool_calls"},{"index":1,"delta":{},"finish_reason":"stop"}]}"#;
        let done = format!("{prefix}\n\ndata: [DONE]");
        let report =
            calculate(&json!({"rank_by":"calls","stream":done.replace('\n',"\r\n")}).to_string())
                .unwrap();
        assert_eq!(report["stream"], json!({"source":"localai_sse","events":2}));
        assert_eq!(report["status_counts"], json!({"requested":3}));
        assert_eq!(report["timed"], 0);
        assert_eq!(report["tools"][0]["name"], "read");
        assert_eq!(report["tools"][0]["total"], 2);
        assert_eq!(report["partial"], false);
        assert!(!report.to_string().contains("private"));
        assert_eq!(calculate(prefix).unwrap()["partial"], true);
        assert_eq!(
            calculate(&done.replace("stop", "length")).unwrap()["partial"],
            true
        );
        for invalid in [
            prefix.split("\n\n").next().unwrap().to_string(),
            done.replacen("\"x\"", "\"y\"", 1),
            done.replacen("read", "search", 1),
            done.replacen("private", "other", 1),
            done.replacen("\"index\":0,", "", 1),
            format!("{done}\n\n{done}"),
            "data: {\"error\":\"private\"}".into(),
        ] {
            let err = calculate(&invalid).unwrap_err();
            assert!(!format!("{err:#}").contains("private"))
        }
    }

    #[test]
    fn stream_limits_count_calls_not_packets() {
        let sse = |n: usize| {
            let parts: Vec<_> = (0..n)
                .map(|i| json!({"index":i,"function":{"name":"read"}}))
                .collect();
            format!(
                "data: {}\n\ndata: [DONE]",
                json!({"choices":[{"index":0,"delta":{"tool_calls":parts}}]})
            )
        };
        assert_eq!(calculate(&sse(512)).unwrap()["total"], 512);
        assert!(calculate(&sse(513)).is_err());
        assert!(calculate(&json!({"entries":[],"stream":sse(1)}).to_string()).is_err());
    }
}
