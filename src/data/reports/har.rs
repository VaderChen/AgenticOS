//! 離線 HAR 分析。略過 Cookie、標頭及內容，不查詢網路，預設不回傳主機與路徑。
use super::trace_cli::{self, Kind};
use anyhow::{Context, Result, ensure};
use chrono::DateTime;
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;
use url::Url;

pub(crate) const ID: &str = "development.har-report";
pub(crate) const HELP: &str = r#"離線分析 HAR 網路紀錄。request 為 JSON 字串，current 和選填的 baseline 為 HAR 文字。上限 64 KiB，先移除敏感資料。view 可用 requests（時間軸）、endpoints（依方法、來源及路徑比較 P95）。filter 為 all、failed、slow、ai、regressed 或 missing（限端點）。slow_ms 預設 1000，increase_ms 預設 100。endpoint 指定端點編號，query 搜尋顯示欄位。show_paths 預設 false，若開啟會揭露主機與路徑，僅當作資料。summary 始終涵蓋全表。依 next_offset 續查，limit 1 到 20。"#;
const USAGE: &str = "agenticos --har-report [JSON|-] [--fail-on failure|slow|regression|missing]\nagenticos --har-report --current 本次.har [--baseline 基準.har] [--view requests|endpoints] [--filter 篩選] [--endpoint 編號] [--query 文字] [--show-paths] [--slow-ms 毫秒] [--increase-ms 毫秒] [--offset 起點] [--limit 筆數] [--fail-on 條件]";
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    current: String,
    baseline: Option<String>,
    view: Option<String>,
    filter: Option<String>,
    query: Option<String>,
    endpoint: Option<usize>,
    slow_ms: Option<u32>,
    increase_ms: Option<u32>,
    #[serde(default)]
    show_paths: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}
