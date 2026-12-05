use crate::{
    agent::utf8_prefix_len,
    store::{Desktop, Observation},
    tool_outcome::ToolOutcome,
};
use sha2::{Digest, Sha256};
use std::fmt::Write;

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

fn reference(index: usize, record: &Observation) -> String {
    // 附加新結果不會改變索引，刪除或改排紀錄時仍須核對原本的呼叫。
    let mut hash = Sha256::new();
    for field in [&record.thread, &record.run, &record.call, &record.name] {
        hash.update((field.len() as u64).to_le_bytes());
        hash.update(field.as_bytes());
    }
    let mut reference = format!("{index}:");
    for byte in &hash.finalize()[..16] {
        write!(reference, "{byte:02x}").unwrap();
    }
    reference
}

fn result_page(desktop: &Desktop, tail: &str) -> Option<String> {
    let (nonce, tail) = tail.split_once('\t')?;
    let (page, tail) = tail.split_once('\t')?;
    let (thread, selected) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let page = page.parse::<usize>().ok()?;
    let (index, digest) = selected.split_once(':')?;
    let index = index.parse::<usize>().ok()?;
    if nonce == 0 || digest.len() != 32 || !digest.bytes().all(|c| c.is_ascii_hexdigit()) {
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
    if record.name.starts_with("vault_") {
        return Some(reply(0, 'p'));
    }
    let result = &record.result;
    let pages = result.len().div_ceil(RESULT_PAGE_BYTES).max(1);
    if page >= pages {
        return Some(reply(0, 'e'));
    }
    let start = utf8_prefix_len(result, page * RESULT_PAGE_BYTES);
    let end = utf8_prefix_len(result, (page + 1).saturating_mul(RESULT_PAGE_BYTES));
    let mut frame = reply(pages, 'r');
    frame.extend(result[start..end].chars().map(|c| match c {
        '\n' => c,
        '\t' | '\r' => ' ',
        // 結果以普通文字顯示，控制字元不進入畫布或封包字串。
        '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}' => '�',
        c if c.is_control() => '�',
        _ => c,
    }));
    Some(frame)
}

pub(super) fn page(desktop: &Desktop, request: &str) -> Option<String> {
    if let Some(tail) = request.strip_prefix("d\t") {
        return result_page(desktop, tail);
    }
    let (nonce, tail) = request.split_once('\t')?;
    let (start, thread) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let timings = nonce & TIMED_LOG_NONCE != 0;
    let references = timings && nonce & LOG_REFERENCES != 0;
    let question_scope = references && nonce & QUESTION_SCOPE != 0;
    let start = start.parse::<usize>().ok()?;
    // 舊版服務把附加欄位視為對話識別的一部分，回傳原格式的空白頁。
    let (thread, prefix, state, query) = if let Some((thread, tail)) = thread.split_once('\t') {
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
        let prefix = if question_scope { "q\t" } else { "f\t" };
        (thread, prefix, state, query.trim().to_ascii_lowercase())
    } else {
        (thread, "", None, String::new())
    };
    if !desktop.advanced_home || thread != desktop.current {
        return Some(format!("{prefix}{nonce}\t{start}\t0\n"));
    }
    let runs = (question_scope && !prefix.is_empty() && nonce & LATEST_QUESTION != 0)
        .then(|| desktop.active().ok().map_or(&[][..], |t| t.latest_question_runs()));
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
        let name = &record.name;
        let name = if name.len() <= NAME_BYTES
            && name
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || b"_.-".contains(&c))
        {
            name.as_str()
        } else {
            ""
        };
        let scope = record.namespace().unwrap_or("");
        if !query.is_empty() {
            let qualified = if scope.is_empty() {
                name.to_owned()
            } else {
                format!("{scope}.{name}")
            };
            if name.is_empty() || !qualified.to_ascii_lowercase().contains(&query) {
                continue;
            }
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
