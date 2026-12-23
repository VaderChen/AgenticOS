use crate::{
    agent::utf8_prefix_len,
    store::{GuestOutcome, Observation},
    tool_outcome::ToolOutcome,
    wire::Wire,
};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{borrow::Cow, io, ops::Range, str::FromStr};

mod condition;
pub(crate) use condition::CheckOperator;
use condition::Condition;
mod field_page;
pub(crate) use field_page::{field_page,json_page};
pub mod profile;
mod compare;
pub(crate) use compare::{COMPARISON_ROWS, compare, compare_records, record_keys, suggest_record_keys};

pub(crate) fn visible_name(record: &Observation) -> &str {
    const NAME_BYTES: usize = 64;
    let name = &record.name;
    if name.len() <= NAME_BYTES
        && name
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_.-".contains(&c))
    {
        name
    } else {
        ""
    }
}

#[derive(Default, Serialize)]
struct Counts {
    total: usize,
    status_counts: std::collections::BTreeMap<&'static str, usize>,
    timed: usize,
    duration_sum_ms: u64,
    max_duration_ms: Option<u32>,
}

impl Counts {
    fn add(&mut self, status: &'static str, duration: Option<u32>) {
        self.total += 1;
        *self.status_counts.entry(status).or_default() += 1;
        if let Some(ms) = duration {
            self.timed += 1;
            self.duration_sum_ms += u64::from(ms);
            self.max_duration_ms = self.max_duration_ms.max(Some(ms));
        }
    }
}

// 依紀錄由新到舊掃描，只保留數值。非數值欄位不轉型，亦不回傳原文。
#[derive(Default, Serialize)]
pub(crate) struct FieldStats {
    count: usize,
    non_numeric: usize,
    min: Option<serde_json::Number>,
    max: Option<serde_json::Number>,
    newest: Option<serde_json::Number>,
    oldest: Option<serde_json::Number>,
    mean: Option<f64>,
}

impl FieldStats {
    // 一般資料列未必按時間排序，避免把首尾值標成最新或最舊。
    pub(crate) fn summary(&self) -> Value {
        json!({"count":self.count,"non_numeric":self.non_numeric,
               "min":self.min,"max":self.max,"mean":self.mean})
    }

    pub(crate) fn add(&mut self, value: Value) -> Result<()> {
        let Value::Number(number) = value else {
            self.non_numeric += 1;
            return Ok(());
        };
        let x = number.as_f64().context("欄位數值超出統計範圍")?;
        // 避免將無法精確轉換的大整數當成相鄰的另一個值。
        if let Some(i) = number.as_i64().map(i128::from).or_else(|| number.as_u64().map(i128::from)) {
            ensure!(x as i128 == i, "欄位整數精度超出統計範圍，請逐筆讀取");
        }
        self.count += 1;
        if self.min.as_ref().is_none_or(|v| number.as_f64() < v.as_f64()) {
            self.min = Some(number.clone());
        }
        if self.max.as_ref().is_none_or(|v| number.as_f64() > v.as_f64()) {
            self.max = Some(number.clone());
        }
        self.newest.get_or_insert_with(|| number.clone());
        self.oldest = Some(number);
        let n = self.count as f64;
        self.mean = Some(match self.mean {
            None => x,
            Some(m) if x.is_sign_positive() == m.is_sign_positive() => m + (x - m) / n,
            Some(m) => m * ((n - 1.0) / n) + x / n,
        });
        Ok(())
    }
}

// 僅彙總可見工具名稱及計時，不保留參數、結果或檔案位置。
#[derive(Default)]
pub(crate) struct HistorySummary<'a> {
    all: Counts,
    tools: std::collections::BTreeMap<(Option<&'a str>, &'a str), Counts>,
}

impl<'a> HistorySummary<'a> {
    pub(crate) fn add(&mut self, record: &'a Observation, status: &'static str) {
        let key = (record.namespace(), visible_name(record));
        let duration = record.duration_ms;
        self.all.add(status, duration);
        self.tools.entry(key).or_default().add(status, duration);
    }

