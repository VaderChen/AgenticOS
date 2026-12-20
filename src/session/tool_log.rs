use crate::{
    agent::utf8_prefix_len,
    store::{Desktop, Observation, Thread},
    tool_outcome::ToolOutcome,
    tool_result::{self, FileOutput, file_output},
};
use std::{collections::{BTreeMap, HashMap, HashSet}, fmt::Write};

mod command;
pub use command::cli;

const ROWS: usize = 48;
const TIMED_LOG_NONCE: u32 = 1 << 31;
const LOG_REFERENCES: u32 = 1 << 30;
const QUESTION_SCOPE: u32 = 1 << 29;
const LATEST_QUESTION: u32 = 1 << 28;
const RESULT_SEARCH: u32 = 1 << 27;
const RESULT_EXPORT: u32 = 1 << 26;
pub(super) const FILE_EXPORT: u32 = 1 << 25;
const RECORDED_AT: u32 = 1 << 24;
const OUTPUT_FILTER: u32 = 1 << 23;
const RESULT_FIELD: u32 = 1 << 22;
const HISTORY_FIELD: u32 = 1 << 21;
const RESULT_COMPARE: u32 = 1 << 20;
const FIELD_PAGES: u32 = 1 << 19;
// 清單與結果詳情使用不同封包，共用保留位元，避免占用舊桌面的流水號。
const HISTORY_SUMMARY: u32 = FILE_EXPORT;
const RESULT_PAGE_BYTES: usize = 4096;
const FILTER_BYTES: usize = 2048;

fn history_field(query: &str) -> anyhow::Result<(Option<tool_result::HistoryField<'_>>, &str)> {
    use anyhow::Context;
    let Some(payload) = query.strip_prefix("i\t") else { return Ok((None, query)) };
    let (source, payload) = payload.split_once('\t').context("缺少 JSON 來源")?;
    let (pointer_bytes, payload) = payload.split_once('\t').context("缺少路徑長度")?;
    let (value_bytes, payload) = payload.split_once('\t').context("缺少比對值長度")?;
    let (pointer, payload) = payload.split_at_checked(pointer_bytes.parse()?).context("路徑長度無效")?;
    let (value, query) = payload.split_at_checked(value_bytes.parse()?).context("比對值長度無效")?;
    let field = tool_result::HistoryField::new(source.parse()?, pointer, (!value.is_empty()).then_some(value))?;
    Ok((Some(field), query))
}

fn listed(record: &Observation, thread: &str) -> bool {
    record.thread == thread && !record.is_result_lookup()
}

// 只交付目前對話已存檔的摘要，排除查閱結果的操作，不提供任意歷史查詢介面。
pub(super) fn profile_snapshot(desktop: &Desktop) -> Option<String> {
    let thread = &desktop.active().ok()?.id;
    let mut records = desktop.observations.iter().filter(|entry| listed(entry, thread)).peekable();
    records.peek()?;
    let mut profile = crate::tool_profile::Profile::default();
    for entry in records {
        profile.add(entry, ToolOutcome::of(entry).status());
    }
    Some(profile.ranked(crate::tool_profile::Rank::Duration, true).to_string().replace('<', "\\u003c"))
}

fn reference(index: usize, record: &Observation) -> String {
    // 附加新結果不會改變索引，刪除或改排紀錄時仍須核對原本的呼叫。
    format!("{index}:{}", record.identity_digest())
}

use crate::tool_result::visible_name;

fn matches_name(record: &Observation, query: &str) -> bool {
    if query.is_empty() {
        return true;
    }
    let name = visible_name(record);
    if name.is_empty() {
        return false;
    }
    let qualified = record
        .namespace()
        .map_or_else(|| name.to_owned(), |scope| format!("{scope}.{name}"));
    qualified.to_ascii_lowercase().contains(query)
}

fn digest_valid(digest: &str) -> bool {
    digest.len() == 32 && digest.bytes().all(|c| c.is_ascii_hexdigit())
}

