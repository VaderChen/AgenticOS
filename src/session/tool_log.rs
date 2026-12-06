use crate::{
    agent::utf8_prefix_len,
    store::{Desktop, Observation},
    tool_outcome::ToolOutcome,
};
use sha2::{Digest, Sha256};
use std::fmt::Write;

mod command;
pub use command::cli;

const ROWS: usize = 48;
const NAME_BYTES: usize = 64;
const TIMED_LOG_NONCE: u32 = 1 << 31;
const LOG_REFERENCES: u32 = 1 << 30;
const QUESTION_SCOPE: u32 = 1 << 29;
const LATEST_QUESTION: u32 = 1 << 28;
const RESULT_PAGE_BYTES: usize = 4096;
const FILTER_BYTES: usize = 2048;

fn listed(record: &Observation, thread: &str) -> bool {
    record.thread == thread
        && !matches!(
            record.name.as_str(),
            "list_tool_results" | "read_tool_result"
        )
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

fn result_is_private(record: &Observation) -> bool {
    record.name.starts_with("vault_")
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

fn result_page(desktop: &Desktop, tail: &str) -> Option<String> {
    let (nonce, tail) = tail.split_once('\t')?;
    let (page, tail) = tail.split_once('\t')?;
    let (thread, selected) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let page = page.parse::<usize>().ok()?;
    let (index, digest) = selected.split_once(':')?;
    let index = index.parse::<usize>().ok()?;
    if nonce == 0 || !digest_valid(digest) {
        return None;
    }
    let reply = |pages, status| format!("d\t{nonce}\t{page}\t{pages}\t{selected}\t{status}\n");
    let record = (desktop.advanced_home && thread == desktop.current)
        .then(|| desktop.observations.get(index))
        .flatten()
        .filter(|record| listed(record, thread) && reference(index, record) == selected);
    let Some(record) = record else {
        return Some(reply(0, 'e'));
    };
    if result_is_private(record) {
        return Some(reply(0, 'p'));
    }
    let result = &record.result;
    let pages = result.len().div_ceil(RESULT_PAGE_BYTES).max(1);
    if page >= pages {
        return Some(reply(0, 'e'));
    }
    let mut frame = reply(pages, 'r');
    frame.extend(
        result[result_page_range(result, page)]
            .chars()
            .map(display_result),
    );
    Some(frame)
}

pub(super) fn page(desktop: &Desktop, request: &str) -> Option<String> {
    if let Some(tail) = request.strip_prefix("d\t") {
        return result_page(desktop, tail);
    }
    let scoped_request = request.strip_prefix("m\t");
    let request = scoped_request.unwrap_or(request);
    let (nonce, tail) = request.split_once('\t')?;
    let (start, thread) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let timings = nonce & TIMED_LOG_NONCE != 0;
    let references = timings && nonce & LOG_REFERENCES != 0;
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
        return Some(format!("{prefix}{nonce}\t{start}\t0\n"));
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
            rows.push('\n');
        }
        total += 1;
    }
    Some(format!("{prefix}{nonce}\t{start}\t{total}\n{rows}"))
}