#[derive(Deserialize)]
struct Archive<'a> {
    #[serde(borrow)]
    log: Log<'a>,
}
#[derive(Deserialize)]
struct Log<'a> {
    #[serde(borrow)]
    entries: Vec<&'a serde_json::value::RawValue>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Entry {
    started_date_time: String,
    time: f64,
    request: Http,
    response: Response,
    #[serde(default)]
    timings: Timings,
}
#[derive(Deserialize)]
struct Http {
    method: String,
    url: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Response {
    status: i32,
    body_size: Option<i64>,
}
#[derive(Default, Deserialize)]
struct Timings {
    blocked: Option<f64>,
    dns: Option<f64>,
    connect: Option<f64>,
    ssl: Option<f64>,
    send: Option<f64>,
    wait: Option<f64>,
    receive: Option<f64>,
}

// 以微秒排序及比較，避免同一門檻因為浮點減法而錯分。
fn micros(value: Option<f64>) -> Result<Option<i64>> {
    let Some(v) = value else { return Ok(None) };
    if v == -1. {
        return Ok(None);
    }
    ensure!((0.0..=86_400_000.0).contains(&v), "請核對耗時");
    Ok(Some((v * 1000.).round() as i64))
}
fn ms(v: i64) -> f64 {
    v as f64 / 1000.
}
fn p95(times: &[i64]) -> Option<i64> {
    times
        .get((times.len() * 95).div_ceil(100).checked_sub(1)?)
        .copied()
}
fn category(method: &str, path: &str) -> &'static str {
    match (method, path.trim_end_matches('/')) {
        ("POST", "/v1/responses" | "/responses" | "/backend-api/codex/responses") => "responses",
        ("POST", "/v1/chat/completions" | "/chat/completions") => "chat",
        ("POST", "/v1/completions" | "/completions") => "completions",
        ("POST", "/v1/embeddings" | "/embeddings") => "embeddings",
        ("POST", "/v1/tokenize" | "/v1/detokenize") => "tokens",
        ("POST", "/v1/images/generations") => "images",
        ("GET", "/v1/models" | "/v1/models/capabilities") => "models",
        ("GET" | "POST", "/mcp") => "mcp",
        _ => "http",
    }
}
#[derive(Default)]
struct Stats {
    total: usize,
    failed: usize,
    slow: usize,
    times: Vec<i64>,
}
impl Stats {
    fn add(&mut self, elapsed: Option<i64>, failure: bool, slow: bool) {
        self.total += 1;
        self.failed += failure as usize;
        self.slow += slow as usize;
        if let Some(time) = elapsed {
            self.times.push(time)
        }
    }
}
struct Group {
    id: usize,
    method: String,
    target: String,
    kind: &'static str,
    now: Stats,
    old: Stats,
    change: Option<i64>,
    regressed: bool,
}
impl Group {
    fn describe(&self, show: bool, mut v: Value) -> Value {
        let method = match self.method.as_str() {
            "GET" | "POST" | "PUT" | "DELETE" | "HEAD" | "PATCH" | "OPTIONS" | "TRACE"
            | "CONNECT" => self.method.as_str(),
            _ => "OTHER",
        };
        v["endpoint"] = json!(self.id);
        v["method"] = json!(method);
        v["kind"] = json!(self.kind);
        if show {
            // 不截斷用於比較的識別，只縮短畫面及剪貼簿的顯示內容。
            let n = self
                .target
                .char_indices()
                .nth(384)
                .map_or(self.target.len(), |(n, _)| n);
            v["target"] = json!(&self.target[..n]);
            v["truncated"] = json!(n != self.target.len());
        }
        v
    }
}
struct Row {
    index: usize,
    group: usize,
    start: i64,
    time: Option<i64>,
    phases: [Option<i64>; 7],
    failed: bool,
    slow: bool,
    status: i32,
    bytes: Option<i64>,
}
#[derive(Default)]
struct Capture {
    rows: Vec<Row>,
    stats: Stats,
    ignored: usize,
    body: i64,
    unknown: usize,
    ai: usize,
}
fn parse(
    text: &str,
    baseline: bool,
    slow: i64,
    groups: &mut Vec<Group>,
    ids: &mut BTreeMap<(String, String), usize>,
) -> Result<Capture> {
    // 反序列化時跳過未使用的欄位，錯誤訊息不包含輸入片段。
    let archive: Archive = serde_json::from_str(text.trim_start_matches('\u{feff}'))
        .map_err(|e| anyhow::anyhow!("HAR 格式錯誤，第 {} 行第 {} 欄", e.line(), e.column()))?;
    ensure!(archive.log.entries.len() <= 32768, "每份最多 32768 筆紀錄");
    let mut c = Capture::default();
    // 先建立指向原始輸入的切片，每次只保留一個解碼後的請求。
    for (i, entry) in archive.log.entries.into_iter().enumerate() {
        let index = i + 1;
        let e: Entry = serde_json::from_str(entry.get())
            .map_err(|_| anyhow::anyhow!("第 {index} 筆 HAR 紀錄格式錯誤"))?;
        let raw = e.request.url;
        let scheme = raw.split_once(':').context("無效的請求網址")?.0;
        if !scheme.eq_ignore_ascii_case("http") && !scheme.eq_ignore_ascii_case("https") {
            c.ignored += 1;
            continue;
        }
        let url = Url::parse(&raw).with_context(|| format!("第 {index} 筆網址無效"))?;
        let target = format!("{}{}", url.origin().ascii_serialization(), url.path());
        let method = e.request.method;
        ensure!(
            !method.is_empty()
                && method.len() <= 32
                && method
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"-_".contains(&b)),
            "第 {index} 筆方法無效"
        );
        let status = e.response.status;
        ensure!(
            matches!(status, -1 | 0 | 100..=599),
            "第 {index} 筆狀態碼無效"
        );
        let bytes = e.response.body_size.filter(|&n| n != -1);
        ensure!(bytes.is_none_or(|v| v >= 0), "第 {index} 筆回應大小無效");
        let time = micros(Some(e.time))?;
        let start = DateTime::parse_from_rfc3339(&e.started_date_time)
            .with_context(|| format!("第 {index} 筆開始時間無效"))?
            .timestamp_micros();
        let t = e.timings;
        let phases = [
            micros(t.blocked)?,
            micros(t.dns)?,
            micros(t.connect)?,
            micros(t.send)?,
            micros(t.wait)?,
            micros(t.receive)?,
            micros(t.ssl)?,
        ];
        let group = *ids
            .entry((method, target))
            .or_insert_with_key(|(method, target)| {
                let n = groups.len();
                groups.push(Group {
                    id: n + 1,
                    method: method.clone(),
                    target: target.clone(),
                    kind: category(method, url.path()),
                    now: Stats::default(),
                    old: Stats::default(),
                    change: None,
                    regressed: false,
                });
                n
            });
        let g = &mut groups[group];
        let failure = !(100..400).contains(&status);
        let late = time.is_some_and(|v| v >= slow);
        c.stats.add(time, failure, late);
        if baseline {
            g.old.add(time, failure, late);
            continue;
        }
        g.now.add(time, failure, late);
        if let Some(n) = bytes {
            c.body = c.body.checked_add(n).context("回應大小加總超出範圍")?
        } else {
            c.unknown += 1
        }
        c.ai += (g.kind != "http") as usize;
        c.rows.push(Row {
            index,
            group,
            start,
            time,
            phases,
            failed: failure,
            slow: late,
            status,
            bytes,
        });
    }
    c.stats.times.sort_unstable();
    Ok(c)
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    report(trace_cli::request(raw)?)
}

