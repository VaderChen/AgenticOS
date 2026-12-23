//! 只有要求效能分析時才保留每次計時。一般工具摘要不配置樣本陣列。
use super::{Counts, visible_name};
use crate::{store::Observation, tool_outcome::ToolOutcome};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    cmp::Reverse,
    collections::BTreeMap,
    io::{self, Read},
};

mod comparison;
mod stream;

pub(crate) const ID: &str = "development.tool-profile";
pub(crate) const HELP: &str = "分析工具效能。request 為 JSON 字串，接受 --tool-log --json 或 list_tool_results 的 entries、Codex item/completed MCP 事件、LocalAI 非串流工具要求或其陣列。整段串流可用 {\"stream\":\"...\"} 匯入 Codex App Server JSONL 或一份 LocalAI SSE。依呼叫合併，串流要求不代表執行。整份請求最多 64 KiB，每組最多 512 筆。使用 entries 或 stream 時可指定 rank_by 為 duration（預設累計耗時）、failures（失敗次數）、calls（呼叫次數）或 p95（P95 耗時），排列全部工具後取前 12 種，含 P50、P95、計時覆蓋與各狀態筆數。只分析提供的資料。加 baseline 可比較兩組原始紀錄（陣列、entries 物件或 JSON、JSONL、SSE 字串）。依本次減基準的差值降冪排列，每頁 12 種，將 next_offset 傳入 comparison_offset 續頁。只在兩邊都有計時時比較耗時。查目前對話可用 list_tool_results 的 turn:profile。";
const BYTES: usize = 64 * 1024;
const LIMIT: usize = 512;
const RANKS: usize = 12;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, serde::Deserialize, serde::Serialize)]
#[serde(rename_all = "lowercase")]
pub(crate) enum Rank {
    #[default]
    Duration,
    Failures,
    Calls,
    P95,
}

impl Rank {
    pub(crate) fn parse(value: &str) -> Result<Self> {
        serde_json::from_value(json!(value))
            .context("排行方式須為 duration、failures、calls 或 p95")
    }
}

#[derive(Default)]
struct Metrics {
    counts: Counts,
    times: Vec<u32>,
}

impl Metrics {
    // 樣本已排序，或已把所求的百分位放在正確的位置。
    fn percentile(&self, pct: usize) -> Option<u32> {
        (self.times.len() * pct)
            .div_ceil(100)
            .checked_sub(1)
            .map(|i| self.times[i])
    }

    fn report(mut self) -> Value {
        self.times.sort_unstable();
        let mut row = json!(self.counts);
        for (key, pct) in [("p50_ms", 50), ("p95_ms", 95)] {
            row[key] = json!(self.percentile(pct));
        }
        row
    }
}

// 同名的 CLI、桌面工具及不同 MCP 伺服器分開統計。
type Key<'a> = (Option<&'a str>, Option<&'a str>, &'a str);
#[derive(Default)]
pub(crate) struct Profile<'a> {
    all: Counts,
    groups: BTreeMap<Key<'a>, Metrics>,
}

impl<'a> Profile<'a> {
    fn record(&mut self, key: Key<'a>, state: &'static str, ms: Option<u32>) {
        let timed = ms.filter(|_| !matches!(state, "running" | "not_dispatched" | "requested"));
        self.all.add(state, timed);
        let metrics = self.groups.entry(key).or_default();
        metrics.counts.add(state, timed);
        if let Some(ms) = timed {
            metrics.times.push(ms);
        }
    }

    pub(crate) fn add(&mut self, record: &'a Observation, state: &'static str) {
        self.record(
            (record.namespace(), None, visible_name(record)),
            state,
            record.duration_ms,
        );
    }

