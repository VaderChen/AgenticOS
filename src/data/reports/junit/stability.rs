//! 跨輪對齊 JUnit 案例。只留實際出現過的結果，輸出當頁時才填補缺測欄。
use super::{
    Key, parse,
    trace_cli::{self, Kind},
};
use anyhow::{Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{cmp::Reverse, collections::BTreeMap};

pub(crate) const ID: &str = "development.test-stability";
pub(crate) const HELP: &str = r#"分析多輪 JUnit XML 測試穩定度。request 是 JSON 字串，runs 依舊到新放入 2 至 16 份 XML 文字，不讀檔。filter 為 all、unstable（有效結果至少來回切換兩次）、streak（最近連敗至少兩輪）、failed、regressed、recovered、missing、skipped 或 insufficient（有效結果少於兩次）。query 搜尋套件、類別、案例。offset 從 0 起，limit 為 1 至 30，依 next_offset 續查。summary 為全體統計，history 逐輪列出狀態。略過及缺少不計入失敗率。比較前確認各輪的版本及環境，結果變化不代表已知原因。上限 64 KiB。"#;
const USAGE: &str = "agenticos --test-stability [JSON|-] [--fail-on unstable|failure|streak|regression|missing]\nagenticos --test-stability --run 最早.xml --run 本次.xml [--run 更新.xml ...] [--filter 篩選] [--query 文字] [--offset 起點] [--limit 筆數] [--fail-on 條件]";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    runs: Vec<String>,
    filter: Option<String>,
    query: Option<String>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

#[derive(Default, Serialize)]
struct Counts {
    passed: usize,
    failed: usize,
    errors: usize,
    skipped: usize,
    missing: usize,
}
struct Observation {
    run: usize,
    state: &'static str,
    ms: Option<u64>,
    line: usize,
}

#[derive(Default)]
struct Record {
    samples: Vec<Observation>,
    passed: usize,
    failed: usize,
    switches: usize,
    streak: usize,
    last_failure: Option<bool>,
}
impl Record {
    fn append(&mut self, run: usize, case: super::Case, counts: &mut Counts) {
        if self.samples.last().is_none_or(|s| s.run + 1 != run) || !case.failed() {
            self.streak = 0;
        }
        if case.status == "skipped" {
            counts.skipped += 1;
        } else {
            let failed = case.failed();
            // 僅切換次數跨越缺測及略過，連敗和最近兩輪比較必須實際相鄰。
            if self
                .last_failure
                .replace(failed)
                .is_some_and(|v| v != failed)
            {
                self.switches += 1;
            }
            if failed {
                self.failed += 1;
                self.streak += 1;
                counts.failed += 1;
                counts.errors += usize::from(case.status == "error");
            } else {
                self.passed += 1;
                counts.passed += 1;
            }
        }
        self.samples.push(Observation {
            run,
            state: case.status,
            ms: case.ms,
            line: case.line,
        });
    }

    fn item(&self, key: &Key, occurrence: usize, n: usize) -> Value {
        let mut history = vec!["missing"; n];
        let mut times = vec![None; n];
        let mut lines = vec![None; n];
        for s in &self.samples {
            history[s.run] = s.state;
            times[s.run] = s.ms;
            lines[s.run] = Some(s.line);
        }
        let tested = self.passed + self.failed;
        json!({"suite":key.path,"class":key.class,"name":key.name,"occurrence":occurrence,
            "history":history,"duration_ms":times,"lines":lines,
            "passed":self.passed,"failed":self.failed,"executed":tested,
            "failure_rate_bps":(tested>0).then(||(self.failed*10000+tested/2)/tested),
            "switches":self.switches,"streak":self.streak,"unstable":self.switches>=2})
    }
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    report(trace_cli::request(raw)?)
}
pub(crate) fn cli(args: &[String]) -> Result<()> {
    trace_cli::run(
        args,
        USAGE,
        HELP,
        &[("--run", Kind::Series)],
        &[
            ("failure", "failed", false),
            ("regression", "regressed", false),
            ("streak", "streak", false),
            ("unstable", "unstable", false),
            ("missing", "missing", false),
        ],
        report,
    )
}

fn report(request: Request) -> Result<Value> {
    let Request {
        runs,
        query,
        filter,
        offset,
        limit,
    } = request;
    let n = runs.len();
    let filter = filter.as_deref().unwrap_or("all");
    let query = query.unwrap_or_default().trim().to_lowercase();
    let limit = limit.unwrap_or(12);
    ensure!((2..=16).contains(&n), "請依時間順序提供 2 至 16 輪報告");
    ensure!(
        matches!(
            filter,
            "all"
                | "unstable"
                | "streak"
                | "failed"
                | "regressed"
                | "recovered"
                | "missing"
                | "skipped"
                | "insufficient"
        ),
        "未知的篩選條件"
    );
    ensure!(
        (1..=30).contains(&limit) && query.len() <= 512,
        "每頁限 1 至 30 筆，搜尋文字最多 512 位元組"
    );
    let mut records = BTreeMap::<(Key, usize), Record>::new();
    let mut by_run = Vec::with_capacity(n);
    let (mut samples, mut names) = (0, 0);
    for (i, xml) in runs.into_iter().enumerate() {
        let cases = parse(&xml, false).map_err(|e| anyhow::anyhow!("第 {} 輪，{e}", i + 1))?;
        samples += cases.len();
        ensure!(samples <= 120_000, "合計超過 120,000 筆案例");
        let mut counts = Counts::default();
        for ((key, ordinal), case) in cases {
            names +=
                key.path.iter().map(String::len).sum::<usize>() + key.name.len() + key.class.len();
            ensure!(names <= 32 * 1024 * 1024, "展開的案例名稱合計超過 32 MiB");
            records
                .entry((key, ordinal))
                .or_default()
                .append(i, case, &mut counts);
        }
        by_run.push(counts);
    }
    let total = records.len();
    ensure!(total > 0, "報告中沒有測試案例");
    for c in &mut by_run {
        c.missing = total - c.passed - c.failed - c.skipped;
    }
    let latest = &by_run[n - 1];
    let (mut unstable, mut streak, mut regressed, mut recovered, mut insufficient) =
        (0, 0, 0, 0, 0);
    let mut selected = Vec::new();
    for (key, r) in &mut records {
        let last = r.samples.last().unwrap();
        let missing = last.run != n - 1;
        if missing {
            r.streak = 0;
        }
        let previous = r
            .samples
            .iter()
            .rev()
            .nth(1)
            .filter(|s| s.run == n - 2)
            .map(|s| s.state);
        let new_failure = r.streak > 0 && previous == Some("passed");
        let recovery =
            !missing && last.state == "passed" && matches!(previous, Some("failed" | "error"));
        let few = r.failed + r.passed < 2;
        if r.switches >= 2 {
            unstable += 1;
        }
        if r.streak >= 2 {
            streak += 1;
        }
        if new_failure {
            regressed += 1;
        }
        if recovery {
            recovered += 1;
        }
        if few {
            insufficient += 1;
        }
        let show = match filter {
            "unstable" => r.switches >= 2,
            "streak" => r.streak >= 2,
            "failed" => r.streak > 0,
            "regressed" => new_failure,
            "recovered" => recovery,
            "skipped" => !missing && last.state == "skipped",
            "missing" => missing,
            "insufficient" => few,
            _ => true,
        };
        let k = &key.0;
        if show
            && (query.is_empty()
                || k.path
                    .iter()
                    .chain([&k.class, &k.name])
                    .any(|s| s.to_lowercase().contains(&query)))
        {
            selected.push((key, r));
        }
    }
    // 保留同分時原有的套件、類別、案例名與出現次序，翻頁穩定。
    selected.sort_by_key(|(_, r)| {
        Reverse((
            r.switches >= 2,
            r.streak > 0,
            r.switches,
            r.streak,
            r.failed,
        ))
    });
    let matched = selected.len();
    ensure!(offset <= matched, "起始索引超過篩選結果");
    let mut items = Vec::new();
    let mut remaining = 9000usize;
    for ((key, occurrence), row) in selected.into_iter().skip(offset).take(limit) {
        let item = row.item(key, *occurrence, n);
        let Some(size) = crate::tool_result::bounded_json_size(&item, remaining) else {
            ensure!(!items.is_empty(), "單筆案例輸出過長");
            break;
        };
        remaining = remaining.saturating_sub(size + 1);
        items.push(item);
    }
    let end = offset + items.len();
    Ok(
        json!({"summary":{"total":total,"runs":n,"passed":latest.passed,"failed":latest.failed,"errors":latest.errors,
        "skipped":latest.skipped,"missing":latest.missing,"unstable":unstable,"streak":streak,"regressed":regressed,
        "recovered":recovered,"insufficient":insufficient},"by_run":by_run,"filter":filter,"matched":matched,
        "offset":offset,"next_offset":(end<matched).then_some(end),"items":items}),
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn analyze(sequence: &str) -> Value {
        let runs: Vec<_> = sequence
            .chars()
            .map(|ch| {
                let body = match ch {
                    'F' => "<failure/>",
                    'P' => "",
                    'S' => "<skipped/>",
                    'E' => "<error/>",
                    '-' => return "<testsuite/>".into(),
                    _ => unreachable!(),
                };
                format!("<testsuite><testcase name='A'>{body}</testcase></testsuite>")
            })
            .collect();
        calculate(&json!({"runs":runs}).to_string()).unwrap()
    }

    #[test]
    fn gaps_break_streaks_but_are_not_results() {
        for gap in ['S', '-'] {
            let r = analyze(&format!("PFE{gap}P"));
            assert_eq!(r["summary"]["recovered"], 0);
            let item = &r["items"][0];
            assert_eq!(item["executed"], 4);
            assert_eq!(item["switches"], 2);
            assert_eq!(item["streak"], 0);
            assert_eq!(item["unstable"], true);
            assert_eq!(item["failure_rate_bps"], 5000);
            assert_eq!(analyze(&format!("FF{gap}F"))["items"][0]["streak"], 1);
            assert_eq!(analyze(&format!("FF{gap}"))["items"][0]["streak"], 0);
        }
        let r = analyze("-S-");
        assert_eq!(r["summary"]["insufficient"], 1);
        assert!(r["items"][0]["failure_rate_bps"].is_null());
    }

    #[test]
    fn single_change_and_error_are_distinct() {
        let r = analyze("PFE");
        assert_eq!(r["summary"]["streak"], 1);
        assert_eq!(r["items"][0]["streak"], 2);
        assert_eq!(r["summary"]["errors"], 1);
        assert_eq!(r["summary"]["failed"], 1);
        assert_eq!(r["summary"]["unstable"], 0);
        assert_eq!(r["items"][0]["switches"], 1);
        assert_eq!(r["items"][0]["failure_rate_bps"], 6667);
        assert_eq!(analyze("PPF")["summary"]["regressed"], 1);
        assert_eq!(analyze("EEP")["summary"]["recovered"], 1);
    }

    #[test]
    fn error_identifies_only_run_and_position() {
        let e=calculate(r#"{"runs":["<testsuite/>","<testsuite><testcase name='不可回傳' time='x'/></testsuite>"]}"#).unwrap_err().to_string();
        assert!(e.contains("第 2 輪") && e.contains("第 1 行") && !e.contains("不可回傳"));
    }
}