    // 桌面只需要全範圍計數，省去排名排序與 JSON 序列化。
    pub(crate) fn desktop_line(&self) -> String {
        let counts = &self.all;
        let count = |state: ToolOutcome| counts.status_counts.get(state.status()).copied().unwrap_or(0);
        format!(
            "k\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n",
            count(ToolOutcome::Returned),
            count(ToolOutcome::Verified),
            count(ToolOutcome::Failed),
            count(ToolOutcome::NotDispatched),
            count(ToolOutcome::Unknown),
            self.tools.len(),
            counts.timed,
            counts.duration_sum_ms,
            counts.max_duration_ms.unwrap_or(0),
        )
    }

    pub(crate) fn finish(self) -> Value {
        let mut tools: Vec<_> = self.tools.into_iter().collect();
        // 同筆數沿用命名空間和工具名稱的字典順序。
        tools.sort_by_key(|(_, counts)| std::cmp::Reverse(counts.total));
        let mut result = json!(self.all);
        result["tool_count"] = json!(tools.len());
        result["top_tools"] = Value::Array(tools.into_iter().take(12).map(|((ns, name), counts)| {
            let mut row = json!(counts);
            row["namespace"] = json!(ns);
            row["name"] = json!(name);
            row
        }).collect());
        result
    }
}

const QUERY_BYTES: usize = 256;
const MATCHES_PER_PAGE: usize = 4;
const SIDE_BYTES: usize = 48;
const FIELD_POINTER_BYTES: usize = 256;
const FIELD_INPUT_BYTES: usize = 2 * 1024 * 1024;
pub(crate) const FIELD_VALUE_BYTES: usize = 1536;
const HISTORY_FIELD_VALUE_BYTES: usize = 256;
const TARGET_VALUE_BYTES: usize = 512;

#[derive(Serialize)]
#[serde(untagged)]
pub(crate) enum RequestedTarget<'a> {
    File { path: Cow<'a, str> },
    App { app_id: Cow<'a, str> },
}

// 從既有呼叫紀錄取得定位資訊。檔案內容、輸入文字及金庫參數留在原紀錄。
pub(crate) fn requested_target(record: &Observation) -> Option<RequestedTarget<'_>> {
    #[derive(Deserialize)]
    struct Parameters<'a> {
        #[serde(borrow)]
        path: Option<Cow<'a, str>>,
        #[serde(borrow)]
        id: Option<Cow<'a, str>>,
    }

    if record.result_is_private() {
        return None;
    }
    let (namespace, arguments) = record.arguments.split_once(' ')?;
    let tool = record.name.as_str();
    let file_tool = match namespace {
        "system" => matches!(tool, "write" | "mkdir" | "rm" | "stat" | "cat" | "ls" | "crc32" | "file_search"),
        "cli" => crate::tool_outcome::local_file_inspection(tool)
            || matches!(tool, "host_file_present" | "host_file_open_at" | "host_file_open_info"),
        _ => false,
    };
    if file_tool {
        let path = serde_json::from_str::<Parameters<'_>>(arguments).ok()?.path?;
        let valid = !path.is_empty() && path.len() <= TARGET_VALUE_BYTES
            && (namespace != "system" || path.starts_with('/'))
            && !path.chars().any(|c| c.is_control()
                || matches!(c, '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}'));
        return valid.then_some(RequestedTarget::File { path });
    }
    if namespace == "desktop" && matches!(tool, "install_app" | "uninstall_app" | "build_native_app") {
        let app_id = serde_json::from_str::<Parameters<'_>>(arguments).ok()?.id?;
        return crate::apps::valid_id(&app_id).then_some(RequestedTarget::App { app_id });
    }
    None
}

#[derive(Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub(crate) enum FieldSource {
    Result,
    Stdout,
}

impl FieldSource {
    pub(crate) const NAMES: [&'static str; 2] = ["result", "stdout"];
}

impl FromStr for FieldSource {
    type Err = anyhow::Error;