fn result_page_range(result: &str, page: usize) -> std::ops::Range<usize> {
    let start = utf8_prefix_len(result, page * RESULT_PAGE_BYTES);
    let end = utf8_prefix_len(result, (page + 1).saturating_mul(RESULT_PAGE_BYTES));
    start..end
}

fn display_result(c: char) -> char {
    match c {
        '\n' => c,
        '\t' | '\r' => ' ',
        // 結果以普通文字顯示，控制字元不進入畫布、終端機或封包字串。
        '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}' => '�',
        c if c.is_control() => '�',
        _ => c,
    }
}

fn result_record<'a>(desktop: &'a Desktop, thread: &str, selected: &str) -> Option<&'a Observation> {
    let (index, digest) = selected.split_once(':')?;
    let index = index.parse::<usize>().ok()?;
    if !digest_valid(digest) || !desktop.advanced_home || thread != desktop.current {
        return None;
    }
    desktop.observations.get(index)
        .filter(|record| listed(record, thread) && reference(index, record) == selected)
}

fn write_export(out: &mut impl std::io::Write, record: &Observation, reference: &str) -> anyhow::Result<()> {
    anyhow::ensure!(!record.result_is_private(), "憑證金庫紀錄只顯示工具狀態與耗時");
    #[derive(serde::Serialize)]
    struct Export<'a> {
        schema_version: u8,
        thread_id: &'a str,
        reference: &'a str,
        namespace: Option<&'a str>,
        name: &'a str,
        status: &'static str,
        duration_ms: Option<u32>,
        #[serde(skip_serializing_if = "Option::is_none")]
        recorded_at_ms: Option<u64>,
        output: &'a str,
    }
    serde_json::to_writer(&mut *out, &Export {
        schema_version: 1,
        thread_id: &record.thread,
        reference,
        namespace: record.namespace(),
        name: visible_name(record),
        status: ToolOutcome::of(record).status(),
        duration_ms: record.duration_ms,
        recorded_at_ms: record.recorded_at_ms(),
        output: &record.result,
    })?;
    writeln!(out)?;
    Ok(())
}

#[derive(Clone, Copy, serde::Serialize)]
#[serde(tag = "kind", content = "message_index", rename_all = "snake_case")]
enum AuditScope {
    Conversation,
    LatestQuestion,
    Message(usize),
}

struct AuditFilter<'a> {
    name: &'a str,
    state: Option<ToolOutcome>,
    output: Option<tool_result::HistoryQuery<'a>>,
    field: Option<&'a tool_result::HistoryField<'a>>,
}

fn write_audit<'a>(
    out: &mut impl std::io::Write,
    thread: &str,
    scope: AuditScope,
    filter: AuditFilter<'_>,
    includes_run: impl Fn(&str) -> bool,
    records: impl Iterator<Item = (Option<usize>, &'a Observation)>,
) -> anyhow::Result<()> {
    #[derive(serde::Serialize)]
    struct AuditRow<'a> {
        run_id: Option<&'a str>,
        reference: Option<String>,
        namespace: Option<&'a str>,
        name: &'a str,
        status: &'static str,
        duration_ms: Option<u32>,
        recorded_at_ms: Option<u64>,
        checkpoint: bool,
        result_available: bool,
    }
    write!(out, "{{\"schema_version\":1,\"thread_id\":")?;
    serde_json::to_writer(&mut *out, thread)?;
    write!(out, ",\"scope\":")?;
    serde_json::to_writer(&mut *out, &scope)?;
    write!(out, ",\"filters\":")?;
    let mut filters = serde_json::json!({
        "tool_name": !filter.name.is_empty(),
        "output_contains": filter.output.is_some(),
        "status": filter.state.map(ToolOutcome::status),
    });
    if filter.field.is_some() {
        filters["output_field"] = serde_json::json!(true);
    }
    serde_json::to_writer(&mut *out, &filters)?;
    write!(out, ",\"entries\":[")?;
    let mut counts = BTreeMap::<&str, usize>::new();
    let mut total = 0;
    for (index, record) in records {
        if !listed(record, thread) || !includes_run(&record.run) || !matches_name(record, filter.name)
            || filter.output.is_some_and(|query| query.find(record).is_none())
        {
            continue;
        }
        let outcome = ToolOutcome::of(record);
        if filter.state.is_some_and(|state| state != outcome) {
            continue;
        }
        if filter.field.is_some_and(|query| query.select(record).is_none()) {
            continue;
        }
        let visible = !record.result_is_private();
        let run = record.run.as_str();
        let row = AuditRow {
            run_id: (visible && !run.is_empty() && run.len() <= 96
                && run.bytes().all(|c| c.is_ascii_alphanumeric() || b"_.-".contains(&c))).then_some(run),
            reference: visible.then(|| index.map_or_else(|| format!("p:{}", record.identity_digest()),
                                                        |index| reference(index, record))),
            namespace: record.namespace(),
            name: visible_name(record),
            status: outcome.status(),
            duration_ms: record.duration_ms,
            recorded_at_ms: record.recorded_at_ms(),
            checkpoint: index.is_none(),
            result_available: visible,
        };
        if total > 0 { write!(out, ",")?; }
        serde_json::to_writer(&mut *out, &row)?;
        total += 1;
        *counts.entry(row.status).or_default() += 1;
    }
    write!(out, "],\"total\":{total},\"status_counts\":")?;
    serde_json::to_writer(&mut *out, &counts)?;
    writeln!(out, "}}")?;
    Ok(())
}

