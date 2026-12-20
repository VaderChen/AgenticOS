use super::conversation_export::{default_data_directory, snapshot};
use crate::store::Message;
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::PathBuf,
};

pub(super) const PAGE_SIZE: usize = 24;

#[derive(Clone, Copy)]
pub(super) enum Position {
    Latest,
    Through(usize),
    Before(usize),
    After(usize),
}

#[derive(Clone, Copy)]
pub(super) struct Bounds {
    pub(super) first: usize,
    pub(super) last: usize,
    pub(super) older: bool,
    pub(super) newer: bool,
}

#[derive(Serialize)]
pub(super) struct Item<'a> {
    pub(super) index: usize,
    #[serde(skip_serializing_if = "Option::is_none")]
    timestamp_ms: Option<u64>,
    #[serde(flatten)]
    pub(super) message: &'a Message,
}

pub(super) fn page(messages: &[Message], position: Position, limit: usize) -> Vec<Item<'_>> {
    fn visible((i, message): (usize, &Message)) -> Option<Item<'_>> {
        message.visible().then_some(Item {
            index: i + 1,
            timestamp_ms: None,
            message,
        })
    }
    if let Position::After(anchor) = position {
        return messages
            .iter()
            .enumerate()
            .skip(anchor)
            .filter_map(visible)
            .take(limit)
            .collect();
    }
    let end = match position {
        Position::Through(anchor) => anchor,
        Position::Before(anchor) => anchor.saturating_sub(1),
        _ => messages.len(),
    };
    let mut page: Vec<_> = messages[..end.min(messages.len())]
        .iter()
        .enumerate()
        .rev()
        .filter_map(visible)
        .take(limit)
        .collect();
    page.reverse();
    page
}

pub(super) fn bounds(messages: &[Message], page: &[Item<'_>]) -> Option<Bounds> {
    let first = page.first()?.index;
    let last = page.last()?.index;
    Some(Bounds {
        first,
        last,
        older: messages[..first - 1].iter().rev().any(Message::visible),
        newer: messages[last..].iter().any(Message::visible),
    })
}

pub(super) fn next_position(bounds: Bounds, direction: &str) -> Option<Position> {
    match direction {
        "older" if bounds.older => Some(Position::Before(bounds.first)),
        "newer" if bounds.newer => Some(Position::After(bounds.last)),
        "latest" if bounds.newer => Some(Position::Latest),
        _ => None,
    }
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --conversation-history [--current | 對話識別碼] [--before 訊息索引 | --after 訊息索引] [--limit 1–24] [--data-dir 目錄] [--json]";
    let (mut id, mut directory, mut position, mut limit) = (None, None, None, None);
    let mut json = false;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            "--json" if !json => json = true,
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            "--limit" if limit.is_none() => {
                let n: usize = args.next().context(USAGE)?.parse().context(USAGE)?;
                ensure!((1..=PAGE_SIZE).contains(&n), "{USAGE}");
                limit = Some(n);
            }
            "--before" | "--after" if position.is_none() => {
                let anchor: usize = args.next().context(USAGE)?.parse().context(USAGE)?;
                ensure!(anchor > 0, "訊息索引從 1 開始");
                position = Some(if arg == "--before" {
                    Position::Before(anchor)
                } else {
                    Position::After(anchor)
                });
            }
            "--current" if id.is_none() => id = Some(arg),
            _ if id.is_none() && super::conversation_search::valid_id(&arg) => id = Some(arg),
            _ => anyhow::bail!("{USAGE}"),
        }
    }
    let data = snapshot(&directory.map_or_else(default_data_directory, Ok)?)?;
    let id = match id.as_deref() {
        Some(id) if id != "--current" => id,
        _ => &data.current,
    };
    let thread = data
        .threads
        .iter()
        .find(|thread| thread.id == id)
        .context("找不到對話")?;
    if let Some(Position::Before(index) | Position::After(index)) = position {
        ensure!(
            thread.messages.get(index - 1).is_some_and(Message::visible),
            "找不到這則訊息，請從目前的對話紀錄取得索引"
        );
    }
    let mut page = page(
        &thread.messages,
        position.unwrap_or(Position::Latest),
        limit.unwrap_or(PAGE_SIZE),
    );
    let bounds = bounds(&thread.messages, &page);
    let before = bounds.filter(|b| b.older).map(|b| b.first);
    let after = bounds.filter(|b| b.newer).map(|b| b.last);
    let mut out = io::stdout().lock();
    if json {
        for item in &mut page { item.timestamp_ms = thread.message_time_ms(item.index); }
        #[derive(Serialize)]
        struct Report<'a> {
            thread_id: &'a str,
            archived: bool,
            messages: Vec<Item<'a>>,
            next_before: Option<usize>,
            next_after: Option<usize>,
        }
        serde_json::to_writer(
            &mut out,
            &Report {
                thread_id: &thread.id,
                archived: thread.archived,
                messages: page,
                next_before: before,
                next_after: after,
            },
        )?;
        writeln!(out)?;
    } else {
        for item in page {
            let role = if item.message.role == "user" {
                "你"
            } else {
                "助理"
            };
            writeln!(out, "#{} · {role}\n{}\n", item.index, item.message.content)?;
        }
        if let Some(before) = before {
            eprintln!("較早訊息可加上 --before {before}");
        }
        if let Some(after) = after {
            eprintln!("較新訊息可加上 --after {after}");
        }
    }
    Ok(())
}