    fn from_str(value: &str) -> Result<Self> {
        match value {
            "result" => Ok(Self::Result),
            "stdout" => Ok(Self::Stdout),
            _ => anyhow::bail!("結果來源須為 result 或 stdout"),
        }
    }
}

pub(crate) fn validate_pointer(pointer: &str) -> Result<()> {
    ensure!(
        pointer.len() <= FIELD_POINTER_BYTES && (pointer.is_empty() || pointer.starts_with('/')),
        "JSON Pointer 須為空字串或以 / 開頭，最多 {FIELD_POINTER_BYTES} 位元組"
    );
    ensure!(
        pointer
            .match_indices('~')
            .all(|(index, _)| { matches!(pointer.as_bytes().get(index + 1), Some(b'0' | b'1')) }),
        "JSON Pointer 的 ~ 後須接 0 或 1"
    );
    Ok(())
}

struct SizeLimit(usize);

/// 計算緊湊 JSON 位元組數，超限即停止，避免建立整份字串副本。
pub(crate) fn bounded_json_size<T: Serialize + ?Sized>(value: &T, limit: usize) -> Option<usize> {
    let mut remaining = SizeLimit(limit);
    serde_json::to_writer(&mut remaining, value).ok()?;
    Some(limit - remaining.0)
}

impl io::Write for SizeLimit {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        self.0 = self
            .0
            .checked_sub(bytes.len())
            .ok_or(io::ErrorKind::WriteZero)?;
        Ok(bytes.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

pub(crate) fn field_document(result: &str, source: FieldSource) -> Result<Value> {
    ensure!(
        result.len() <= FIELD_INPUT_BYTES,
        "工具結果過大，請分段查閱原文"
    );
    match source {
        FieldSource::Result => {
            serde_json::from_str(result).context("工具結果沒有有效的 JSON")
        }
        FieldSource::Stdout => {
            #[derive(Deserialize)]
            struct Output<'a> {
                #[serde(borrow)]
                stdout: Option<Cow<'a, str>>,
            }
            let output: Output<'_> =
                serde_json::from_str(result).context("工具結果沒有可讀取的 stdout 文字")?;
            serde_json::from_str(
                output
                    .stdout
                    .as_deref()
                    .context("工具結果沒有 stdout 文字")?,
            )
            .context("stdout 沒有有效的 JSON")
        }
    }
}

fn json_kind(node: &Value) -> &'static str {
    match node {
        Value::Null => "null",
        Value::Bool(_) => "boolean",
        Value::Number(_) => "number",
        Value::String(_) => "string",
        Value::Array(_) => "array",
        Value::Object(_) => "object",
    }
}

pub(crate) fn field(
    record: &Observation,
    reference: &str,
    source: FieldSource,
    pointer: &str,
) -> Result<Value> {
    ensure!(
        !record.result_is_private(),
        "憑證金庫紀錄只顯示工具狀態與耗時"
    );
    validate_pointer(pointer)?;
    let mut document = field_document(&record.result, source)?;
    let node = document.pointer_mut(pointer);
    let mut response = json!({
        "result_ref": reference, "tool": record.name, "status": ToolOutcome::of(record).status(),
        "source": source, "pointer": pointer, "found": node.is_some(),
    });
    let Some(node) = node else {
        return Ok(response);
    };
    let items = match node {
        Value::Array(values) => Some(values.len()),
        Value::Object(values) => Some(values.len()),
        _ => None,
    };
    response["type"] = json!(json_kind(node));
    let fits = serde_json::to_writer(SizeLimit(FIELD_VALUE_BYTES), node).is_ok();
    response["value_included"] = json!(fits);
    if fits {
        response["value"] = node.take();
    } else {
        response["first_page"] = json!(1);
    }
    if !fits && let Some(items) = items {
        response["children"] = json!(items);
        if let Value::Object(values) = node {
            let keys: Vec<_> = values
                .keys()
                .filter(|key| key.len() <= 64)
                .take(8)
                .collect();
            response["keys"] = json!(keys);
        }
    }
    Ok(response)
}

pub(crate) struct HistoryField<'a> {
    source: FieldSource,
    pointer: &'a str,
    condition: Option<Condition>,
}

#[derive(Serialize)]
pub(crate) struct HistoryFieldMatch {
    #[serde(rename = "type")]
    kind: &'static str,
    value_included: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    value: Option<Value>,
}

impl<'a> HistoryField<'a> {
    pub(crate) fn new(source: FieldSource, pointer: &'a str, equals: Option<&str>) -> Result<Self> {
        validate_pointer(pointer)?;
        let condition = equals.map(Condition::parse).transpose()?;
        Ok(Self { source, pointer, condition })
    }

    pub(crate) fn select(&self, record: &Observation) -> Option<Value> {
        if record.result_is_private() || record.is_result_lookup() || record.not_dispatched {
            return None;
        }
        let mut document = field_document(&record.result, self.source).ok()?;
        let node = document.pointer_mut(self.pointer)?;
        self.condition.as_ref().is_none_or(|condition| condition.matches(node)).then(|| node.take())
    }