fn report(req: Request) -> Result<Value> {
    let comparing = req.baseline.is_some();
    let view = req.view.as_deref().unwrap_or("requests");
    let filter = req.filter.as_deref().unwrap_or("all");
    let query = req.query.as_deref().unwrap_or("").trim().to_lowercase();
    let limit = req.limit.unwrap_or(10);
    let slow = req.slow_ms.unwrap_or(1000);
    let increase = req.increase_ms.unwrap_or(100);
    ensure!(
        matches!(view, "requests" | "endpoints") && (1..=20).contains(&limit) && query.len() <= 256,
        "請核對顯示方式、搜尋文字或筆數"
    );
    ensure!(
        matches!(
            filter,
            "all" | "ai" | "slow" | "failed" | "regressed" | "missing"
        ),
        "無效篩選"
    );
    ensure!(
        !matches!(filter, "missing" | "regressed") || comparing,
        "此篩選需要基準"
    );
    ensure!(
        filter != "missing" || view == "endpoints",
        "請在端點比對檢視缺少的項目"
    );
    ensure!(
        (1..=86_400_000).contains(&slow) && (1..=86_400_000).contains(&increase),
        "門檻須為 1 至 86400000 毫秒"
    );
    let mut groups = Vec::new();
    let mut ids = BTreeMap::new();
    let current = parse(
        &req.current,
        false,
        i64::from(slow) * 1000,
        &mut groups,
        &mut ids,
    )
    .context("本次報告無效")?;
    let old = req
        .baseline
        .as_deref()
        .map(|s| parse(s, true, i64::from(slow) * 1000, &mut groups, &mut ids))
        .transpose()
        .context("基準報告無效")?;
    drop(ids);
    ensure!(
        req.endpoint.is_none_or(|n| (1..=groups.len()).contains(&n)),
        "端點編號不存在"
    );
    for g in &mut groups {
        g.now.times.sort_unstable();
        g.old.times.sort_unstable();
        g.change = p95(&g.now.times).zip(p95(&g.old.times)).map(|(n, b)| n - b);
        g.regressed = g.change.is_some_and(|v| v >= i64::from(increase) * 1000);
    }
    let mut rows = current.rows;
    rows.sort_unstable_by_key(|r| (r.start, r.index));
    let first = rows.first().map_or(0, |r| r.start);
    let span = rows
        .iter()
        .map(|r| r.start - first + r.time.unwrap_or(0))
        .max();
    let s = &current.stats;
    let summary = json!({
        "total":s.total,"timed":s.times.len(),"failed":s.failed,"slow":s.slow,"ai":current.ai,
        "ignored":current.ignored,"p95_ms":p95(&s.times).map(ms),"span_ms":span.map(ms),"span_partial":s.times.len()!=s.total,
        "body_bytes":current.body.to_string(),"unknown_sizes":current.unknown,
        "endpoints":groups.iter().filter(|g|g.now.total>0).count(),
        "regressed":comparing.then(||groups.iter().filter(|g|g.regressed).count()),
        "missing":comparing.then(||groups.iter().filter(|g|g.now.total==0).count()),
        "added":comparing.then(||groups.iter().filter(|g|g.old.total==0).count()),
        "baseline_total":old.as_ref().map(|c|c.stats.total),"baseline_ignored":old.as_ref().map(|c|c.ignored),
        "baseline_p95_ms":old.as_ref().and_then(|c|p95(&c.stats.times)).map(ms)
    });
    // 只將本頁轉成 JSON。先計算完整統計，再套用篩選及分頁。
    let selected = |g: &Group, failed: bool, late: bool| -> bool {
        if req.endpoint.is_some_and(|id| id != g.id) {
            return false;
        }
        let pass = match filter {
            "failed" => failed,
            "slow" => late,
            "ai" => g.kind != "http",
            "regressed" => g.regressed,
            "missing" => g.now.total == 0,
            _ => true,
        };
        pass && (query.is_empty()
            || g.kind.contains(&query)
            || g.method.to_lowercase().contains(&query)
            || (req.show_paths && g.target.to_lowercase().contains(&query)))
    };
    let mut matched = 0;
    let mut page = Vec::new();
    let mut include = || {
        matched += 1;
        matched > req.offset && matched - req.offset <= limit
    };
    if view == "requests" {
        for r in rows {
            let g = &groups[r.group];
            if !selected(g, r.failed, r.slow) || !include() {
                continue;
            }

            let [blocked, dns, connect, send, wait, receive, tls] = r.phases.map(|v| v.map(ms));
            page.push(g.describe(req.show_paths,json!({
                "index":r.index,"status":r.status,"failed":r.failed,"slow":r.slow,
                "start_ms":ms(r.start-first),"ms":r.time.map(ms),"body_bytes":r.bytes.map(|v|v.to_string()),
                "timings":{"blocked":blocked,"dns":dns,"connect":connect,"send":send,"wait":wait,"receive":receive,"tls":tls}
            })));
        }
    } else {
        groups.sort_unstable_by_key(|g| (std::cmp::Reverse(p95(&g.now.times)), g.id));
        for g in groups {
            if !selected(&g, g.now.failed > 0, g.now.slow > 0) || !include() {
                continue;
            }

            page.push(g.describe(req.show_paths,json!({
                "total":g.now.total,"timed":g.now.times.len(),"failed":g.now.failed,"slow":g.now.slow,
                "p95_ms":p95(&g.now.times).map(ms),"baseline_total":comparing.then_some(g.old.total),
                "baseline_timed":comparing.then_some(g.old.times.len()),"baseline_p95_ms":p95(&g.old.times).map(ms),
                "delta_ms":g.change.map(ms),"regressed":comparing.then_some(g.regressed)
            })));
        }
    }
    // 避免長路徑耗盡桌面工具通道。縮短本頁時仍以實際筆數續查。
    let mut budget = 11000_usize;
    for index in 0..page.len() {
        let size = page[index].to_string().len() + 1;
        if size > budget {
            page.truncate(index);
            break;
        }
        budget -= size;
    }
    ensure!(req.offset <= matched, "起點超過篩選結果");
    let end = req.offset + page.len();
    Ok(
        json!({"view":view,"filter":filter,"summary":summary,"slow_ms":slow,"increase_ms":increase,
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
            ("--endpoint", Kind::Number),
            ("--slow-ms", Kind::Number),
            ("--increase-ms", Kind::Number),
            ("--show-paths", Kind::Flag),
        ],
        &[
            ("failure", "failed", false),
            ("slow", "slow", false),
            ("regression", "regressed", true),
            ("missing", "missing", true),
        ],
        report,
    )
}
