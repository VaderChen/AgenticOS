//! 依來源路徑和執行行號彙整 LCOV。報告內的路徑只作識別，不開啟來源檔。
use super::trace_cli::{self, Kind};
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;

pub(crate) const ID: &str = "development.coverage-report";
pub(crate) const HELP: &str = r#"分析 LCOV 行覆蓋率。request 為 JSON 字串，current 是本次報告文字，baseline 可填基準文字，不讀取來源路徑。view 可用 files 或 lines，file 為精確路徑，query 搜尋路徑。filter 可用 all、uncovered、regressed（失去覆蓋）、gained、new_uncovered（新增未覆蓋）、changed（校驗碼不同）、missing。minimum 是整數百分比，預設 80。summary 為完整統計，below 表示低於門檻。依 next_offset 續查，limit 1 到 30。以相同路徑和行號比對，不推測行號搬移。請求上限 64 KiB。"#;
const USAGE: &str = "agenticos --coverage-report [JSON|-] [--fail-on below|regression|new-uncovered|missing]\nagenticos --coverage-report --current 本次.info [--baseline 基準.info] [--minimum 百分比] [--view files|lines] [--filter 篩選] [--file 路徑] [--query 文字] [--offset 起點] [--limit 筆數] [--fail-on 條件]";
const MAX_LINES: usize = 250_000;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    current: String,
    baseline: Option<String>,
    view: Option<String>,
    filter: Option<String>,
    file: Option<String>,
    query: Option<String>,
    minimum: Option<u32>,
    limit: Option<usize>,
    #[serde(default)]
    offset: usize,
}

#[derive(Clone, Copy)]
struct Hit<'a> {
    count: u64,
    checksum: Option<&'a str>,
    record: usize,
}

fn merge<'a>(slot: &mut Option<Hit<'a>>, hit: Hit<'a>) -> Result<()> {
    let Some(old) = slot else {
        *slot = Some(hit);
        return Ok(());
    };
    ensure!(
        !different(*old, hit),
        "第 {} 行，同檔同行的校驗碼衝突",
        hit.record
    );
    old.count = old
        .count
        .checked_add(hit.count)
        .context("累加執行次數溢位")?;
    old.checksum = old.checksum.or(hit.checksum);
    Ok(())
}
fn different(a: Hit, b: Hit) -> bool {
    a.checksum.zip(b.checksum).is_some_and(|(x, y)| x != y)
}