    pub(crate) fn ranked(self, rank: Rank, snapshot: bool) -> Value {
        let mut groups: Vec<_> = self.groups.into_iter().collect();
        let count = groups.len();
        let mut all = Metrics {
            times: Vec::with_capacity(self.all.timed),
            counts: self.all,
        };
        // 排名只保留前 12 筆。快照另存其他排行需要的工具，每個識別碼僅一份。
        let alternatives = snapshot && count > RANKS;
        for (_, m) in &mut groups {
            all.times.extend_from_slice(&m.times);
            if (alternatives || rank == Rank::P95) && !m.times.is_empty() {
                let i = (m.times.len() * 95).div_ceil(100) - 1;
                m.times.select_nth_unstable(i);
            }
        }
        let mut indices: Vec<_> = (0..count).collect();
        let mut selected = Vec::with_capacity(RANKS.min(count));
        for mode in std::iter::once(rank).chain(
            [Rank::Failures, Rank::Calls, Rank::P95]
                .into_iter()
                .filter(|_| alternatives),
        ) {
            let key = |&i: &usize| {
                let (name, m) = &groups[i];
                let c = &m.counts;
                let primary = match mode {
                    Rank::Duration => c.duration_sum_ms,
                    Rank::Failures => c.status_counts.get("failed").copied().unwrap_or(0) as u64,
                    Rank::Calls => c.total as u64,
                    // 有計時的零毫秒排在缺值之前。
                    Rank::P95 => m.percentile(95).map_or(0, |n| u64::from(n) + 1),
                };
                (
                    Reverse((primary, c.duration_sum_ms, c.timed, c.total)),
                    *name,
                )
            };
            if count > RANKS {
                indices.select_nth_unstable_by_key(RANKS, key);
            }
            let top = &mut indices[..count.min(RANKS)];
            top.sort_unstable_by_key(key);
            for &i in top.iter() {
                if !selected.contains(&i) {
                    selected.push(i);
                }
            }
        }
        let mut tools = Vec::with_capacity(selected.len());
        for i in selected {
            let ((namespace, server, name), metrics) = &mut groups[i];
            let mut row = std::mem::take(metrics).report();
            row["namespace"] = json!(namespace);
            row["server"] = json!(server);
            row["name"] = json!(name);
            tools.push(row);
        }
        let mut report = all.report();
        report["format"] = json!("agenticos.tool-profile.v1");
        report["tool_count"] = json!(count);
        if rank != Rank::Duration {
            report["rank_by"] = json!(rank);
        }
        if alternatives {
            report["extra_tools"] = Value::Array(tools.split_off(RANKS));
        }
        report["tools"] = Value::Array(tools);
        report["partial"] = json!(false);
        report
    }

    fn import(&mut self, row: &'a Value) -> Result<()> {
        if row["method"] == "item/completed" {
            let item = &row["params"]["item"];
            ensure!(
                item["type"] == "mcpToolCall",
                "僅支援 Codex 的 MCP 完成事件"
            );
            let server = identifier(&item["server"])?;
            let name = identifier(&item["tool"])?;
            let state = mcp_status(item)?;
            self.record(
                (Some("mcp"), Some(server), name),
                state,
                millis(&item["durationMs"])?,
            );
        } else if let Some(choices) = row["choices"].as_array() {
            // 非串流回覆中的呼叫只代表模型提出要求，沒有執行結果。
            let before = self.all.total;
            for choice in choices {
                let message = choice.get("message").context("請提供非串流的工具要求")?;
                if message["tool_calls"].is_null() {
                    continue;
                }
                for call in message["tool_calls"]
                    .as_array()
                    .context("工具要求須為陣列")?
                {
                    ensure!(call["type"] == "function", "僅支援函式要求");
                    self.record(
                        (
                            Some("function"),
                            None,
                            identifier(&call["function"]["name"])?,
                        ),
                        "requested",
                        None,
                    );
                }
            }
            ensure!(self.all.total > before, "回覆未包含工具要求");
        } else {
            let ns = match row["namespace"].as_str() {
                Some(value @ ("cli" | "desktop" | "system")) => Some(value),
                _ if row["namespace"].is_null() => None,
                _ => bail!("工具命名空間無效"),
            };
            let (name, state) = if row.get("name").is_some() {
                (&row["name"], &row["status"])
            } else {
                (&row["tool"], &row["execution_state"])
            };
            let name = if name == "" { "" } else { identifier(name)? };
            let state = match state.as_str() {
                Some("running") => "running",
                Some(s) => ToolOutcome::from_status(s)
                    .context("工具狀態無效")?
                    .status(),
                None => bail!("缺少工具狀態"),
            };
            self.record((ns, None, name), state, millis(&row["duration_ms"])?);
        }
        ensure!(self.all.total <= LIMIT, "工具紀錄超過 512 筆");
        Ok(())
    }
}

fn mcp_status(item: &Value) -> Result<&'static str> {
    match item["status"].as_str() {
        Some("completed") if item["error"].is_null() && item["result"]["isError"] != true => {
            Ok("returned")
        }
        Some("failed" | "completed") => Ok("failed"),
        _ => bail!("MCP 工具尚未完成或狀態無效"),
    }
}