    pub(crate) fn matching_field(value: Value) -> HistoryFieldMatch {
        let kind = json_kind(&value);
        let fits = serde_json::to_writer(SizeLimit(HISTORY_FIELD_VALUE_BYTES), &value).is_ok();
        HistoryFieldMatch {kind, value_included: fits, value: fits.then_some(value)}
    }
}

#[derive(Deserialize, Serialize)]
pub(crate) struct FileOutput {
    pub(crate) path: String,
    pub(crate) content: String,
}

impl FileOutput {
    pub(crate) fn relative_path(&self) -> Option<&str> {
        Wire::validate_kernel_call(&self.path, &self.content).ok()?;
        let path = self.path.strip_prefix('/')?;
        if path.split('/').any(|part| {
            part.is_empty()
                || matches!(part, "." | "..")
                || part.chars().any(|c| {
                    c.is_control()
                        || matches!(c, '\\' | '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}')
                })
        }) {
            return None;
        }
        Some(path)
    }
}

pub(crate) fn file_output(record: &Observation) -> Option<FileOutput> {
    if record.name != "write" || record.not_dispatched || record.result_is_private() {
        return None;
    }
    let output: FileOutput =
        serde_json::from_str(record.arguments.strip_prefix("system ")?).ok()?;
    output.relative_path()?;
    let result: serde_json::Value = serde_json::from_str(&record.result).ok()?;
    let confirmed = match ToolOutcome::of(record) {
        ToolOutcome::Returned => result["command"] == "write" && result["stdout"].is_string(),
        ToolOutcome::Verified => {
            record.guest_outcome == Some(GuestOutcome::Verified)
                && result["execution_state"] == "state_verified"
                && result["path"] == output.path
        }
        _ => false,
    };
    confirmed.then_some(output)
}

#[derive(Serialize)]
pub(crate) struct Match<'a> {
    pub(crate) offset: usize,
    pub(crate) end_offset: usize,
    pub(crate) excerpt_offset: usize,
    pub(crate) excerpt: Cow<'a, str>,
}

#[derive(Serialize)]
pub(crate) struct MatchPage<'a> {
    pub(crate) total_bytes: usize,
    pub(crate) matches: Vec<Match<'a>>,
    pub(crate) next_offset: Option<String>,
}

fn validate_query(query: &str) -> Result<()> {
    ensure!(
        !query.is_empty() && query.len() <= QUERY_BYTES,
        "工具結果搜尋片段須為 1 至 {QUERY_BYTES} 位元組"
    );
    Ok(())
}

#[derive(Clone, Copy)]
pub(crate) struct HistoryQuery<'a>(&'a str);

impl<'a> HistoryQuery<'a> {
    pub(crate) fn new(query: &'a str) -> Result<Self> {
        validate_query(query)?;
        ensure!(!query.chars().any(char::is_control), "工具結果搜尋片段須為單行文字");
        Ok(Self(query))
    }

    pub(crate) fn find(self, record: &Observation) -> Option<usize> {
        if record.result_is_private() || record.is_result_lookup() {
            return None;
        }
        record.result.find(self.0)
    }

    pub(crate) fn excerpt(self, record: &'a Observation, offset: usize) -> Match<'a> {
        excerpt(&record.result, offset, offset + self.0.len())
    }
}

fn validate(result: &str, query: &str, offset: usize) -> Result<()> {
    validate_query(query)?;
    ensure!(
        result.is_char_boundary(offset),
        "請使用工具提供的 UTF-8 位元組位置"
    );
    Ok(())
}

#[derive(Clone, Copy)]
pub(crate) enum SearchOffset {
    Forward(usize),
    End,
    Before(usize),
}

impl FromStr for SearchOffset {
    type Err = anyhow::Error;

