use crate::{
    agent::utf8_prefix_len,
    store::{GuestOutcome, Observation},
    tool_outcome::ToolOutcome,
    wire::Wire,
};
use anyhow::{Result, ensure};
use serde::{Deserialize, Serialize};
use std::borrow::Cow;
use std::ops::Range;

const QUERY_BYTES: usize = 256;
const MATCHES_PER_PAGE: usize = 4;
const SIDE_BYTES: usize = 48;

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

fn validate(result: &str, query: &str, offset: usize) -> Result<()> {
    ensure!(
        !query.is_empty() && query.len() <= QUERY_BYTES,
        "工具結果搜尋片段須為 1 至 {QUERY_BYTES} 位元組"
    );
    ensure!(
        result.is_char_boundary(offset),
        "請使用工具提供的 UTF-8 位元組位置"
    );
    Ok(())
}

pub(crate) fn locate(
    result: &str,
    query: &str,
    offset: usize,
    reverse: bool,
) -> Result<Option<Range<usize>>> {
    validate(result, query, offset)?;
    let start = if reverse {
        result[..offset].match_indices(query).last().map(|(i, _)| i)
    } else {
        result[offset..].find(query).map(|i| offset + i)
    };
    Ok(start.map(|i| i..i + query.len()))
}

pub(crate) fn search<'a>(result: &'a str, query: &str, offset: usize) -> Result<MatchPage<'a>> {
    validate(result, query, offset)?;
    let mut occurrences = result[offset..].match_indices(query);
    let matches = occurrences
        .by_ref()
        .take(MATCHES_PER_PAGE)
        .map(|(start, matched)| {
            let offset = offset + start;
            let end_offset = offset + matched.len();
            let excerpt_offset = utf8_prefix_len(result, offset.saturating_sub(SIDE_BYTES));
            let excerpt_end = utf8_prefix_len(result, end_offset.saturating_add(SIDE_BYTES));
            Match {
                offset,
                end_offset,
                excerpt_offset,
                excerpt: result[excerpt_offset..excerpt_end].into(),
            }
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
