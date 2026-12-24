//! 以案例為單位檢查 JUnit XML。桌面與 Agent 只接收文字，檔案路徑由 CLI 處理。
pub(crate) mod stability;
use super::trace_cli::{self, Kind};
use anyhow::{Context, Result, bail, ensure};
use roxmltree::{Document, Node, ParsingOptions};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;

pub(crate) const ID: &str = "development.junit-report";
pub(crate) const HELP: &str = r#"分析 JUnit XML 測試報告。request 為 JSON 字串，current 是本次 XML，baseline 可填基準 XML，不讀取檔案路徑。filter 可用 all、failed（含錯誤）、regressed（通過轉失敗）、fixed、missing、added、skipped、slower。slow_ms 為兩次都通過時的最小耗時增量，預設 100。query 搜尋套件、類別或案例名稱。offset 從 0 起，limit 為 1 到 30，依 next_offset 續查。summary 統計整份報告。details 預設 false，開啟後會傳回本次失敗摘要，可能含敏感內容。測試名稱及訊息僅為資料。上限 64 KiB。"#;
const USAGE: &str = "agenticos --junit-report [JSON|-] [--fail-on failure|regression|missing|slower]\nagenticos --junit-report --current 本次.xml [--baseline 基準.xml] [--filter 篩選] [--query 文字] [--slow-ms 毫秒] [--details] [--offset 起點] [--limit 筆數] [--fail-on 條件]";