#[cfg(target_os = "linux")]
pub(super) fn audit_data(desktop: &Desktop, thread: &str, request: &str) -> anyhow::Result<Vec<u8>> {
    use anyhow::{Context, ensure};
    ensure!(desktop.advanced_home && thread == desktop.current, "目前的對話無法匯出");
    let active = desktop.active()?;
    let mut parts = request.splitn(4, '\t');
    let (Some(scope), Some(status), Some(kind), Some(query)) =
        (parts.next(), parts.next(), parts.next(), parts.next()) else {
        anyhow::bail!("工具稽核範圍無效");
    };
    let (scope, runs) = match scope {
        "conversation" => (AuditScope::Conversation, None),
        "latest" => (AuditScope::LatestQuestion, Some(active.latest_question_runs())),
        message => {
            let index = message.parse::<usize>()?;
            let runs = active.question_runs(index).context("找不到這則訊息的工具紀錄")?;
            (AuditScope::Message(index), Some(runs))
        }
    };
    let state = if status.is_empty() { None } else {
        Some(ToolOutcome::from_status(status).context("工具狀態無效")?)
    };
    let (field, query) = history_field(query)?;
    let (name, output) = match kind {
        "n" => {
            ensure!(query.len() <= FILTER_BYTES && !query.bytes().any(|b| b.is_ascii_control()), "工具名稱篩選無效");
            (query.trim().to_ascii_lowercase(), None)
        }
        "r" => (String::new(), Some(tool_result::HistoryQuery::new(query)?)),
        _ => anyhow::bail!("工具篩選無效"),
    };
    let mut report = BoundedReport(Vec::new());
    write_audit(
        &mut report, thread, scope, AuditFilter { name: &name, state, output, field: field.as_ref() },
        |run| runs.is_none_or(|runs| runs.iter().any(|candidate| candidate == run)),
        desktop.observations.iter().enumerate().map(|(index, record)| (Some(index), record)),
    )?;
    Ok(report.0)
}

fn answer_runs(thread: &Thread, index: usize) -> Option<&[String]> {
    let message = thread.messages.get(index.checked_sub(1)?)?;
    (message.role == "assistant" && message.visible()).then_some(())?;
    thread.question_runs(index)
}

fn answer_outputs<'a>(
    observations: &'a [Observation], thread: &'a str, runs: &'a [String],
) -> impl Iterator<Item = (usize, &'a Observation, FileOutput)> + 'a {
    let mut seen = HashSet::new();
    observations.iter().enumerate().rev().filter_map(move |(index, record)| {
        if record.thread != thread || !runs.contains(&record.run) {
            return None;
        }
        let file = file_output(record)?;
        seen.insert(file.path.clone()).then_some((index, record, file))
    })
}

fn desktop_answer_runs<'a>(desktop: &'a Desktop, thread: &str, index: usize) -> Option<&'a [String]> {
    (desktop.advanced_home && desktop.current == thread).then_some(())?;
    answer_runs(desktop.active().ok()?, index)
}

