//! 搜尋一般對話的標題及已保存的訊息。
use super::conversation_export::{default_data_directory, snapshot};
use crate::{
    agent::utf8_prefix_len,
    store::{Message, Thread},
};
use anyhow::{Context, Result, ensure};
use regex::{Regex, RegexBuilder, escape};
use serde::Serialize;
use std::{
    fmt::Write as _,
    io::{self, Write},
    ops::Range,
    path::PathBuf,
    sync::LazyLock,
};

const QUERY_BYTES: usize = 2048;
const PAGE_SIZE: usize = 24;
const RECALL_PAGE: usize = 6;
const RECALL_SCAN_BYTES: usize = 512 * 1024;

#[derive(Serialize)]
pub(crate) struct ConversationExcerpt<'a> {
    message_index: usize,
    role: &'a str,
    excerpt: String,
    #[serde(skip)]
    pub(crate) matched: bool,
}

fn recall_anchors(question: &str) -> Result<Vec<(Regex, bool)>> {
    static ANCHOR: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r"`([^`\r\n]{2,64})`|「([^」\r\n]{2,64})」|『([^』\r\n]{2,64})』|[A-Za-z0-9][A-Za-z0-9_.:/-]{2,95}")
            .expect("對話引用格式有效")
    });
    let question = &question[..utf8_prefix_len(question, QUERY_BYTES)];
    let mut anchors = Vec::new();
    let mut seen = Vec::new();
    for captures in ANCHOR.captures_iter(question) {
        let quoted = (1..=3).find_map(|index| captures.get(index));
        let term = if let Some(quoted) = quoted {
            quoted.as_str().trim()
        } else {
            captures.get(0).unwrap().as_str().trim_end_matches(['.', ':', '/', '-'])
        };
        if quoted.is_none() && (!term.bytes().any(|byte| byte.is_ascii_alphabetic())
            || !term.bytes().any(|byte| byte.is_ascii_digit() || matches!(byte, b'_' | b'.' | b'/')))
        {
            continue;
        }
        if term.chars().count() < 3 || term.len() > 96 || seen.iter().any(|old: &&str| old.eq_ignore_ascii_case(term)) {
            continue;
        }
        seen.push(term);
        anchors.push((case_insensitive_literal(term)?, quoted.is_none()));
        if anchors.len() == 4 { break; }
    }
    Ok(anchors)
}

fn anchor_position(pattern: &Regex, exact_token: bool, text: &str) -> Option<usize> {
    let token_byte = |byte: &u8| byte.is_ascii_alphanumeric() || matches!(*byte, b'_' | b'-');
    pattern.find_iter(text).find(|hit| !exact_token || (
        !hit.start().checked_sub(1).and_then(|before| text.as_bytes().get(before)).is_some_and(token_byte)
        && !text.as_bytes().get(hit.end()).is_some_and(token_byte)
    )).map(|hit| hit.start())
}

pub(crate) fn earlier_excerpts<'a>(messages: &'a [Message], omitted: Range<usize>, question: &str) -> Result<Vec<ConversationExcerpt<'a>>> {
    let anchors = recall_anchors(question)?;
    if anchors.is_empty() { return Ok(Vec::new()); }
    let mut upper = omitted.end;
    let mut remaining = RECALL_SCAN_BYTES;
    let mut best = Vec::new();
    let mut best_score = 0;
    while upper > omitted.start && remaining > 0 {
        let mut first = upper - 1;
        if !messages[first].visible() { upper = first; continue; }
        if messages[first].role == "assistant" && first > omitted.start && messages[first - 1].role == "user" {
            first -= 1;
        }
        let exchange = &messages[first..upper];
        upper = first;
        let mut positions = [None; 2];
        let mut score = 0;
        for (index, message) in exchange.iter().enumerate() {
            let used = utf8_prefix_len(&message.content, remaining.min(16 * 1024));
            remaining -= used;
            let text = &message.content[..used];
            for (bit, (pattern, exact_token)) in anchors.iter().enumerate() {
                if let Some(position) = anchor_position(pattern, *exact_token, text) {
                    positions[index].get_or_insert(position);
                    score |= 1u8 << bit;
                }
            }
        }
        if score.count_ones() > best_score {
            best_score = score.count_ones();
            best = exchange.iter().enumerate().map(|(index, message)| ConversationExcerpt {
                message_index: first + index + 1,
                role: &message.role,
                excerpt: excerpt(&message.content, positions[index].unwrap_or(0)).1,
                matched: positions[index].is_some(),
            }).collect();
            if best_score as usize == anchors.len() { break; }
        }
    }
    Ok(best)
}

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