// 兩側共用一棵索引。同一份報告的多個測試區段可包含相同檔案。
type Files<'a> = BTreeMap<&'a str, BTreeMap<u32, [Option<Hit<'a>>; 2]>>;
fn parse<'a>(text: &'a str, files: &mut Files<'a>, side: usize) -> Result<()> {
    let (mut path, mut pending, mut total) = (None, false, 0usize);
    let mut section: BTreeMap<u32, Option<Hit>> = BTreeMap::new();
    let (mut found, mut covered) = (None, None);
    let mut versions = BTreeMap::new();
    for (i, raw) in text.trim_start_matches('\u{feff}').lines().enumerate() {
        let n = i + 1;
        if raw.trim().is_empty() || raw.trim_start().starts_with('#') {
            continue;
        }
        if raw == "end_of_record" {
            let name = path.take().with_context(|| format!("第 {n} 行缺少 SF"))?;
            let rows = files.entry(name).or_default();
            ensure!(
                found.take().is_none_or(|v| v == section.len()),
                "第 {n} 行，LF 與逐行紀錄不符"
            );
            let mut seen = 0usize;
            for (line, hit) in std::mem::take(&mut section) {
                let hit: Hit = hit.context("缺少執行次數")?;
                seen += usize::from(hit.count > 0);
                merge(&mut rows.entry(line).or_default()[side], hit)?;
            }
            ensure!(
                covered.take().is_none_or(|v| v == seen),
                "第 {n} 行，LH 與逐行紀錄不符"
            );
            continue;
        }
        let (kind, value) = raw
            .split_once(':')
            .with_context(|| format!("第 {n} 行格式錯誤"))?;
        match kind {
            "TN" if path.is_none() && !pending => pending = true,
            "SF" | "KF" if path.is_none() => {
                ensure!(
                    !value.trim().is_empty()
                        && value.len() <= 1536
                        && !value.chars().any(char::is_control),
                    "第 {n} 行來源路徑無效或過長"
                );
                path = Some(value);
                pending = false;
                ensure!(
                    files.len() < 20_000 || files.contains_key(value),
                    "最多比對 20000 份來源檔"
                );
            }
            _ if path.is_none() => bail!("第 {n} 行缺少 SF"),
            "VER" => {
                ensure!(
                    versions
                        .insert(path.unwrap(), value)
                        .is_none_or(|v| v == value),
                    "第 {n} 行，同一報告內檔案版本衝突"
                );
            }
            "DA" => {
                total += 1;
                ensure!(total <= MAX_LINES, "每份報告最多 {MAX_LINES} 筆 DA");
                let mut parts = value.split(',');
                let line = parts
                    .next()
                    .and_then(|v| v.parse::<u32>().ok())
                    .filter(|v| *v > 0)
                    .with_context(|| format!("第 {n} 行的來源行號無效"))?;
                let count = parts
                    .next()
                    .and_then(|v| v.parse::<u64>().ok())
                    .with_context(|| format!("第 {n} 行的執行次數無效"))?;
                let checksum = parts.next();
                ensure!(
                    parts.next().is_none()
                        && checksum.is_none_or(|v| !v.is_empty()
                            && v.len() <= 128
                            && !v.contains(char::is_whitespace)),
                    "第 {n} 行的 DA 格式錯誤"
                );
                merge(
                    section.entry(line).or_default(),
                    Hit {
                        count,
                        checksum,
                        record: n,
                    },
                )?;
            }
            "LF" | "LH" => {
                let field = if kind == "LF" {
                    &mut found
                } else {
                    &mut covered
                };
                ensure!(field.is_none(), "第 {n} 行重複宣告 {kind}");
                *field = Some(
                    value
                        .parse::<usize>()
                        .with_context(|| format!("第 {n} 行 {kind} 無效"))?,
                );
            }
            // 本工具只統計執行行。忽略函式、分支和條件覆蓋紀錄。
            "FN" | "FNL" | "FNA" | "FNDA" | "FNF" | "FNH" | "BRDA" | "BRF" | "BRH" | "MCDC"
            | "MCF" | "MCH" => {}
            _ => bail!("第 {n} 行的紀錄類型或順序無效"),
        }
    }
    ensure!(
        path.is_none() && !pending,
        "報告不完整，請核對 SF 及 end_of_record"
    );
    ensure!(total > 0, "報告缺少 DA 逐行紀錄");
    Ok(())
}