#[cfg(target_os = "linux")]
pub(super) fn output_folder_data(desktop: &Desktop, thread: &str, index: usize) -> anyhow::Result<Vec<u8>> {
    use anyhow::Context;
    let runs = desktop_answer_runs(desktop, thread, index).context("找不到這則回答的產出紀錄")?;
    crate::plans::report::guest_folder_data(
        answer_outputs(&desktop.observations, thread, runs).map(|(_, _, file)| file),
    )
}

pub(super) fn file_summary(desktop: &Desktop, thread: &Thread, messages: &[usize], revision: u32) -> Option<String> {
    let mut by_run = HashMap::new();
    for &index in messages {
        for run in answer_runs(thread, index).unwrap_or_default() {
            by_run.insert(run.as_str(), index);
        }
    }
    if by_run.is_empty() { return None; }
    let mut groups = BTreeMap::<usize, (HashSet<String>, String)>::new();
    for record in desktop.observations.iter().rev().filter(|row| row.thread == thread.id) {
        let Some(&index) = by_run.get(record.run.as_str()) else { continue };
        let Some(file) = file_output(record) else { continue };
        let (paths, newest) = groups.entry(index).or_default();
        if paths.is_empty() {
            newest.push_str(file.path.rsplit('/').next().unwrap_or_default());
        }
        paths.insert(file.path);
    }
    if groups.is_empty() { return None; }
    let mut frame = format!("output-page\t{}\t{revision}\n", thread.id);
    for (index, (paths, name)) in groups {
        writeln!(frame, "{index}\t{}\t{name}", paths.len()).unwrap();
    }
    Some(frame)
}

fn file_page(desktop: &Desktop, request: &str) -> Option<String> {
    let (nonce, tail) = request.split_once('\t')?;
    let (first, tail) = tail.split_once('\t')?;
    let (thread, message) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok().filter(|n| *n != 0)?;
    let first = first.parse::<usize>().ok()?;
    let message = message.parse::<usize>().ok()?;
    let mut rows = String::new();
    let mut count = 0;
    if let Some(runs) = desktop_answer_runs(desktop, thread, message) {
        for (index, record, file) in answer_outputs(&desktop.observations, thread, runs) {
            if count >= first && count - first < ROWS {
                writeln!(rows, "{}\t{}", reference(index, record), file.path).unwrap();
            }
            count += 1;
        }
    }
    Some(format!("o\t{nonce}\t{first}\t{count}\n{rows}"))
}

#[cfg(target_os = "linux")]
pub(super) fn export_record<'a>(desktop: &'a Desktop, thread: &str, reference: &str) -> Option<&'a Observation> {
    result_record(desktop, thread, reference).filter(|record| {
        !record.result_is_private() && record.result.len() <= crate::plans::report::REPORT_LIMIT
    })
}

#[cfg(target_os = "linux")]
pub(super) fn export_guest_file(record: &Observation, stop: &std::sync::atomic::AtomicBool)
    -> anyhow::Result<String>
{
    use anyhow::Context;
    let output = file_output(record).context("這筆工具紀錄沒有已確認的檔案內容")?;
    let basename = output.path.rsplit('/').next().unwrap_or_default();
    crate::plans::report::export_guest_file(basename, output.content.as_bytes(), stop)
}

#[cfg(target_os = "linux")]
struct BoundedReport(Vec<u8>);

#[cfg(target_os = "linux")]
impl std::io::Write for BoundedReport {
    fn write(&mut self, bytes: &[u8]) -> std::io::Result<usize> {
        if bytes.len() > crate::plans::report::REPORT_LIMIT.saturating_sub(self.0.len()) {
            return Err(std::io::ErrorKind::FileTooLarge.into());
        }
        self.0.write(bytes)
    }
    fn flush(&mut self) -> std::io::Result<()> { Ok(()) }
}

