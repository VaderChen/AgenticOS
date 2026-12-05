//! 搜尋一般對話的標題及已保存的訊息。
use super::conversation_export::{default_data_directory, snapshot};
use crate::{agent::utf8_prefix_len, store::Thread};
use anyhow::{Context, Result, ensure};
use regex::{RegexBuilder, escape};
use serde::Serialize;
use std::{
    fmt::Write as _,
    io::{self, Write},
    path::PathBuf,
};

const QUERY_BYTES: usize = 2048;
const PAGE_SIZE: usize = 24;

#[derive(Serialize)]
struct Hit<'a> {
    id: &'a str,
    title: String,
    pinned: bool,
    message: Option<usize>,
    snippet: String,
}

#[derive(Serialize)]
struct Page<'a> {
    hits: Vec<Hit<'a>>,
    next_cursor: Option<usize>,
}

pub(super) fn display(text: &str, bytes: usize) -> String {
    let prefix = &text[..utf8_prefix_len(text, bytes)];
    prefix
        .chars()
        .map(|ch| if ch.is_control() { ' ' } else { ch })
        .collect()
}

fn excerpt(text: &str, hit_start: usize) -> String {
    let start = utf8_prefix_len(text, hit_start.saturating_sub(48));
    let tail = &text[start..];
    let used = utf8_prefix_len(tail, 230);
    let mut result = String::new();
    if start > 0 {
        result.push('…');
    }
    result.push_str(&display(&tail[..used], 230));
    if used < tail.len() {
        result.push('…');
    }
    result
}

pub(super) fn valid_id(id: &str) -> bool {
    !id.is_empty() && id.len() < 24 && !id.chars().any(char::is_control)
}

fn search<'a>(threads: &'a [Thread], query: &str, cursor: usize) -> Result<Page<'a>> {
    ensure!(query.len() <= QUERY_BYTES, "搜尋文字超過 2048 bytes");
    let query = query.trim();
    let pattern = (!query.is_empty())
        .then(|| {
            RegexBuilder::new(&escape(query))
                .case_insensitive(true)
                .build()
        })
        .transpose()?;
    let mut page = Page {
        hits: Vec::with_capacity(PAGE_SIZE),
        next_cursor: None,
    };
    for (offset, thread) in threads.iter().rev().enumerate().skip(cursor) {
        if !valid_id(&thread.id) {
            continue;
        }
        let title = display(&thread.title, 160);
        let (message, snippet) = match &pattern {
            Some(pattern) if !pattern.is_match(&thread.title) => {
                let hit = thread
                    .messages
                    .iter()
                    .enumerate()
                    .rev()
                    .find_map(|(index, message)| {
                        matches!(message.role.as_str(), "user" | "assistant")
                            .then(|| pattern.find(&message.content))
                            .flatten()
                            .map(|found| (index + 1, excerpt(&message.content, found.start())))
                    });
                let Some((number, text)) = hit else {
                    continue;
                };
                (Some(number), text)
            }
            _ => (None, String::new()),
        };
        if page.hits.len() == PAGE_SIZE {
            page.next_cursor = Some(offset);
            break;
        }
        page.hits.push(Hit {
            id: &thread.id,
            title,
            pinned: thread.pinned,
            message,
            snippet,
        });
    }
    Ok(page)
}

pub(super) fn frame(threads: &[Thread], request: &str) -> Result<Option<String>> {
    let mut fields = request.splitn(3, '\t');
    let (Some(serial), Some(cursor), Some(query)) = (fields.next(), fields.next(), fields.next())
    else {
        return Ok(None);
    };
    let (Ok(serial), Ok(cursor)) = (serial.parse::<u32>(), cursor.parse::<usize>()) else {
        return Ok(None);
    };
    if serial == 0 || query.len() > QUERY_BYTES {
        return Ok(None);
    }
    let page = search(threads, query, cursor)?;
    let mut frame = format!(
        "chat-results\t{serial}\t{}\n",
        page.next_cursor.unwrap_or_default()
    );
    for hit in page.hits {
        writeln!(
            frame,
            "{}\t{}\t{}\t{}",
            hit.id,
            hit.message.unwrap_or_default(),
            hit.title,
            hit.snippet
        )?;
    }
    Ok(Some(frame))
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str =
        "用法  agenticos --conversation-search 關鍵字 [--json] [--cursor 索引] [--data-dir 目錄]";
    let query = args.next().context(USAGE)?;
    if matches!(query.as_str(), "--help" | "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (mut json, mut cursor, mut directory) = (false, None, None);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--json" if !json => json = true,
            "--cursor" if cursor.is_none() => cursor = Some(args.next().context(USAGE)?.parse()?),
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            _ => anyhow::bail!("{USAGE}"),
        }
    }
    let directory = match directory {
        Some(path) => path,
        None => default_data_directory()?,
    };
    let data = snapshot(&directory)?;
    let page = search(&data.threads, &query, cursor.unwrap_or_default())?;
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &page)?;
        writeln!(out)?;
    } else {
        for hit in page.hits {
            writeln!(
                out,
                "{}\t{}\t{}\t{}",
                hit.id,
                hit.message.unwrap_or_default(),
                hit.title,
                hit.snippet
            )?;
        }
        if let Some(cursor) = page.next_cursor {
            eprintln!("下一批可加上 --cursor {cursor}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::Message;

    fn thread(id: &str, title: &str, messages: Vec<Message>) -> Thread {
        let mut thread = Thread::default();
        thread.id = id.into();
        thread.title = title.into();
        thread.messages = messages;
        thread
    }

    #[test]
    fn search_matches_titles_and_original_message_positions() -> Result<()> {
        let message = |role: &str, content: String| Message {
            role: role.into(),
            content,
        };
        let threads = [
            thread("title", "RÉSUMÉ 進度", vec![]),
            thread(
                "content",
                "例行紀錄",
                vec![
                    message("system", "résumé 專屬系統提示".into()),
                    message(
                        "assistant",
                        format!("{}\nrésumé 交付\t完成", "歷史".repeat(100)),
                    ),
                ],
            ),
            thread("hidden", "", vec![message("system", "résumé".into())]),
        ];
        let page = search(&threads, " Résumé ", 0)?;
        assert_eq!(
            page.hits.iter().map(|hit| hit.id).collect::<Vec<_>>(),
            ["content", "title"]
        );
        assert_eq!(page.hits[0].message, Some(2));
        assert_eq!(page.hits[1].message, None);
        assert!(page.hits[0].snippet.starts_with('…'));
        assert!(page.hits[0].snippet.contains("résumé 交付 完成"));
        assert!(search(&threads, "[.", 0)?.hits.is_empty());
        Ok(())
    }

    #[test]
    fn cursor_resumes_at_the_first_match_of_the_next_page() -> Result<()> {
        let threads: Vec<_> = (0..74)
            .map(|i| {
                thread(
                    &format!("id{i}"),
                    if i % 2 == 0 { "定位" } else { "其他" },
                    vec![],
                )
            })
            .collect();
        let first = search(&threads, "定位", 0)?;
        let cursor = first.next_cursor.unwrap();
        let second = search(&threads, "定位", cursor)?;
        assert_eq!(first.hits.len(), 24);
        assert_eq!(first.hits[0].id, "id72");
        assert_eq!(second.hits[0].id, "id24");
        assert_eq!(second.hits.len(), 13);
        assert!(second.next_cursor.is_none());
        let response = frame(&threads, &format!("7\t{cursor}\t定位"))?.unwrap();
        assert!(response.starts_with("chat-results\t7\t0\nid24\t0\t定位\t\n"));
        Ok(())
    }
}
