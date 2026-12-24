//! 執行時間軸。僅保留同步事件的必要欄位，不解碼事件參數。
use super::trace_cli::{self, Kind};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json, value::RawValue};
use std::{cmp::Reverse, collections::BTreeMap};

pub(crate) const ID: &str = "development.trace-report";
pub(crate) const HELP: &str = r#"分析 Chrome Trace Event JSON 或 AgenticOS 的純計算流程 profile。request 為 JSON 字串，current 及選填的 baseline 是文字。只解析 X、B、E 同步耗時事件。view 為 events、groups 或 threads，預設 events。filter 為 all、slow、regressed、missing（限群組）。slow_us 預設 16000，increase_us 預設 1000（群組 P95 增量）。事件可用 group、track 編號深入查看。query 搜尋名稱與分類。redact 隱藏名稱與分類，請先移除敏感資料。limit 1 到 20，依 next_offset 續查。summary 不受篩選影響。"#;
const USAGE: &str = "agenticos --trace-report [JSON|-] [--fail-on slow|regression|missing|incomplete]\nagenticos --trace-report --current 本次.json [--baseline 基準.json] [--view events|groups|threads] [--filter 篩選] [--group 編號] [--track 編號] [--query 文字] [--redact] [--slow-us 微秒] [--increase-us 微秒] [--offset 起點] [--limit 筆數] [--fail-on 條件]";
const MAX: usize = 65536;
const DAY: u64 = 86_400_000_000;
#[derive(Deserialize, Default)]
#[serde(deny_unknown_fields, default)]
struct Request {
    current: String,
    baseline: Option<String>,
    view: Option<String>,
    filter: Option<String>,
    query: Option<String>,
    track: Option<usize>,
    group: Option<usize>,
    slow_us: Option<u64>,
    increase_us: Option<u64>,
    redact: bool,
    offset: usize,
    limit: Option<usize>,
}

#[derive(Deserialize)]
struct Envelope<'a> {
    #[serde(rename = "traceEvents", borrow)]
    events: Option<&'a RawValue>,
    #[serde(borrow)]
    profile: Option<&'a RawValue>,
}

// 先限制元素數量，避免大量極小元素在進入報表之前就擴張記憶體。
struct Items<'a>(Vec<&'a RawValue>);
impl<'de> Deserialize<'de> for Items<'de> {
    fn deserialize<D: serde::Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        struct List;
        impl<'de> serde::de::Visitor<'de> for List {
            type Value = Items<'de>;
            fn expecting(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
                f.write_str("事件陣列")
            }
            fn visit_seq<A: serde::de::SeqAccess<'de>>(
                self,
                mut seq: A,
            ) -> Result<Self::Value, A::Error> {
                let mut out = Vec::new();
                while let Some(v) = seq.next_element()? {
                    if out.len() == MAX {
                        return Err(serde::de::Error::custom("事件超過 65536 筆"));
                    }
                    out.push(v);
                }
                Ok(Items(out))
            }
        }
        d.deserialize_seq(List)
    }
}

#[derive(Deserialize)]
struct Phase {
    ph: String,
}
#[derive(Deserialize)]
struct Event {
    pid: i64,
    tid: i64,
    ts: f64,
    dur: Option<f64>,
    name: Option<String>,
    cat: Option<String>,
}
#[derive(Deserialize)]
struct Step {
    elapsed_us: u64,
}

#[derive(Default)]
struct Stats {
    times: Vec<u64>,
    total: u64,
    own: u64,
    unknown: bool,
    slow: usize,
}
impl Stats {
    fn add(&mut self, span: &Span, slow: u64) {
        let duration = span.end - span.start;
        self.times.push(duration);
        self.total += duration;
        self.own += span.own.unwrap_or_default();
        self.unknown |= span.own.is_none();
        self.slow += usize::from(duration >= slow);
    }
    fn p95(&self) -> Option<u64> {
        self.times
            .get((self.times.len() * 95).div_ceil(100).checked_sub(1)?)
            .copied()
    }
    fn finish(&mut self) {
        self.times.sort_unstable()
    }
}
#[derive(Default)]
struct Group {
    name: String,
    category: String,
    now: Stats,
    old: Stats,
}
impl Group {
    fn delta(&self) -> Option<i64> {
        Some(self.now.p95()? as i64 - self.old.p95()? as i64)
    }
    fn label(&self, row: &mut Value, redact: bool) {
        if !redact {
            row["name"] = json!(self.name.chars().take(192).collect::<String>());
            row["category"] = json!(self.category.chars().take(96).collect::<String>());
            row["truncated"] =
                json!(self.name.chars().count() > 192 || self.category.chars().count() > 96);
        }
    }
}