#[cfg(target_os = "linux")]
pub(super) fn export_file(record: &Observation, reference: &str, stop: &std::sync::atomic::AtomicBool)
    -> anyhow::Result<String>
{
    use crate::plans::report::{LocalReport, export_report};
    let mut report = BoundedReport(Vec::new());
    write_export(&mut report, record, reference)?;
    export_report(LocalReport::ToolResult, &record.thread, &report.0, stop)
}

fn result_page(desktop: &Desktop, tail: &str) -> Option<String> {
    let (nonce, tail) = tail.split_once('\t')?;
    let (page, tail) = tail.split_once('\t')?;
    let (thread, selected) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let page = page.parse::<usize>().ok()?;
    let (index, digest) = selected.split_once(':')?;
    if nonce == 0 || index.parse::<usize>().is_err() || !digest_valid(digest) {
        return None;
    }
    let reply = |pages, status| format!("d\t{nonce}\t{page}\t{pages}\t{selected}\t{status}\n");
    let Some(record) = result_record(desktop, thread, selected) else {
        return Some(reply(0, 'e'));
    };
    if record.result_is_private() {
        return Some(reply(0, 'p'));
    }
    let result = &record.result;
    let pages = result.len().div_ceil(RESULT_PAGE_BYTES).max(1);
    if page >= pages {
        return Some(reply(0, 'e'));
    }
    let file = cfg!(target_os = "linux") && nonce & FILE_EXPORT != 0 && file_output(record).is_some();
    let mut frame = reply(pages, if file { 'a' } else { 'r' });
    frame.extend(
        result[result_page_range(result, page)]
            .chars()
            .map(display_result),
    );
    Some(frame)
}

fn search_result(desktop: &Desktop, tail: &str) -> Option<String> {
    let mut fields = tail.splitn(6, '\t');
    let nonce = fields.next()?.parse::<u32>().ok().filter(|n| *n != 0)?;
    let thread = fields.next()?;
    let selected = fields.next()?;
    let offset = fields.next()?.parse::<usize>().ok()?;
    let reverse = match fields.next()? { "n" => false, "p" => true, _ => return None };
    let query = fields.next()?;
    if query.bytes().any(|b| b.is_ascii_control()) {
        return None;
    }
    // 驗證參照的格式，避免把未驗證的內容送回封包標頭。
    let (index, digest) = selected.split_once(':')?;
    if index.parse::<usize>().is_err() || !digest_valid(digest) {
        return None;
    }
    let reply = |status| format!("s\t{nonce}\t{selected}\t{status}\n");
    let Some(record) = result_record(desktop, thread, selected) else {
        return Some(reply('e'));
    };
    if record.result_is_private() {
        return Some(reply('p'));
    }
    let result = &record.result;
    let hit = match tool_result::locate(result, query, offset, reverse) {
        Ok(Some(hit)) => hit,
        Ok(None) => return Some(reply('n')),
        Err(_) => return Some(reply('e')),
    };
    let mut page = hit.start / RESULT_PAGE_BYTES;
    let mut range = result_page_range(result, page);
    if hit.start == range.end {
        page += 1;
        range = result_page_range(result, page);
    }
    let pages = result.len().div_ceil(RESULT_PAGE_BYTES);
    let display_bytes = |text: &str| text.chars().map(|c| display_result(c).len_utf8()).sum::<usize>();
    let from = display_bytes(&result[range.start..hit.start]);
    let to = from + display_bytes(&result[hit.start..hit.end.min(range.end)]);
    let mut frame = format!("s\t{nonce}\t{selected}\tr\t{page}\t{pages}\t{}\t{}\t{from}\t{to}\n",
                            hit.start, hit.end);
    frame.extend(result[range].chars().map(display_result));
    Some(frame)
}

