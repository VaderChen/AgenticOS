use crate::{
    agent::utf8_prefix_len,
    store::{Desktop, Observation, Thread},
    tool_outcome::ToolOutcome,
    tool_result::{self, FileOutput, file_output},
};
use sha2::{Digest, Sha256};
use std::{collections::{BTreeMap, HashMap, HashSet}, fmt::Write};

mod command;
pub use command::cli;

const ROWS: usize = 48;
const NAME_BYTES: usize = 64;
const TIMED_LOG_NONCE: u32 = 1 << 31;
const LOG_REFERENCES: u32 = 1 << 30;
const QUESTION_SCOPE: u32 = 1 << 29;
const LATEST_QUESTION: u32 = 1 << 28;
const RESULT_SEARCH: u32 = 1 << 27;
const RESULT_EXPORT: u32 = 1 << 26;
pub(super) const FILE_EXPORT: u32 = 1 << 25;
const RECORDED_AT: u32 = 1 << 24;
const RESULT_PAGE_BYTES: usize = 4096;
const FILTER_BYTES: usize = 2048;

fn listed(record: &Observation, thread: &str) -> bool {
    record.thread == thread && !record.is_result_lookup()
}

fn fingerprint(record: &Observation) -> String {
    let mut hash = Sha256::new();
    for field in [&record.thread, &record.run, &record.call, &record.name] {
        hash.update((field.len() as u64).to_le_bytes());
        hash.update(field.as_bytes());
    }
    let mut reference = String::with_capacity(32);
    for byte in &hash.finalize()[..16] {
        write!(reference, "{byte:02x}").unwrap();
    }
    reference
}

fn reference(index: usize, record: &Observation) -> String {
    // 附加新結果不會改變索引，刪除或改排紀錄時仍須核對原本的呼叫。
    format!("{index}:{}", fingerprint(record))
}

fn visible_name(record: &Observation) -> &str {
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
pub(super) fn export_file(record: &Observation, reference: &str, stop: &std::sync::atomic::AtomicBool)
    -> anyhow::Result<String>
{
    use crate::plans::report::{LocalReport, REPORT_LIMIT, export_report};
    use std::io::{self, Write};
    struct BoundedReport(Vec<u8>);
    impl Write for BoundedReport {
        fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
            if bytes.len() > REPORT_LIMIT.saturating_sub(self.0.len()) {
                return Err(io::ErrorKind::FileTooLarge.into());
            }
            self.0.write(bytes)
        }
        fn flush(&mut self) -> io::Result<()> { Ok(()) }
    }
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
        let state = match state {
            "a" => None,
            "f" => Some(ToolOutcome::Failed),
            "u" => Some(ToolOutcome::Unknown),
            "n" => Some(ToolOutcome::NotDispatched),
            _ => return None,
        };
        if query.len() > FILTER_BYTES || query.bytes().any(|byte| byte.is_ascii_control()) {
            return None;
        }
        // 只向宣告支援的桌面回傳提問範圍協定。
        let prefix = if message_scope { "m\t" } else if question_scope { "q\t" } else { "f\t" };
        (thread, prefix, message, state, query.trim().to_ascii_lowercase())
    } else {
        if message_scope { return None; }
        (thread, "", None, None, String::new())
    };
    if !desktop.advanced_home || thread != desktop.current {
        return Some(format!("{capability}{prefix}{nonce}\t{start}\t0\n"));
    }
    let runs = if let Some(message) = message {
        Some(desktop.active().ok().and_then(|thread| thread.question_runs(message)).unwrap_or_default())
    } else if question_scope && !prefix.is_empty() && nonce & LATEST_QUESTION != 0 {
        Some(desktop.active().ok().map_or(&[][..], |thread| thread.latest_question_runs()))
    } else {
        None
    };
    let mut rows = String::new();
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
        if !in_page && query.is_empty() && state.is_none() {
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
        if total >= start && total - start < ROWS {
            let outcome = outcome.unwrap_or_else(|| ToolOutcome::of(record));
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
    Some(format!("{capability}{prefix}{nonce}\t{start}\t{total}\n{rows}"))
}