    fn from_str(value: &str) -> Result<Self> {
        if value == "end" {
            return Ok(Self::End);
        }
        if let Some(index) = value.strip_prefix("before:") {
            return Ok(Self::Before(index.parse().context("反向搜尋位置須為非負整數")?));
        }
        Ok(Self::Forward(value.parse().context("起始位置須為非負整數、end 或 before:位元組")?))
    }
}

// 桌面上一筆與 Agent 反向分頁共用正向搜尋的非重疊切法。
// 有相同前後綴時（如在 aaaaa 中搜尋 aa），直接反向比對會改變命中位置。
fn last_matches(text: &str, query: &str, limit: usize) -> Vec<usize> {
    let mut starts = Vec::with_capacity(limit);
    if (1..query.len()).any(|i| query.as_bytes()[i..] == query.as_bytes()[..query.len()-i]) {
        let mut next = 0;
        for (i, _) in text.match_indices(query) {
            if starts.len() < limit {
                starts.push(i);
            } else {
                starts[next] = i;
                next = (next + 1) % limit;
            }
        }
        starts.rotate_left(next);
        starts.reverse();
    } else {
        starts.extend(text.rmatch_indices(query).take(limit).map(|(i, _)| i));
    }
    starts
}

pub(crate) fn locate(
    result: &str,
    query: &str,
    offset: usize,
    reverse: bool,
) -> Result<Option<Range<usize>>> {
    validate(result, query, offset)?;
    let start = if reverse {
        last_matches(&result[..offset], query, 1).pop()
    } else {
        result[offset..].find(query).map(|i| offset + i)
    };
    Ok(start.map(|i| i..i + query.len()))
}

pub(crate) fn search<'a>(result: &'a str, query: &str, cursor: SearchOffset) -> Result<MatchPage<'a>> {
    let offset = match cursor {
        SearchOffset::Forward(n) | SearchOffset::Before(n) => n,
        SearchOffset::End => result.len(),
    };
    validate(result, query, offset)?;
    if !matches!(cursor, SearchOffset::Forward(_)) {
        let starts = last_matches(&result[..offset], query, MATCHES_PER_PAGE + 1);
        let next_offset = (starts.len() > MATCHES_PER_PAGE)
            .then(|| format!("before:{}", starts[MATCHES_PER_PAGE - 1]));
        let matches = starts.into_iter().take(MATCHES_PER_PAGE)
            .map(|start| excerpt(result, start, start + query.len()))
            .collect();
        return Ok(MatchPage { total_bytes: result.len(), matches, next_offset });
    }
    let mut occurrences = result[offset..].match_indices(query);
    let matches = occurrences
        .by_ref()
        .take(MATCHES_PER_PAGE)
        .map(|(start, matched)| {
            let offset = offset + start;
            excerpt(result, offset, offset + matched.len())
        })
        .collect();
    Ok(MatchPage {
        total_bytes: result.len(),
        matches,
        next_offset: occurrences
            .next()
            .map(|(start, _)| (offset + start).to_string()),
    })
}