struct Span {
    index: usize,
    track: usize,
    group: usize,
    start: u64,
    end: u64,
    own: Option<u64>,
    depth: Option<usize>,
    parent: Option<usize>,
}
#[derive(Default)]
struct Track {
    pid: i64,
    tid: i64,
    busy: u64,
    covered: u64,
    ambiguous: bool,
    stats: Stats,
    // 完成配對後，改存依時間排序的尚未結束之區段。
    stack: Vec<usize>,
}
#[derive(Default)]
struct Trace {
    spans: Vec<Span>,
    tracks: Vec<Track>,
    ignored: usize,
    unpaired: usize,
    first: u64,
    span: u64,
    busy: u64,
    thread_time: u64,
    slow: usize,
    flow: bool,
}
#[derive(Default)]
struct Catalog {
    keys: BTreeMap<(String, String), usize>,
    groups: Vec<Group>,
}

// 以奈秒整數計算，保留微秒小數，先驗證範圍才轉為整數。
fn ns(t: f64) -> Result<u64> {
    ensure!(
        (0.0..=9_007_199_254_740_991.0).contains(&t),
        "時間必須是有效非負微秒數"
    );
    // 將整數部分先轉為整數，避免大型時間戳乘上一千時失去微秒精度。
    Ok((t as u64) * 1000 + (t.fract() * 1000.0).round() as u64)
}
fn us(n: u64) -> f64 {
    n as f64 / 1000.0
}

impl Catalog {
    fn group(&mut self, name: String, category: String) -> Result<usize> {
        ensure!(
            !name.trim().is_empty() && name.len() <= 4096 && category.len() <= 2048,
            "事件名稱或分類長度無效"
        );
        let id = self.groups.len();
        let key = (name, category);
        if let Some(&index) = self.keys.get(&key) {
            return Ok(index);
        }
        self.groups.push(Group {
            name: key.0.clone(),
            category: key.1.clone(),
            ..Group::default()
        });
        self.keys.insert(key, id);
        Ok(id)
    }