fn excerpt(text: &str, hit_start: usize) -> (usize, String) {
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
    (start, result)
}

fn keywords(query: &str) -> Result<Vec<Regex>> {
    ensure!(query.len() <= QUERY_BYTES, "搜尋文字超過 2048 bytes");
    let mut patterns = Vec::new();
    for term in query.split_whitespace() {
        ensure!(patterns.len() < 8, "請使用一至八個關鍵字");
        patterns.push(case_insensitive_literal(term)?);
    }
    ensure!(!patterns.is_empty(), "請提供搜尋關鍵字");
    Ok(patterns)
}

fn recall_hit(index: usize, role: &str, text: &str, position: usize) -> serde_json::Value {
    let (start, snippet) = excerpt(text, position);
    serde_json::json!({
        "role": role, "snippet": snippet, "read_cursor": format!("{index}:{start}"),
    })
}

/// 列出本次對話的相符訊息。位置沿用 read_conversation 的反向訊息索引。
pub(crate) fn message_matches<'a>(
    rows: impl Iterator<Item = (&'a str, &'a str)>,
    query: &str,
    skip: usize,
) -> Result<serde_json::Value> {
    let patterns = keywords(query)?;
    let mut hits = Vec::new();
    let mut next_cursor = None;
    for (index, (role, text)) in rows.enumerate().skip(skip) {
        if !matches!(role, "user" | "assistant") {
            continue;
        }
        let Some(found) = patterns[0].find(text) else { continue };
        if !patterns[1..].iter().all(|pattern| pattern.is_match(text)) {
            continue;
        }
        if hits.len() == RECALL_PAGE {
            next_cursor = Some(format!("matches:{index}"));
            break;
        }
        hits.push(recall_hit(index, role, text, found.start()));
    }
    Ok(serde_json::json!({ "hits": hits, "next_cursor": next_cursor }))
}

/// 以緊鄰的提問及回答為單位，在原文上搜尋，避免串接長訊息或跨輪湊出關鍵字。
pub(crate) fn turn_matches<'a>(
    rows: impl Iterator<Item = (&'a str, &'a str)>,
    query: &str,
    skip: usize,
) -> Result<serde_json::Value> {
    let patterns = keywords(query)?;
    let mut rows = rows.enumerate().skip(skip).peekable();
    let mut hits = Vec::new();
    let mut next_cursor = None;
    while let Some((reply_index, (role, reply))) = rows.next() {
        if role != "assistant" {
            continue;
        }
        let Some((question_index, (_, question))) = rows.next_if(|(_, (role, _))| *role == "user")
        else {
            continue;
        };
        let mut question_anchor = None;
        let mut reply_anchor = None;
        let matched = patterns.iter().all(|pattern| {
            let q = pattern.find(question);
            let r = pattern.find(reply);
            if let Some(hit) = q {
                question_anchor.get_or_insert(hit.start());
            }
            if let Some(hit) = r {
                reply_anchor.get_or_insert(hit.start());
            }
            q.is_some() || r.is_some()
        });
        if !matched {
            continue;
        }
        if hits.len() == RECALL_PAGE {
            next_cursor = Some(format!("turns:{reply_index}"));
            break;
        }
        hits.push(serde_json::json!({
            "question": recall_hit(question_index, "user", question, question_anchor.unwrap_or(0)),
            "reply": recall_hit(reply_index, "assistant", reply, reply_anchor.unwrap_or(0)),
        }));
    }
    Ok(serde_json::json!({ "hits": hits, "next_cursor": next_cursor }))
}

pub fn valid_id(id: &str) -> bool {
    !id.is_empty() && id.len() < 24 && !id.chars().any(char::is_control)
}

fn case_insensitive_literal(text: &str) -> Result<Regex, regex::Error> {
    RegexBuilder::new(&escape(text)).case_insensitive(true).build()
}

pub(crate) fn literal_pattern(query: &str) -> Result<Option<Regex>> {
    ensure!(query.len() <= QUERY_BYTES, "搜尋文字超過 2048 bytes");
    let query = query.trim();
    Ok((!query.is_empty())
        .then(|| case_insensitive_literal(query))
        .transpose()?)
}