fn result_field(desktop: &Desktop, tail: &str, page: Option<usize>) -> Option<String> {
    let mut fields = tail.splitn(5, '\t');
    let nonce = fields.next()?.parse::<u32>().ok().filter(|n| *n != 0)?;
    let thread = fields.next()?;
    let selected = fields.next()?;
    let source = fields.next()?.parse::<tool_result::FieldSource>().ok()?;
    let pointer = fields.next()?;
    let (index, digest) = selected.split_once(':')?;
    if index.parse::<usize>().is_err() || !digest_valid(digest) {
        return None;
    }
    let header = |status, pages:usize| match page {
        Some(index) => format!("J\t{index}\t{pages}\t{nonce}\t{selected}\t{status}\n"),
        None => format!("j\t{nonce}\t{selected}\t{status}\n"),
    };
    let reply=|status|header(status,0);
    let Some(record) = result_record(desktop, thread, selected) else {
        return Some(reply('e'));
    };
    if record.result_is_private() {
        return Some(reply('p'));
    }
    if pointer.bytes().any(|b| b.is_ascii_control()) || tool_result::validate_pointer(pointer).is_err() {
        return Some(reply('i'));
    }
    let (formatted,pages) = if let Some(index)=page {
        let Ok(result)=tool_result::field_page(record,selected,source,pointer,index.checked_add(1)?) else {
            return Some(reply('j'));
        };
        if result["found"]!=true {return Some(reply('n'));}
        let pages=usize::try_from(result["pages"].as_u64()?).ok()?;
        let chunk=result["chunk"].as_str()?;
        let pretty=if pages==1 {
            serde_json::to_string_pretty(&serde_json::from_str::<serde_json::Value>(chunk).ok()?).ok()
        } else {None};
        (pretty.filter(|text|text.len()<=tool_result::FIELD_VALUE_BYTES).unwrap_or_else(||chunk.to_owned()),pages)
    } else {
        let Ok(result) = tool_result::field(record, selected, source, pointer) else {
            return Some(reply('j'));
        };
        if result["found"] != true {return Some(reply('n'));}
        let Some(value) = result.get("value") else {return Some(reply('l'));};
        let formatted = serde_json::to_string_pretty(value).ok()?;
        (if formatted.len() <= tool_result::FIELD_VALUE_BYTES {formatted}
         else {serde_json::to_string(value).ok()?},1)
    };
    let mut frame=header('r',pages);
    // 避免雙向控制字元或其他控制字元進入畫布。
    for ch in formatted.chars() {
        if ch != '\n' && display_result(ch) != ch {
            write!(frame, "\\u{:04x}", u32::from(ch)).ok()?;
        } else {
            frame.push(ch);
        }
    }
    Some(frame)
}

fn result_compare(desktop: &Desktop, tail: &str) -> Option<String> {
    let mut fields = tail.splitn(7, '\t');
    let nonce = fields.next()?.parse::<u32>().ok().filter(|&nonce| nonce != 0)?;
    let thread = fields.next()?;
    let base = fields.next()?;
    let selected = fields.next()?;
    let source = fields.next()?.parse::<tool_result::FieldSource>().ok()?;
    let offset = fields.next()?.parse::<usize>().ok()?;
    let pointer = fields.next()?;
    for reference in [base, selected] {
        let (index, digest) = reference.split_once(':')?;
        if index.parse::<usize>().is_err() || !digest_valid(digest) {
            return None;
        }
    }
    let previous = offset.saturating_sub(tool_result::COMPARISON_ROWS);
    let reply = |status, next| format!("G\t{base}\t{offset}\t{previous}\t{next}\t{nonce}\t{selected}\t{status}\n");
    let (Some(before), Some(after)) = (result_record(desktop, thread, base),
                                      result_record(desktop, thread, selected)) else {
        return Some(reply('e', 0));
    };
    if before.result_is_private() || after.result_is_private() {
        return Some(reply('p', 0));
    }
    if offset % tool_result::COMPARISON_ROWS != 0 || pointer.len()>256 || pointer.bytes().any(|c| c.is_ascii_control()) {
        return Some(reply('i', 0));
    }
    // 路徑只能為空或以斜線開頭，因此 JSON 配對不會與原有路徑衝突。
    let pair;
    let (pointer,key) = if pointer.starts_with('[') {
        let Ok(paths)=serde_json::from_str::<[String;2]>(pointer) else {return Some(reply('i',0))};
        pair=paths;
        (pair[0].as_str(),Some(pair[1].as_str()))
    } else {
        (pointer,None)
    };
    if tool_result::validate_pointer(pointer).is_err() || key.is_some_and(|k|tool_result::record_keys(k).is_err()) {
        return Some(reply('i',0));
    }
    let Ok(comparison) = tool_result::compare((base, before), (selected, after), source, pointer, offset, key) else {
        return Some(reply(if key.is_some() {'k'} else {'j'}, 0));
    };
    if comparison.both_missing() {
        return Some(reply('n', 0));
    }
    if comparison.equal {
        return Some(reply('q', 0));
    }
    let mut body = String::new();
    comparison.write_text(&mut body).ok()?;
    let mut frame = reply('r', comparison.next_offset.unwrap_or(0));
    frame.extend(body.chars().map(display_result));
    Some(frame)
}