fn identifier(value: &Value) -> Result<&str> {
    value
        .as_str()
        .filter(|s| {
            !s.is_empty()
                && s.len() <= 128
                && s.bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_.-".contains(&b))
        })
        .context("工具或伺服器識別碼無效")
}
fn millis(value: &Value) -> Result<Option<u32>> {
    if value.is_null() {
        return Ok(None);
    }
    let n = value.as_f64().context("耗時須為數字")?;
    ensure!(
        (0.0..=u32::MAX as f64).contains(&n) && n.fract() == 0.0,
        "耗時須為非負整數毫秒"
    );
    Ok(Some(n as u32))
}

fn parse_input(text: &str) -> Result<Value> {
    let text = text.strip_prefix('\u{feff}').unwrap_or(text);
    if stream::is_sse(text) {
        return Ok(json!({"stream":text}));
    }
    match serde_json::from_str::<Value>(text) {
        Ok(data) if data["method"] == "item/started" => Ok(json!({"stream":data.to_string()})),
        Ok(data) => Ok(data),
        Err(_) if text.trim().contains('\n') => Ok(json!({"stream":text})),
        Err(e) => bail!("JSON 格式錯誤，第 {} 行第 {} 欄", e.line(), e.column()),
    }
}

// 串流的工具名稱由解析器持有。在此範圍內彙整，單組分析不需為比較複製名稱。
fn read<T>(
    data: &Value,
    emit: impl FnOnce(Profile<'_>, bool, Option<Value>) -> Result<T>,
) -> Result<T> {
    if let Some(value) = data.get("stream").filter(|_| data.get("choices").is_none()) {
        ensure!(
            data.get("entries").is_none(),
            "stream 與 entries 只能選一種"
        );
        let payload = value.as_str().context("stream 須為字串")?;
        return stream::read(payload.strip_prefix('\u{feff}').unwrap_or(payload), emit);
    }
    if data["method"] == "item/started" {
        return stream::read(&data.to_string(), emit);
    }
    let mut profile = Profile::default();
    let (rows, partial) = if let Some(page) = data.get("entries") {
        let entries = page.as_array().context("entries 須為陣列")?;
        let partial = data["total"]
            .as_u64()
            .is_some_and(|n| n > entries.len() as u64)
            || data["offset"].as_u64().unwrap_or(0) > 0
            || !data["next_cursor"].is_null();
        (entries.as_slice(), partial)
    } else {
        (
            data.as_array()
                .map_or(std::slice::from_ref(data), Vec::as_slice),
            false,
        )
    };
    ensure!(rows.len() <= LIMIT, "工具紀錄超過 512 筆");
    for (i, row) in rows.iter().enumerate() {
        profile
            .import(row)
            .with_context(|| format!("第 {} 筆工具紀錄無效", i + 1))?;
    }
    emit(profile, partial, None)
}

pub(crate) fn calculate(text: &str) -> Result<Value> {
    ensure!(text.len() <= BYTES, "工具紀錄超過 64 KiB");
    let data = parse_input(text)?;
    let input = data.get("entries").is_some()
        || (data.get("stream").is_some() && data.get("choices").is_none());
    let rank = if let Some(value) = data.get("rank_by") {
        ensure!(input, "rank_by 須搭配 entries 或 stream");
        Rank::parse(value.as_str().context("rank_by 須為字串")?)?
    } else {
        Rank::Duration
    };
    if let Some(baseline) = data.get("baseline") {
        ensure!(input, "比較時請提供本次 entries 或 stream");
        return comparison::report(&data, baseline, rank);
    }
    ensure!(
        data.get("comparison_offset").is_none(),
        "比較分頁須搭配 baseline"
    );
    read(&data, |profile, partial, stream| {
        let mut result = profile.ranked(rank, false);
        if let Some(info) = stream {
            result["stream"] = info;
        }
        result["partial"] = json!(partial);
        Ok(result)
    })
}

pub fn cli(args: &[String]) -> Result<()> {
    ensure!(
        args.len() <= 1,
        "請提供一份 JSON、Codex JSONL 或 LocalAI SSE"
    );
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("--help" | "-h") => {
            println!("agenticos --tool-profile [JSON|-]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(BYTES as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn profile_protocols_and_missing_data() -> Result<()> {
        let data = json!({"total":50,"entries":[
            {"namespace":"cli","name":"file","status":"failed","duration_ms":0,"file_path":"/private"},
            {"namespace":"cli","tool":"file","execution_state":"returned","duration_ms":11},
            {"namespace":"cli","name":"file","status":"not_dispatched","duration_ms":90},
            {"namespace":"cli","name":"file","status":"running","duration_ms":80},
            {"namespace":"system","name":"file","status":"outcome_unknown"},
            {"method":"item/completed","params":{"item":{"type":"mcpToolCall","server":"s","tool":"file",
                "durationMs":120,"status":"completed","arguments":{"secret":"private"},"result":{"isError":true}}}},
            {"choices":[{"message":{"tool_calls":[{"type":"function","function":{"name":"file","arguments":"private"}}]}}]}
        ]});
        let r = calculate(&data.to_string())?;
        assert_eq!(r["total"], 7);
        assert_eq!(r["tool_count"], 4);
        assert_eq!(r["timed"], 3);
        assert_eq!(r["duration_sum_ms"], 131);
        assert_eq!(r["p50_ms"], 11);
        assert_eq!(r["p95_ms"], 120);
        assert_eq!(r["status_counts"]["requested"], 1);
        assert_eq!(r["status_counts"]["failed"], 2);
        assert_eq!(r["tools"][0]["server"], "s");
        assert_eq!(r["tools"][1]["p50_ms"], 0);
        assert_eq!(r["tools"][1]["p95_ms"], 11);
        assert_eq!(r["partial"], true);
        assert!(!r.to_string().contains("private"));
        Ok(())
    }

    #[test]
    fn ranking_uses_all_groups_and_snapshot_keeps_each_winner_once() -> Result<()> {
        let mut events: Vec<_> = (0..20)
            .map(|i| json!({"name":format!("slow{i}"),"status":"returned","duration_ms":100+i}))
            .collect();
        for _ in 0..5 {
            events.push(json!({"name":"frequent","status":"returned","duration_ms":0}));
        }
        events.push(json!({"name":"broken","status":"failed"}));
        let mut p = Profile::default();
        for event in &events {
            p.import(event)?;
        }
        let snapshot = p.ranked(Rank::Duration, true);
        let names = |key: &str| {
            snapshot[key]
                .as_array()
                .unwrap()
                .iter()
                .map(|v| v["name"].as_str().unwrap())
                .collect::<Vec<_>>()
        };
        assert_eq!(names("tools").len(), 12);
        assert_eq!(names("extra_tools"), ["broken", "frequent"]);
        for (mode, first) in [
            ("duration", "slow19"),
            ("failures", "broken"),
            ("calls", "frequent"),
            ("p95", "slow19"),
        ] {
            let r = calculate(&json!({"entries":events,"rank_by":mode}).to_string())?;
            assert_eq!(r["tools"][0]["name"], first);
            assert_eq!(r["tools"].as_array().unwrap().len(), 12);
            assert_eq!(r["duration_sum_ms"], snapshot["duration_sum_ms"]);
        }
        assert!(calculate(r#"{"entries":[],"rank_by":"oops"}"#).is_err());
        Ok(())
    }

    #[test]
    fn profile_bounds_and_ranks() -> Result<()> {
        let rows: Vec<_> = (0..20)
            .map(|i| json!({"name": format!("t{i}"),"duration_ms":i,"status":"state_verified"}))
            .collect();
        let r = calculate(&json!(rows).to_string())?;
        assert_eq!(r["p50_ms"], 9);
        assert_eq!(r["p95_ms"], 18);
        assert_eq!(r["tools"][0]["name"], "t19");
        assert_eq!(r["tools"].as_array().unwrap().len(), 12);
        assert_eq!(r["duration_sum_ms"], 190);
        assert!(calculate("[]")?["p50_ms"].is_null());
        let row = json!({"name":"a","status":"returned"});
        assert_eq!(
            calculate(&json!(vec![&row; LIMIT]).to_string())?["total"],
            LIMIT
        );
        assert!(calculate(&json!(vec![&row; LIMIT + 1]).to_string()).is_err());
        for data in [
            json!({"name":"=cmd","status":"returned"}),
            json!({"name":"x","status":"no"}),
            json!({"name":"x","status":"failed","duration_ms":-1}),
            json!({"name":"x","status":"failed","duration_ms":0.1}),
            json!({"name":"x","status":"failed","duration_ms":4294967296u64}),
            json!({"choices":[{"delta":{"tool_calls":[]}}]}),
            json!({"entries":{}}),
        ] {
            assert!(calculate(&data.to_string()).is_err());
        }
        Ok(())
    }
}