    fn parse(&mut self, text: &str, slow: u64, old: bool) -> Result<Trace> {
        let text = text.trim_start_matches('\u{feff}').trim_start();
        let (raw, flow) = if text.starts_with('[') {
            (text, false)
        } else {
            let envelope: Envelope = serde_json::from_str(text)
                .map_err(|_| anyhow::anyhow!("請提供 Trace Event JSON 或含 profile 的流程結果"))?;
            if let Some(raw) = envelope.events {
                (raw.get(), false)
            } else {
                (
                    envelope
                        .profile
                        .context("缺少 traceEvents 或 profile")?
                        .get(),
                    true,
                )
            }
        };
        let items: Items = serde_json::from_str(raw)
            .map_err(|_| anyhow::anyhow!("事件清單無效或超過 65536 筆"))?;
        let mut trace = Trace {
            flow,
            ..Trace::default()
        };
        let mut tracks = BTreeMap::new();
        let mut clock = 0;
        for (i, item) in items.0.iter().enumerate() {
            let index = i + 1;
            let (phase, event) = if flow {
                let step: Step = serde_json::from_str(item.get())
                    .map_err(|_| anyhow::anyhow!("第 {index} 步計時無效"))?;
                ensure!(step.elapsed_us <= DAY, "步驟耗時超過一天");
                let start = clock;
                clock += step.elapsed_us;
                (
                    "X".to_owned(),
                    Event {
                        pid: 0,
                        tid: 0,
                        ts: start as f64,
                        dur: Some(step.elapsed_us as f64),
                        name: Some(format!("#{index}")),
                        cat: Some("flow".to_owned()),
                    },
                )
            } else {
                let phase: Phase = serde_json::from_str(item.get())
                    .map_err(|_| anyhow::anyhow!("第 {index} 筆缺少階段"))?;
                if !matches!(phase.ph.as_str(), "X" | "B" | "E") {
                    trace.ignored += 1;
                    continue;
                }
                let event: Event = serde_json::from_str(item.get())
                    .map_err(|_| anyhow::anyhow!("第 {index} 筆事件的時間或執行緒無效"))?;
                (phase.ph, event)
            };
            let start = ns(event.ts)?;
            let track = *tracks.entry((event.pid, event.tid)).or_insert_with(|| {
                trace.tracks.push(Track {
                    pid: event.pid,
                    tid: event.tid,
                    ..Track::default()
                });
                trace.tracks.len() - 1
            });
            let stack = &mut trace.tracks[track].stack;
            if phase == "E" {
                if let Some(open) = stack.pop() {
                    let span = &mut trace.spans[open];
                    ensure!(span.start <= start, "第 {index} 筆的結束時間早於開始");
                    span.end = start;
                } else {
                    trace.unpaired += 1;
                }
                continue;
            }
            let group = self.group(
                event
                    .name
                    .with_context(|| format!("第 {index} 筆缺少名稱"))?,
                event.cat.unwrap_or_default(),
            )?;
            let end = if phase == "B" {
                stack.push(trace.spans.len());
                u64::MAX
            } else {
                let duration = ns(event
                    .dur
                    .with_context(|| format!("第 {index} 筆缺少 dur"))?)?;
                start.checked_add(duration).context("時間超過範圍")?
            };
            trace.spans.push(Span {
                index,
                track,
                group,
                start,
                end,
                depth: None,
                own: None,
                parent: None,
            });
        }
        for track in &mut trace.tracks {
            trace.unpaired += track.stack.len();
            track.stack.clear();
        }
        trace.spans.retain(|s| s.end != u64::MAX);
        trace
            .spans
            .sort_unstable_by_key(|s| (s.start, Reverse(s.end), s.index));
        trace.first = trace
            .spans
            .first()
            .context("找不到完整的同步耗時事件")?
            .start;
        // 依開始、結束的反序及原始序號排序。同一執行緒只扣除直屬子事件，
        // 不重複扣除孫事件。跨執行緒與單執行緒的聯集各自計算。
        let mut covered = trace.first;
        for i in 0..trace.spans.len() {
            let (before, rest) = trace.spans.split_at_mut(i);
            let s = &mut rest[0];
            ensure!(
                s.end - trace.first <= DAY * 1000,
                "單份追蹤的時間跨度最多一天"
            );
            trace.busy += s.end.saturating_sub(covered.max(s.start));
            covered = covered.max(s.end);
            let track = &mut trace.tracks[s.track];
            track.busy += s.end.saturating_sub(track.covered.max(s.start));
            track.covered = track.covered.max(s.end);
            while track
                .stack
                .last()
                .is_some_and(|&j| before[j].end <= s.start)
            {
                track.stack.pop();
            }
            s.own = Some(s.end - s.start);
            s.depth = Some(track.stack.len());
            if let Some(&j) = track.stack.last() {
                let parent = &mut before[j];
                if parent.end < s.end {
                    track.ambiguous = true;
                }
                if !track.ambiguous {
                    s.parent = Some(parent.index);
                    parent.own = parent.own.map(|n| n - (s.end - s.start));
                }
            }
            track.stack.push(i);
        }
        trace.span = covered - trace.first;
        for s in &mut trace.spans {
            let track = &mut trace.tracks[s.track];
            if track.ambiguous {
                s.own = None;
                s.parent = None;
                s.depth = None;
            }
            let g = &mut self.groups[s.group];
            if old {
                g.old.add(s, slow);
            } else {
                g.now.add(s, slow);
            }
            if !old {
                track.stats.add(s, slow);
            }
        }
        for t in &mut trace.tracks {
            t.stats.finish();
            trace.thread_time += t.busy;
            trace.slow += t.stats.slow;
        }
        Ok(trace)
    }
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    report(trace_cli::request(raw)?)
}
fn report(req: Request) -> Result<Value> {
    let view = req.view.as_deref().unwrap_or("events");
    let filter = req.filter.as_deref().unwrap_or("all");
    let slow = req.slow_us.unwrap_or(16000);
    let increase = req.increase_us.unwrap_or(1000);
    let query = req.query.as_deref().unwrap_or("").trim().to_lowercase();
    let limit = req.limit.unwrap_or(12);
    let comparing = req.baseline.is_some();
    ensure!(
        matches!(view, "events" | "groups" | "threads")
            && (1..=20).contains(&limit)
            && (1..=DAY).contains(&slow)
            && (1..=DAY).contains(&increase),
        "請核對檢視、門檻及每頁筆數"
    );
    ensure!(
        query.len() <= 256 && (!(req.redact || view == "threads") || query.is_empty()),
        "隱藏名稱或依執行緒檢視時不支援文字搜尋"
    );
    ensure!(
        matches!(filter, "all" | "slow")
            || (comparing
                && ((filter == "regressed" && view != "threads")
                    || (filter == "missing" && view == "groups"))),
        "請核對篩選條件與基準資料"
    );
    ensure!(
        view == "events" || (req.group.is_none() && req.track.is_none()),
        "群組與執行緒編號僅限事件明細"
    );
    let mut catalog = Catalog::default();
    let trace = catalog.parse(&req.current, slow * 1000, false)?;
    drop(req.current);
    // 基準只需群組統計，產生分頁時不再保留其事件清單及執行緒。
    let baseline = if let Some(text) = req.baseline {
        let b = catalog.parse(&text, slow * 1000, true)?;
        ensure!(b.flow == trace.flow, "請使用相同格式的兩份追蹤資料");
        Some((
            b.spans.len(),
            b.unpaired,
            b.tracks.iter().filter(|t| t.ambiguous).count(),
        ))
    } else {
        None
    };
    drop(catalog.keys);
    ensure!(
        req.track.is_none_or(|t| t > 0
            && t <= trace.tracks.len()
            && !trace.tracks[t - 1].stats.times.is_empty()),
        "執行緒編號無效"
    );
    ensure!(
        req.group.is_none_or(|g| g > 0
            && g <= catalog.groups.len()
            && !catalog.groups[g - 1].now.times.is_empty()),
        "群組編號無效"
    );
    let mut regressed = 0;
    let mut missing = 0;
    let mut count = 0;
    let mut visible = Vec::new();
    for g in &mut catalog.groups {
        g.now.finish();
        g.old.finish();
        let absent = g.now.times.is_empty();
        let regression = g
            .delta()
            .is_some_and(|change| change >= (increase * 1000) as i64);
        regressed += usize::from(regression);
        missing += usize::from(absent && !g.old.times.is_empty());
        count += usize::from(!absent);
        visible.push(
            (query.is_empty()
                || g.name.to_lowercase().contains(&query)
                || g.category.to_lowercase().contains(&query))
                && match filter {
                    "regressed" => regression,
                    "missing" => absent,
                    "slow" => g.now.slow > 0,
                    _ => true,
                },
        );
    }
    let threads = trace
        .tracks
        .iter()
        .filter(|t| !t.stats.times.is_empty())
        .count();
    let crossed = trace.tracks.iter().filter(|t| t.ambiguous).count();
    let summary = json!({
     "total":trace.spans.len(),"format":if trace.flow{"profile"}else{"trace"},"groups":count,"threads":threads,
     "span_us":us(trace.span),"busy_us":us(trace.busy),"thread_us":us(trace.thread_time),
     "ignored":trace.ignored,"unpaired":trace.unpaired,"ambiguous_threads":crossed,"slow":trace.slow,
     "incomplete":trace.unpaired>0||crossed>0||baseline.is_some_and(|b|b.1>0||b.2>0),
     "baseline_total":baseline.map(|b|b.0),
     "baseline_unpaired":baseline.map(|b|b.1),
     "baseline_ambiguous_threads":baseline.map(|b|b.2),
     "regressed":comparing.then_some(regressed),"missing":comparing.then_some(missing)
    });
    let mut matched = 0;
    let mut page = Vec::new();
    let mut space = 10800usize;
    let mut include = |row: &dyn Fn() -> Value| {
        matched += 1;
        if matched <= req.offset || page.len() >= limit || space == 0 {
            return;
        }
        let value = row();
        let size = value.to_string().len() + 1;
        if size > space {
            space = 0;
            return;
        }
        space -= size;
        page.push(value);
    };
    let groups = &catalog.groups;
    match view {
        "events" => {
            for s in &trace.spans {
                if !visible[s.group]
                    || req.track.is_some_and(|n| n != s.track + 1)
                    || req.group.is_some_and(|n| n != s.group + 1)
                    || (filter == "slow" && s.end - s.start < slow * 1000)
                {
                    continue;
                }
                include(&|| {
                    let mut row = json!({"index":s.index,"group":s.group+1,"track":s.track+1,"depth":s.depth,"parent":s.parent,
     "start_us":us(s.start-trace.first),"duration_us":us(s.end-s.start),"self_us":s.own.map(us)});
                    groups[s.group].label(&mut row, req.redact);
                    row
                });
            }
        }
        "threads" => {
            let mut rows = trace
                .tracks
                .iter()
                .enumerate()
                .filter(|(_, t)| {
                    !t.stats.times.is_empty() && (filter != "slow" || t.stats.slow > 0)
                })
                .collect::<Vec<_>>();
            rows.sort_unstable_by_key(|(i, t)| (Reverse(t.busy), *i));
            for (i, t) in rows {
                include(&|| {
                    json!({"track":i+1,"pid":t.pid,"tid":t.tid,"total":t.stats.times.len(),"busy_us":us(t.busy),
     "p95_us":t.stats.p95().map(us),"slow":t.stats.slow,"ambiguous":t.ambiguous})
                });
            }
        }
        _ => {
            let mut rows = groups
                .iter()
                .enumerate()
                .filter(|(i, g)| {
                    visible[*i] && (!g.now.times.is_empty() || !g.old.times.is_empty())
                })
                .collect::<Vec<_>>();
            rows.sort_unstable_by_key(|(i, g)| (Reverse(g.now.p95()), *i));
            for (i, g) in rows {
                include(&|| {
                    let mut row = json!({"group":i+1,"total":g.now.times.len(),"slow":g.now.slow,
      "duration_us":(!g.now.times.is_empty()).then(||us(g.now.total)),
      "self_us":(!g.now.times.is_empty()&&!g.now.unknown).then(||us(g.now.own)),
      "p95_us":g.now.p95().map(us),"baseline_total":comparing.then_some(g.old.times.len()),
      "baseline_p95_us":g.old.p95().map(us),"delta_us":g.delta().map(|d|d as f64/1000.0)});
                    g.label(&mut row, req.redact);
                    row
                });
            }
        }
    }
    ensure!(req.offset <= matched, "起點超過篩選結果");
    let end = req.offset + page.len();
    Ok(
        json!({"view":view,"filter":filter,"summary":summary,"slow_us":slow,"increase_us":increase,
 "matched":matched,"offset":req.offset,"next_offset":(end<matched).then_some(end),"items":page}),
    )
}
pub(crate) fn cli(args: &[String]) -> Result<()> {
    trace_cli::run(
        args,
        USAGE,
        HELP,
        &[
            ("--view", Kind::Text),
            ("--group", Kind::Number),
            ("--track", Kind::Number),
            ("--slow-us", Kind::Number),
            ("--increase-us", Kind::Number),
            ("--redact", Kind::Flag),
        ],
        &[
            ("slow", "slow", false),
            ("regression", "regressed", true),
            ("missing", "missing", true),
            ("incomplete", "incomplete", false),
        ],
        report,
    )
}