pub(super) fn page(desktop: &Desktop, request: &str) -> Option<String> {
    if let Some(tail) = request.strip_prefix("o\t") {
        return file_page(desktop, tail);
    }
    if let Some(tail) = request.strip_prefix("d\t") {
        return result_page(desktop, tail);
    }
    if let Some(tail) = request.strip_prefix("s\t") {
        return search_result(desktop, tail);
    }
    if let Some(tail) = request.strip_prefix("j\t") {
        return result_field(desktop, tail, None);
    }
    if let Some(tail) = request.strip_prefix("J\t") {
        let (page,tail)=tail.split_once('\t')?;
        return result_field(desktop,tail,Some(page.parse().ok()?));
    }
    if let Some(tail) = request.strip_prefix("G\t") {
        return result_compare(desktop, tail);
    }
    let scoped_request = request.strip_prefix("m\t");
    let request = scoped_request.unwrap_or(request);
    let (nonce, tail) = request.split_once('\t')?;
    let (start, thread) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let timings = nonce & TIMED_LOG_NONCE != 0;
    let references = timings && nonce & LOG_REFERENCES != 0;
    let recorded_at = references && nonce & RECORDED_AT != 0;
    let export = cfg!(target_os = "linux") && references && nonce & RESULT_EXPORT != 0;
    let result_search = references && nonce & RESULT_SEARCH != 0;
    let output_filter = references && nonce & OUTPUT_FILTER != 0;
    let output_capability = if output_filter { "y\t" } else { "" };
    let field_capability = if references && nonce & RESULT_FIELD != 0 { "h\t" } else { "" };
    let field_pages=if !field_capability.is_empty() && nonce & FIELD_PAGES!=0 {"J\t"} else {""};
    let history_fields = references && nonce & HISTORY_FIELD != 0;
    let history_capability = if history_fields { "i\t" } else { "" };
    let compare_capability = if references && nonce & RESULT_COMPARE != 0 { "g\t" } else { "" };
    let capability = match (export, result_search) {
        (true, true) => "e\tv\t",
        (true, false) => "e\t",
        (false, true) => "v\t",
        (false, false) => "",
    };
    let question_scope = references && nonce & QUESTION_SCOPE != 0;
    let message_scope = scoped_request.is_some();
    if message_scope && (!question_scope || nonce & LATEST_QUESTION != 0) {
        return None;
    }
    let start = start.parse::<usize>().ok()?;
    let mut output = None;
    let mut field = None;
    // 舊版服務把附加欄位視為對話識別的一部分，回傳原格式的空白頁。
    let (thread, prefix, message, state, query) = if let Some((thread, tail)) = thread.split_once('\t') {
        let (message, tail) = if message_scope {
            let (message, tail) = tail.split_once('\t')?;
            let message = message.parse::<usize>().ok().filter(|index| *index > 0)?;
            (Some(message), tail)
        } else {
            (None, tail)
        };
        let (state, query) = tail.split_once('\t')?;
        let query = if history_fields {
            match history_field(query) {
                Ok((selection, rest)) => { field = selection; rest }
                Err(_) => return Some(format!("i\t{nonce}\t{start}\te")),
            }
        } else { query };
        let state = match state {
            "a" => None,
            "f" => Some(ToolOutcome::Failed),
            "u" => Some(ToolOutcome::Unknown),
            "n" => Some(ToolOutcome::NotDispatched),
            _ => return None,
        };
        let query = if let Some(query) = query.strip_prefix("r\t").filter(|_| output_filter) {
            output = Some(tool_result::HistoryQuery::new(query).ok()?);
            String::new()
        } else {
            if query.len() > FILTER_BYTES || query.bytes().any(|byte| byte.is_ascii_control()) {
                return None;
            }
            query.trim().to_ascii_lowercase()
        };
        // 只向宣告支援的桌面回傳提問範圍協定。
        let prefix = if message_scope { "m\t" } else if question_scope { "q\t" } else { "f\t" };
        (thread, prefix, message, state, query)
    } else {
        if message_scope { return None; }
        (thread, "", None, None, String::new())
    };
    if !desktop.advanced_home || thread != desktop.current {
        return Some(format!("{capability}{output_capability}{field_capability}{field_pages}{compare_capability}{history_capability}{prefix}{nonce}\t{start}\t0\n"));
    }
    let runs = if let Some(message) = message {
        Some(desktop.active().ok().and_then(|thread| thread.question_runs(message)).unwrap_or_default())
    } else if question_scope && !prefix.is_empty() && nonce & LATEST_QUESTION != 0 {
        Some(desktop.active().ok().map_or(&[][..], |thread| thread.latest_question_runs()))
    } else {
        None
    };
    let mut rows = String::new();
    let mut summary = (references && nonce & HISTORY_SUMMARY != 0 && !prefix.is_empty())
        .then(tool_result::HistorySummary::default);
    let mut total = 0;
    for (index, record) in desktop
        .observations
        .iter()
        .enumerate()
        .rev()
        .filter(|(_, record)| {
            listed(record, thread) && runs.is_none_or(|runs| runs.contains(&record.run))
        })
    {
        let in_page = total >= start && total - start < ROWS;
        if !in_page && summary.is_none() && query.is_empty() && state.is_none() && output.is_none() && field.is_none() {
            total += 1;
            continue;
        }
        if !matches_name(record, &query) {
            continue;
        }
        let outcome = if let Some(state) = state {
            let outcome = ToolOutcome::of(record);
            if state != outcome {
                continue;
            }
            Some(outcome)
        } else {
            None
        };
        if output.is_some_and(|query| query.find(record).is_none()) {
            continue;
        }
        if field.as_ref().is_some_and(|query| query.select(record).is_none()) {
            continue;
        }
        if !in_page && summary.is_none() {
            total += 1;
            continue;
        }
        let outcome = outcome.unwrap_or_else(|| ToolOutcome::of(record));
        if let Some(summary) = &mut summary {
            summary.add(record, outcome.status());
        }
        if in_page {
            let scope = record.namespace().unwrap_or("");
            let name = visible_name(record);
            write!(rows, "{}\t{scope}\t{name}", outcome.wire()).unwrap();
            // 保留舊桌面請求的欄位結構，救援 USB 可分開更新桌面。
            if timings {
                rows.push('\t');
                if let Some(duration) = record.duration_ms {
                    write!(rows, "{duration}").unwrap();
                }
            }
            if references {
                write!(rows, "\t{}", reference(index, record)).unwrap();
            }
            if recorded_at {
                rows.push('\t');
                if let Some(time) = record.recorded_at_ms() {
                    write!(rows, "{time}").unwrap();
                }
            }
            rows.push('\n');
        }
        total += 1;
    }
    let stats = summary.map(|s| s.desktop_line()).unwrap_or_default();
    Some(format!("{capability}{output_capability}{field_capability}{field_pages}{compare_capability}{history_capability}{prefix}{nonce}\t{start}\t{total}\n{stats}{rows}"))
}