#[derive(Default)]
struct Stats {
    total: u32,
    covered: u32,
    old: u32,
    old_covered: u32,
    regressed: u32,
    gained: u32,
    new_uncovered: u32,
    added: u32,
    missing: u32,
    changed: u32,
}
fn percent(covered: u32, total: u32) -> Option<f64> {
    (total > 0).then(|| {
        ((u64::from(covered) * 10000 + u64::from(total) / 2) / u64::from(total)) as f64 / 100.
    })
}
impl Stats {
    fn add(&mut self, [old, new]: [Option<Hit>; 2], comparing: bool) -> &'static str {
        self.total += u32::from(new.is_some());
        self.covered += u32::from(new.is_some_and(|v| v.count > 0));
        self.old += u32::from(old.is_some());
        self.old_covered += u32::from(old.is_some_and(|v| v.count > 0));
        match (old, new) {
            _ if !comparing => "uncompared",
            (Some(a), Some(b)) if different(a, b) => {
                self.changed += 1;
                "changed"
            }
            (Some(a), Some(b)) if a.count > 0 && b.count == 0 => {
                self.regressed += 1;
                "regressed"
            }
            (Some(a), Some(b)) if a.count == 0 && b.count > 0 => {
                self.gained += 1;
                "gained"
            }
            (None, Some(b)) => {
                self.added += 1;
                if b.count == 0 {
                    self.new_uncovered += 1;
                    "new_uncovered"
                } else {
                    "added"
                }
            }
            (Some(_), None) => {
                self.missing += 1;
                "missing"
            }
            _ => "unchanged",
        }
    }
    fn value(&self, comparing: bool) -> Value {
        json!({"total":self.total,"covered":self.covered,"uncovered":self.total-self.covered,
            "percent":percent(self.covered,self.total),"baseline_total":comparing.then_some(self.old),
            "baseline_covered":comparing.then_some(self.old_covered),"baseline_percent":percent(self.old_covered,self.old),
            "regressed":self.regressed,"gained":self.gained,"new_uncovered":self.new_uncovered,
            "added":self.added,"missing":self.missing,"changed":self.changed})
    }
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    report(trace_cli::request(raw)?)
}
fn report(req: Request) -> Result<Value> {
    let offset = req.offset;
    let limit = req.limit.unwrap_or(12);
    let minimum = req.minimum.unwrap_or(80);
    let filter = req.filter.as_deref().unwrap_or("all");
    let view = req.view.as_deref().unwrap_or("files");
    let query = req.query.as_deref().unwrap_or("").trim().to_lowercase();
    ensure!(
        query.len() <= 1536
            && req
                .file
                .as_ref()
                .is_none_or(|s| !s.is_empty() && s.len() <= 1536),
        "請核對來源路徑或搜尋文字"
    );
    ensure!(
        (1..=30).contains(&limit) && minimum <= 100,
        "每頁限 1 到 30 筆，最低覆蓋率為 0 到 100 的整數"
    );
    ensure!(matches!(view, "files" | "lines"), "檢視須為 files 或 lines");
    let comparing = req.baseline.is_some();
    match filter {
        "all" | "uncovered" => {}
        "regressed" | "gained" | "new_uncovered" | "missing" | "changed" => {
            ensure!(comparing, "此篩選需要基準報告")
        }
        _ => bail!("未知的篩選條件"),
    }
    let mut files = Files::new();
    parse(&req.current, &mut files, 1).map_err(|e| anyhow::anyhow!("本次報告，{e}"))?;
    if let Some(before) = &req.baseline {
        parse(before, &mut files, 0).map_err(|e| anyhow::anyhow!("基準報告，{e}"))?;
    }
    let mut summary = Stats::default();
    let (mut count, mut matched, mut remaining) = (0usize, 0usize, 10800usize);
    let mut items = Vec::new();
    // 只序列化本頁。明細再長亦會繼續走訪，確保摘要與退出狀態涵蓋全部資料。
    let mut push = |make: &dyn Fn() -> Value| -> Result<()> {
        matched += 1;
        if matched <= offset || items.len() >= limit || remaining == 0 {
            return Ok(());
        }
        let row = make();
        if let Some(size) = crate::tool_result::bounded_json_size(&row, remaining) {
            remaining = remaining.saturating_sub(size + 1);
            items.push(row);
        } else {
            ensure!(!items.is_empty(), "單筆結果過長");
            remaining = 0;
        }
        Ok(())
    };
    for (path, lines) in files {
        let include = req.file.as_deref().is_none_or(|s| s == path)
            && (query.is_empty() || path.to_lowercase().contains(&query));
        let mut file = Stats::default();
        let mut found = false;
        for (line, pair) in lines {
            let [old, new] = pair;
            let change = summary.add(pair, comparing);
            file.add(pair, comparing);
            if !include
                || !(filter == "all"
                    || filter == change
                    || filter == "uncovered" && new.is_some_and(|v| v.count == 0))
            {
                continue;
            }
            found = true;
            if view == "lines" {
                push(&|| {
                    json!({"path":path,"line":line,"change":change,
                    "hits":new.map(|h|h.count.to_string()),"before_hits":old.map(|h|h.count.to_string()),
                    "record_line":new.map(|h|h.record),"before_record_line":old.map(|h|h.record)})
                })?;
            }
        }
        count += usize::from(file.total > 0);
        if found && view == "files" {
            push(&|| {
                let mut row = file.value(comparing);
                row["path"] = json!(path);
                row
            })?;
        }
    }
    ensure!(offset <= matched, "起始索引超過篩選結果");
    let end = offset + items.len();
    let mut result = summary.value(comparing);
    result["files"] = json!(count);
    result["minimum"] = json!(minimum);
    result["below"] = json!(summary.covered * 100 < summary.total * minimum);
    Ok(
        json!({"summary":result,"filter":filter,"view":view,"offset":offset,"matched":matched,
        "next_offset":(end<matched).then_some(end),"items":items}),
    )
}

pub(crate) fn cli(args: &[String]) -> Result<()> {
    trace_cli::run(
        args,
        USAGE,
        HELP,
        &[
            ("--view", Kind::Text),
            ("--file", Kind::Text),
            ("--minimum", Kind::Number),
        ],
        &[
            ("below", "below", false),
            ("regression", "regressed", true),
            ("new-uncovered", "new_uncovered", true),
            ("missing", "missing", true),
        ],
        report,
    )
}