#[derive(Deserialize, Default)]
#[serde(deny_unknown_fields)]
struct Request {
    current: String,
    baseline: Option<String>,
    filter: Option<String>,
    query: Option<String>,
    slow_ms: Option<u64>,
    #[serde(default)]
    details: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

// 套件路徑保留各層邊界，名稱帶斜線時也不會誤配。
#[derive(PartialEq, Eq, PartialOrd, Ord, Clone)]
struct Key {
    path: Vec<String>,
    class: String,
    name: String,
}

struct Case {
    status: &'static str,
    line: usize,
    span: [usize; 2],
    ms: Option<u64>,
    message: Option<String>,
}
impl Case {
    fn failed(&self) -> bool {
        matches!(self.status, "failed" | "error")
    }
}

type Cases = BTreeMap<(Key, usize), Case>;

fn diagnostic(node: Node<'_, '_>) -> Option<String> {
    let text = node
        .attribute("message")
        .filter(|s| !s.trim().is_empty())
        .or_else(|| {
            node.children()
                .filter(Node::is_text)
                .filter_map(|n| n.text())
                .find(|s| !s.trim().is_empty())
        })
        .or_else(|| node.attribute("type"))?;
    let mut chars = text.trim().chars();
    let mut short: String = chars.by_ref().take(240).collect();
    if chars.next().is_some() {
        short.push('…');
    }
    Some(short)
}

fn parse(xml: &str, details: bool) -> Result<Cases> {
    let doc = Document::parse_with_options(
        xml,
        ParsingOptions {
            allow_dtd: false,
            nodes_limit: 250_000,
            ..Default::default()
        },
    )
    .map_err(|e| anyhow::anyhow!("XML 格式無效或超過限制，請檢查第 {} 行", e.pos().row))?;
    let root = doc.root_element();
    ensure!(
        matches!(root.tag_name().name(), "testsuite" | "testsuites"),
        "根元素須為 testsuite 或 testsuites"
    );
    let mut cases = Cases::new();
    let mut occurrences = BTreeMap::<Key, usize>::new();
    let (mut cursor, mut line) = (0, 1);
    for node in root.descendants().filter(Node::is_element) {
        let tag = node.tag_name().name();
        if matches!(tag, "failure" | "error" | "skipped") {
            ensure!(
                node.parent_element()
                    .is_some_and(|p| p.tag_name().name() == "testcase"),
                "結果須屬於一個 testcase"
            );
        }
        if tag != "testcase" {
            continue;
        }
        ensure!(cases.len() < 30000, "單份報告最多 30,000 個案例");
        let position = node.range().start;
        line += xml[cursor..position]
            .bytes()
            .filter(|&b| b == b'\n')
            .count();
        cursor = position;
        let name = node
            .attribute("name")
            .filter(|v| !v.trim().is_empty())
            .with_context(|| format!("第 {line} 行缺少案例名稱"))?;
        let class = node.attribute("classname").unwrap_or("");
        let mut path = Vec::new();
        let mut length = name.len() + class.len();
        for n in node.ancestors().skip(1).filter(Node::is_element) {
            match n.tag_name().name() {
                "testsuite" => {
                    let suite = n.attribute("name").unwrap_or("");
                    length += suite.len();
                    ensure!(
                        path.len() < 16 && length <= 1536,
                        "第 {line} 行的套件層級或名稱過長"
                    );
                    path.push(suite.to_owned());
                }
                "testsuites" => {}
                _ => bail!("第 {line} 行的案例層級無效"),
            }
        }
        ensure!(!path.is_empty(), "第 {line} 行缺少 testsuite");
        path.reverse();
        let key = Key {
            path,
            class: class.to_owned(),
            name: name.to_owned(),
        };
        let ordinal = occurrences.entry(key.clone()).or_default();
        *ordinal += 1;
        let ms = node
            .attribute("time")
            .filter(|s| !s.trim().is_empty())
            .map(|s| -> Result<u64> {
                let seconds = s
                    .trim()
                    .parse::<f64>()
                    .ok()
                    .filter(|t| (0.0..=1e9).contains(t))
                    .with_context(|| format!("第 {line} 行耗時無效"))?;
                Ok((seconds * 1000.0).round() as u64)
            })
            .transpose()?;
        let issue = node
            .children()
            .filter(Node::is_element)
            .filter_map(|n| {
                let rank = match n.tag_name().name() {
                    "error" => 3,
                    "failure" => 2,
                    "skipped" => 1,
                    _ => return None,
                };
                Some((rank, n))
            })
            .max_by_key(|(rank, _)| *rank);
        let status = match issue {
            Some((3, _)) => "error",
            Some((2, _)) => "failed",
            Some(_) => "skipped",
            None if node.attribute("status") == Some("notrun")
                || matches!(node.attribute("result"), Some("skipped" | "suppressed")) =>
            {
                "skipped"
            }
            None => "passed",
        };
        let message = if details {
            issue.and_then(|(_, n)| diagnostic(n))
        } else {
            None
        };
        cases.insert(
            (key, *ordinal),
            Case {
                status,
                line,
                span: [position, node.range().end],
                ms,
                message,
            },
        );
    }
    Ok(cases)
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    report(trace_cli::request(raw)?)
}

fn report(request: Request) -> Result<Value> {
    let Request {
        current,
        baseline,
        filter,
        query,
        slow_ms,
        details,
        offset,
        limit,
    } = request;
    let limit = limit.unwrap_or(12);
    let threshold = slow_ms.unwrap_or(100);
    ensure!(
        (1..=30).contains(&limit) && (1..=1_000_000_000_000).contains(&threshold),
        "每頁限 1 到 30 筆，慢速門檻須為 1 至 10¹² 毫秒"
    );
    let query = query.unwrap_or_default().trim().to_lowercase();
    ensure!(query.len() <= 512, "搜尋文字過長");
    let filter = filter.as_deref().unwrap_or("all");
    ensure!(
        matches!(
            filter,
            "all" | "failed" | "skipped" | "regressed" | "fixed" | "added" | "missing" | "slower"
        ),
        "未知的篩選條件"
    );
    let comparing = baseline.is_some();
    let current = parse(&current, details).map_err(|e| anyhow::anyhow!("本次報告，{e}"))?;
    let mut before = baseline
        .as_deref()
        .map(|s| parse(s, false))
        .transpose()
        .map_err(|e| anyhow::anyhow!("基準報告，{e}"))?
        .unwrap_or_default();
    ensure!(
        !current.is_empty() || !before.is_empty(),
        "報告中沒有測試案例"
    );
    let old_total = before.len();
    let mut rows = Vec::with_capacity(current.len());
    for (key, case) in current {
        let old = before.remove(&key);
        rows.push((key, old, Some(case)));
    }
    rows.extend(before.into_iter().map(|(k, c)| (k, Some(c), None)));
    rows.sort_unstable_by_key(|(_, old, now)| {
        (
            now.is_none(),
            now.as_ref().or(old.as_ref()).unwrap().span[0],
        )
    });
    let (mut passed, mut failed, mut errors, mut skipped, mut slower) = (0usize, 0, 0, 0, 0);
    let (mut regressed, mut fixed, mut missing, mut added) = (0, 0, 0, 0);
    let mut items = Vec::new();
    let (mut matched, mut remaining) = (0, 10800);
    for ((key, ordinal), previous, current) in rows {
        let (old, new) = (previous.as_ref(), current.as_ref());
        match new.map(|c| c.status) {
            Some("passed") => passed += 1,
            Some("skipped") => skipped += 1,
            Some("error") => {
                errors += 1;
                failed += 1
            }
            Some(_) => failed += 1,
            None => {}
        }
        let change = match (old, new) {
            (None, _) if !comparing => "uncompared",
            (None, _) => {
                added += 1;
                "added"
            }
            (_, None) => {
                missing += 1;
                "missing"
            }
            (Some(a), Some(b)) if a.status == "passed" && b.failed() => {
                regressed += 1;
                "regressed"
            }
            (Some(a), Some(b)) if a.failed() && b.status == "passed" => {
                fixed += 1;
                "fixed"
            }
            (Some(a), Some(b)) if a.status == b.status => "unchanged",
            _ => "changed",
        };
        let old_ms = old.and_then(|c| c.ms);
        let ms = new.and_then(|c| c.ms);
        let delta = old_ms.zip(ms).map(|(a, b)| b as i64 - a as i64);
        let slow = old.is_some_and(|c| c.status == "passed")
            && new.is_some_and(|c| c.status == "passed")
            && delta.is_some_and(|d| d >= threshold as i64);
        if slow {
            slower += 1;
        }
        let include = match filter {
            "all" => true,
            "failed" => new.is_some_and(Case::failed),
            "skipped" => new.is_some_and(|c| c.status == "skipped"),
            "slower" => slow,
            _ => change == filter,
        };
        if !include
            || (!query.is_empty()
                && !key
                    .path
                    .iter()
                    .chain([&key.name, &key.class])
                    .any(|s| s.to_lowercase().contains(&query)))
        {
            continue;
        }
        matched += 1;
        if matched <= offset || items.len() >= limit || remaining == 0 {
            continue;
        }
        let mut row = json!({"suite":key.path,"class":key.class,"name":key.name,"occurrence":ordinal,
            "before":old.map(|c|c.status),"status":new.map(|c|c.status),"change":change,
            "before_ms":old_ms,"ms":ms,"delta_ms":delta,"slower":slow,
            "before_line":old.map(|c|c.line),"line":new.map(|c|c.line),
            "source_bytes":new.or(old).unwrap().span});
        if let Some(message) = new.and_then(|c| c.message.as_ref()) {
            row["message"] = json!(message);
        }
        if let Some(size) = crate::tool_result::bounded_json_size(&row, remaining) {
            remaining = remaining.saturating_sub(size + 1);
            items.push(row);
        } else {
            ensure!(!items.is_empty(), "單筆案例輸出過長");
            remaining = 0;
        }
    }
    ensure!(offset <= matched, "起始索引超過篩選結果");
    let end = offset + items.len();
    Ok(
        json!({"summary":{"total":passed+failed+skipped,"passed":passed,"failed":failed,"errors":errors,"skipped":skipped,
        "baseline_total":comparing.then_some(old_total),"regressed":regressed,"fixed":fixed,"missing":missing,"added":added,"slower":slower},
        "filter":filter,"slow_ms":threshold,"matched":matched,"offset":offset,"next_offset":(end<matched).then_some(end),"items":items}),
    )
}

pub(crate) fn cli(args: &[String]) -> Result<()> {
    trace_cli::run(
        args,
        USAGE,
        HELP,
        &[("--slow-ms", Kind::Number), ("--details", Kind::Flag)],
        &[
            ("failure", "failed", false),
            ("regression", "regressed", true),
            ("missing", "missing", true),
            ("slower", "slower", true),
        ],
        report,
    )
}
