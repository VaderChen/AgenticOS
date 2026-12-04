use crate::store::{Desktop, GuestOutcome, Observation};
use serde::{Deserialize, Deserializer, de::IgnoredAny};
use std::fmt::Write;

const ROWS: usize = 48;
const NAME_BYTES: usize = 64;

#[derive(Deserialize)]
struct Outcome {
    error: Option<IgnoredAny>,
    execution_state: Option<String>,
    #[serde(default, rename = "exit_code", deserialize_with = "exit_failed")]
    exit_failed: bool,
}

fn exit_failed<'de, D: Deserializer<'de>>(value: D) -> Result<bool, D::Error> {
    Ok(Option::<i32>::deserialize(value)? != Some(0))
}

fn status(record: &Observation) -> char {
    if record.not_dispatched {
        return 'n';
    }
    match record.guest_outcome {
        Some(GuestOutcome::Unconfirmed) => return 'u',
        Some(GuestOutcome::Verified) => return 'v',
        None => {}
    }
    // 字串、陣列與數字也可能是工具直接回傳的結果。只讀取物件的狀態欄位。
    if !record.result.trim_start().starts_with('{') {
        return 'r';
    }
    let Ok(outcome) = serde_json::from_str::<Outcome>(&record.result) else {
        return 'u';
    };
    match outcome.execution_state.as_deref() {
        Some("state_verified" | "already_applied") => 'v',
        Some("outcome_unknown" | "verification_unavailable") => 'u',
        Some("not_dispatched" | "repeated_rejection") => 'n',
        _ if outcome.error.is_some() || outcome.exit_failed => 'f',
        _ => 'r',
    }
}

pub(super) fn page(desktop: &Desktop, request: &str) -> Option<String> {
    let (nonce, tail) = request.split_once('\t')?;
    let (start, thread) = tail.split_once('\t')?;
    let nonce = nonce.parse::<u32>().ok()?;
    let start = start.parse::<usize>().ok()?;
    if !desktop.advanced_home || thread != desktop.current {
        return Some(format!("{nonce}\t{start}\t0\n"));
    }
    let mut rows = String::new();
    let mut total = 0;
    for record in desktop.observations.iter().rev().filter(|record| {
        record.thread == thread
            && !matches!(
                record.name.as_str(),
                "list_tool_results" | "read_tool_result"
            )
    }) {
        if total >= start && total - start < ROWS {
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
            writeln!(rows, "{}\t{scope}\t{name}", status(record)).unwrap();
        }
        total += 1;
    }
    Some(format!("{nonce}\t{start}\t{total}\n{rows}"))
}