fn search<'a>(threads: &'a [Thread], query: &str, cursor: usize) -> Result<Page<'a>> {
    let pattern = literal_pattern(query)?;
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
                            .map(|found| (index + 1, excerpt(&message.content, found.start()).1))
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
    fn keyword_recall_pages_messages_and_returns_readable_byte_positions() -> Result<()> {
        let content = format!("韌體測試 {}[P10] 交付", "繁體中文".repeat(100));
        let mut rows = vec![("system", content.as_str()), ("user", "韌體測試 P10")];
        rows.extend(std::iter::repeat_n(("assistant", content.as_str()), 8));
        let query = "[p10]　韌體";
        let first = message_matches(rows.iter().copied(), query, 0)?;
        let hits = first["hits"].as_array().unwrap();
        assert_eq!(hits.len(), 6);
        for (n, hit) in hits.iter().enumerate() {
            assert_eq!(hit["role"], "assistant");
            assert!(hit["snippet"].as_str().unwrap().contains("[P10] 交付"));
            let (index, start) = hit["read_cursor"].as_str().unwrap().split_once(':').unwrap();
            assert_eq!(index.parse::<usize>()?, n + 2);
            assert!(content[start.parse::<usize>()?..].ends_with("[P10] 交付"));
        }
        assert_eq!(first["next_cursor"], "matches:8");
        let last = message_matches(rows.iter().copied(), query, 8)?;
        assert_eq!(last["hits"].as_array().unwrap().len(), 2);
        assert!(last["next_cursor"].is_null());
        assert!(message_matches(rows.iter().copied(), "　", 0).is_err());
        assert!(message_matches(rows.iter().copied(), "1 2 3 4 5 6 7 8 9", 0).is_err());
        assert!(message_matches(rows.iter().copied(), &"a".repeat(2049), 0).is_err());
        Ok(())
    }

    #[test]
    fn turn_recall_keeps_pairs_together_across_pages_and_role_boundaries() -> Result<()> {
        let question = format!("{} [P10] 電源測試", "前言🌊".repeat(80));
        let answer = format!("{}更新韌體", "測試紀錄".repeat(120));
        let mut rows = vec![
            ("user", "[P10] 未回覆"),
            ("assistant", "韌體"),
            ("system", "設定"),
            ("user", "[P10]"),
            ("assistant", "韌體"),
            ("user", "別輪問題"),
        ];
        for _ in 0..8 {
            rows.extend([("assistant", answer.as_str()), ("user", question.as_str())]);
        }
        let query = "韌體　[p10]";
        assert!(
            message_matches(rows.iter().copied(), query, 0)?["hits"]
                .as_array()
                .unwrap()
                .is_empty()
        );
        let first = turn_matches(rows.iter().copied(), query, 0)?;
        assert_eq!(first["hits"].as_array().unwrap().len(), 6);
        assert_eq!(first["next_cursor"], "turns:18");
        let second = turn_matches(rows.iter().copied(), query, 18)?;
        assert_eq!(second["hits"].as_array().unwrap().len(), 2);
        assert!(second["next_cursor"].is_null());
        for (n, hit) in first["hits"]
            .as_array()
            .unwrap()
            .iter()
            .chain(second["hits"].as_array().unwrap())
            .enumerate()
        {
            for (side, marker, index) in [
                ("question", "[P10]", 7 + n * 2),
                ("reply", "韌體", 6 + n * 2),
            ] {
                let (raw, offset) = hit[side]["read_cursor"]
                    .as_str()
                    .unwrap()
                    .split_once(':')
                    .unwrap();
                assert_eq!(raw.parse::<usize>()?, index);
                let (role, original) = rows[index];
                assert_eq!(hit[side]["role"], role);
                let snippet = hit[side]["snippet"].as_str().unwrap();
                assert!(snippet.contains(marker));
                assert!(
                    original[offset.parse::<usize>()?..].starts_with(snippet.trim_matches('…'))
                );
            }
        }
        let one_side = turn_matches(
            [("assistant", "已完成"), ("user", "[P10] 韌體")].into_iter(),
            query,
            0,
        )?;
        assert_eq!(one_side["hits"][0]["reply"]["snippet"], "已完成");
        assert!(
            turn_matches(rows.iter().copied(), query, usize::MAX)?["hits"]
                .as_array()
                .unwrap()
                .is_empty()
        );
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