fn excerpt(result: &str, offset: usize, end_offset: usize) -> Match<'_> {
    let excerpt_offset = utf8_prefix_len(result, offset.saturating_sub(SIDE_BYTES));
    let excerpt_end = utf8_prefix_len(result, end_offset.saturating_add(SIDE_BYTES));
    Match { offset, end_offset, excerpt_offset, excerpt: result[excerpt_offset..excerpt_end].into() }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reverse_result_search_preserves_forward_boundaries() -> Result<()> {
        for (text, query) in [
            ("前言錯誤｜錯誤｜錯誤｜錯誤｜錯誤｜錯誤｜錯誤｜錯誤｜錯誤", "錯誤"),
            ("aaaaaaaaaaaaaaaaaaaaaaaaaaa", "aa"),
            ("あいあいあいあいあいあいあいあいあいあいあ", "あいあ"),
            ("🙂🙂🙂🙂", "🙂"),
            ("", "無"),
        ] {
            let mut expected = text.match_indices(query).map(|(i, _)| i).collect::<Vec<_>>();
            expected.reverse();
            let mut cursor = SearchOffset::End;
            let mut found = Vec::new();
            loop {
                let page = search(text, query, cursor)?;
                assert!(page.matches.len() <= MATCHES_PER_PAGE);
                for hit in page.matches {
                    assert_eq!(&text[hit.offset..hit.end_offset], query);
                    assert_eq!(locate(text, query, hit.end_offset, true)?, Some(hit.offset..hit.end_offset));
                    found.push(hit.offset);
                }
                assert!(found.len() <= expected.len());
                let Some(next) = page.next_offset else { break };
                assert!(next.starts_with("before:"));
                cursor = next.parse()?;
            }
            assert_eq!(found, expected);
        }
        assert!(search("中文", "文", "before:1".parse()?).is_err());
        assert!(search("中文", "文", "before:7".parse()?).is_err());
        assert!(search("中文", "文", "before:0".parse()?)?.matches.is_empty());
        assert!("before:".parse::<SearchOffset>().is_err());
        Ok(())
    }

    #[test]
    fn requested_targets_keep_only_valid_identifiers_from_known_tools() {
        let mut record = Observation {
            thread: "thread".into(), run: "run".into(), call: "queued".into(),
            name: "write".into(), arguments: String::new(), result: "{}".into(),
            duration_ms: None, recorded_at_ms: None, guest_outcome: None, not_dispatched: true,
        };
        record.arguments = r#"system {"path":"/資料/\u7d50果.md","content":"私密文件內容"}"#.into();
        let target = serde_json::to_value(requested_target(&record)).unwrap();
        assert_eq!(target, json!({"path":"/資料/結果.md"}));
        record.arguments = r#"system {"path":"/one","path":"/two"}"#.into();
        assert!(requested_target(&record).is_none());
        record.arguments = r#"system {"path":"/文字\u202e.md"}"#.into();
        assert!(requested_target(&record).is_none());
        record.arguments = format!("system {}", json!({"path":format!("/{}", "x".repeat(TARGET_VALUE_BYTES))}));
        assert!(requested_target(&record).is_none());
        record.name = "build_native_app".into();
        record.arguments = r#"desktop {"id":"studio.sample","source":"應用程式原始碼"}"#.into();
        let target = serde_json::to_value(requested_target(&record)).unwrap();
        assert_eq!(target, json!({"app_id":"studio.sample"}));
        record.name = "vault_request".into();
        assert!(requested_target(&record).is_none());
        record.name = "install_app".into();
        record.arguments = r#"cli {"id":"studio.sample"}"#.into();
        assert!(requested_target(&record).is_none());
    }

    #[test]
    fn field_preserves_types_and_bounds_results() -> Result<()> {
        let wrapped = json!({
            "stdout": json!({
                "a/b": {"~段": [null, false, 7_378_697_629_483_820_646u64]},
                "long": {"名": "\0".repeat(FIELD_VALUE_BYTES / 4)},
            }).to_string(),
            "exit_code": 0,
        });
        let mut record = Observation {
            thread: "thread".into(),
            run: "run".into(),
            call: "id".into(),
            name: "block_device_topology".into(),
            arguments: "cli {}".into(),
            result: wrapped.to_string(),
            duration_ms: None,
            recorded_at_ms: None,
            guest_outcome: None,
            not_dispatched: false,
        };
        for (pointer, value) in [
            ("/a~1b/~0段/0", Value::Null),
            ("/a~1b/~0段/1", json!(false)),
            ("/a~1b/~0段/2", json!(7_378_697_629_483_820_646u64)),
        ] {
            let selected = field(&record, "id", FieldSource::Stdout, pointer)?;
            assert_eq!(selected["found"], true);
            assert_eq!(selected["value_included"], true);
            assert_eq!(selected["status"], "returned");
            assert_eq!(selected["value"], value);
        }
        let missing = field(&record, "id", FieldSource::Stdout, "/a~1b/~0段/03")?;
        assert_eq!(missing["found"], false);
        assert!(missing.get("value").is_none());
        let meta = field(&record, "id", FieldSource::Result, "/exit_code")?;
        assert_eq!(meta["value"], 0);
        let oversized = field(&record, "id", FieldSource::Stdout, "/long")?;
        assert_eq!(oversized["type"], "object");
        assert_eq!(oversized["value_included"], false);
        assert_eq!(oversized["keys"], json!(["名"]));
        assert!(oversized.get("value").is_none());
        assert!(field(&record, "id", FieldSource::Stdout, "/a~2b").is_err());
        let history = HistoryField::new(FieldSource::Stdout, "/long", None)?;
        let summary = serde_json::to_value(HistoryField::matching_field(history.select(&record).unwrap()))?;
        assert_eq!(summary["type"], "object");
        assert_eq!(summary["value_included"], false);
        assert!(summary.get("value").is_none());
        let null = HistoryField::new(FieldSource::Stdout, "/a~1b/~0段/0", Some("null"))?;
        assert_eq!(null.select(&record), Some(Value::Null));
        let missing = HistoryField::new(FieldSource::Stdout, "/missing", Some("null"))?;
        assert_eq!(missing.select(&record), None);
        record.name = "vault_check".into();
        assert!(field(&record, "id", FieldSource::Result, "").is_err());
        assert!(history.select(&record).is_none());
        Ok(())
    }
}
