//! 搜尋一般對話的標題及已保存的訊息。
use super::conversation_export::{default_data_directory, snapshot};
use crate::{
    agent::utf8_prefix_len,
    store::{Message, Thread},
};
use anyhow::{Context, Result, ensure};
use regex::{Regex, RegexBuilder, RegexSet, escape};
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
const RECALL_EDGE_BYTES: usize = 16 * 1024;
const RECALL_ANCHORS: usize = 4;
const NATURAL_ANCHORS: usize = u32::BITS as usize;
const NATURAL_ANCHOR_CHARS: usize = 4;
const MAX_REFERENCES: usize = 2;
const EXCERPT_BYTES: usize = 230;
const EXCERPT_LEAD_BYTES: usize = 48;

#[derive(Serialize)]
pub(crate) struct ConversationExcerpt<'a> {
    message_index: usize,
    role: &'a str,
    excerpt: String,
    pub(crate) read_cursor: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    related_read_cursor: Option<String>,
    #[serde(skip)]
    pub(crate) matched: bool,
}

pub(crate) fn parse_message_cursor(cursor: &str) -> Result<(usize, usize)> {
    let (index, offset) = cursor.strip_prefix("at:").and_then(|position| position.split_once(':'))
        .context("原文位置格式有誤")?;
    let index = index.parse::<usize>()?.checked_sub(1).context("原文位置格式有誤")?;
    Ok((index, offset.parse()?))
}

pub(crate) fn referenced_excerpts<'a>(messages: &'a [Message], question: &str) -> Vec<ConversationExcerpt<'a>> {
    static REFERENCE: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r"at:[0-9]{1,20}:[0-9]{1,20}").expect("訊息位置格式有效")
    });
    let window = &question[..utf8_prefix_len(question, QUERY_BYTES)];
    let attached = |byte: &u8| byte.is_ascii_alphanumeric() || matches!(*byte, b':' | b'_' | b'-' | b'/' | b'@');
    let mut result: Vec<ConversationExcerpt<'_>> = Vec::new();
    for found in REFERENCE.find_iter(window) {
        if found.start().checked_sub(1).and_then(|before| question.as_bytes().get(before)).is_some_and(attached)
            || question.as_bytes().get(found.end()).is_some_and(attached)
        {
            continue;
        }
        let Ok((index, offset)) = parse_message_cursor(found.as_str()) else { continue; };
        let Some(message) = messages.get(index).filter(|message| {
            message.visible() && message.content.is_char_boundary(offset)
        }) else { continue; };
        let related = if message.role == "assistant" {
            index.checked_sub(1).filter(|&previous| messages[previous].role == "user")
        } else {
            messages.get(index+1).filter(|next| next.role == "assistant").map(|_| index+1)
        };
        let source = ConversationExcerpt {
            message_index: index+1,
            role: &message.role,
            excerpt: excerpt_at(&message.content, offset),
            read_cursor: format!("at:{}:{offset}", index+1),
            related_read_cursor: related.map(|index| format!("at:{}:0", index+1)),
            matched: true,
        };
        if result.iter().any(|old| old.read_cursor == source.read_cursor) {
            continue;
        }
        result.push(source);
        if result.len() == MAX_REFERENCES { break; }
    }
    result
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
        if term.starts_with("at:") || term.chars().count() < 3 || term.len() > 96
            || seen.iter().any(|old: &&str| old.eq_ignore_ascii_case(term)) {
            continue;
        }
        seen.push(term);
        anchors.push((case_insensitive_literal(term)?, quoted.is_none()));
        if anchors.len() == RECALL_ANCHORS { break; }
    }
    Ok(anchors)
}

fn anchor_position(pattern: &Regex, exact_token: bool, text: &str, range: Range<usize>) -> Option<usize> {
    let token_byte = |byte: &u8| byte.is_ascii_alphanumeric() || matches!(*byte, b'_' | b'-');
    pattern.find_iter(&text[range.clone()]).find_map(|hit| {
        let start = range.start + hit.start();
        let end = range.start + hit.end();
        (!exact_token || (
            !start.checked_sub(1).and_then(|before| text.as_bytes().get(before)).is_some_and(token_byte)
            && !text.as_bytes().get(end).is_some_and(token_byte)
        )).then_some(start)
    })
}

fn recall_windows(text: &str, remaining: &mut usize) -> [Range<usize>; 2] {
    let budget = (*remaining).min(2 * RECALL_EDGE_BYTES);
    let windows = if text.len() <= budget {
        [0..text.len(), 0..0]
    } else {
        let head = utf8_prefix_len(text, budget / 2);
        let mut tail = text.len() - (budget - head);
        while !text.is_char_boundary(tail) {
            tail += 1;
        }
        [0..head, tail..text.len()]
    };
    *remaining -= windows.iter().map(Range::len).sum::<usize>();
    windows
}

fn recall_hits(
    text: &str,
    remaining: &mut usize,
    anchors: &[(Regex, bool)],
) -> [Option<usize>; RECALL_ANCHORS] {
    let windows = recall_windows(text, remaining);
    let mut hits = [None; RECALL_ANCHORS];
    for (hit, (pattern, exact)) in hits.iter_mut().zip(anchors) {
        *hit = windows.iter().filter(|range| !range.is_empty())
            .find_map(|range| anchor_position(pattern, *exact, text, range.clone()));
    }
    hits
}

fn omitted_exchanges(messages: &[Message], omitted: Range<usize>) -> impl Iterator<Item = (usize, &[Message])> {
    let mut upper = omitted.end;
    std::iter::from_fn(move || {
        while upper > omitted.start {
            let mut first = upper - 1;
            if !messages[first].visible() {
                upper = first;
                continue;
            }
            if messages[first].role == "assistant" && first > omitted.start && messages[first - 1].role == "user" {
                first -= 1;
            }
            let exchange = &messages[first..upper];
            upper = first;
            return Some((first, exchange));
        }
        None
    })
}

struct RecallExchange {
    first: usize,
    len: usize,
    anchors: u8,
    hits: [[Option<usize>; RECALL_ANCHORS]; 2],
}

impl RecallExchange {
    fn excerpt<'a>(
        &self,
        messages: &'a [Message],
        index: usize,
        position: Option<usize>,
        related: bool,
    ) -> ConversationExcerpt<'a> {
        let message_index = self.first + index + 1;
        let message = &messages[message_index - 1];
        let (offset, excerpt) = excerpt(&message.content, position.unwrap_or(0));
        ConversationExcerpt {
            message_index,
            role: &message.role,
            excerpt,
            read_cursor: format!("at:{message_index}:{offset}"),
            related_read_cursor: (related && self.len == 2)
                .then(|| format!("at:{}:0", self.first + (1 - index) + 1)),
            matched: position.is_some(),
        }
    }

    fn matching_excerpt<'a>(&self, messages: &'a [Message], anchors: u8) -> ConversationExcerpt<'a> {
        let positions = |index: usize| {
            self.hits[index].iter().enumerate()
                .filter_map(move |(bit, &pos)| pos.filter(|_| anchors & (1 << bit) != 0))
        };
        let index = usize::from(self.len == 2 && positions(1).count() >= positions(0).count());
        self.excerpt(messages, index, positions(index).next(), true)
    }
}

fn natural_terms(question: &str) -> Vec<&str> {
    static TERMS: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r"[\p{Han}\p{Hiragana}\p{Katakana}\p{Hangul}]{2,}|(?-u:\b)[A-Za-z]{4,48}(?-u:\b)")
            .expect("對話自然語句字組規則有效")
    });
    static ENGLISH_FILLER: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(concat!(
            r"(?i)^(?:about|after|again|also|another|before|been|being|both|could|",
            r"decide|decided|decision|decisions|does|doing|done|",
            r"earlier|each|even|find|from|have|having|here|into|just|last|latest|like|many|most|",
            r"other|please|previous|rather|recall|remember|review|same|should|since|some|such|tell|",
            r"than|that|their|them|then|there|these|they|this|those|through|very|want|were|what|",
            r"when|where|which|while|will|with|within|would|your|yours)$"
        )).expect("英文常用語格式有效")
    });
    let window = &question[..utf8_prefix_len(question, QUERY_BYTES)];
    let mut terms = Vec::new();
    let mut english = 0;
    for span in TERMS.find_iter(window) {
        let text = span.as_str();
        if text.is_ascii() {
            if english < NATURAL_ANCHORS / 2
                && !question.as_bytes().get(span.end()).copied().is_some_and(ascii_word)
                && !ENGLISH_FILLER.is_match(text)
                && !terms.iter().any(|old: &&str| old.eq_ignore_ascii_case(text))
            {
                terms.push(text);
                english += 1;
                if terms.len() == NATURAL_ANCHORS { break; }
            }
            continue;
        }
        let minimum = if text.chars().all(|ch| ('가'..='힣').contains(&ch)) {
            text.chars().count().min(NATURAL_ANCHOR_CHARS)
        } else {
            NATURAL_ANCHOR_CHARS
        };
        let starts = text.char_indices().map(|(offset, _)| offset);
        let ends = starts.clone().chain([text.len()]).skip(minimum);
        for (start, end) in starts.zip(ends) {
            let group = &text[start..end];
            if !terms.contains(&group) {
                terms.push(group);
                if terms.len() == NATURAL_ANCHORS { return terms; }
            }
        }
    }
    terms
}

fn ascii_word(byte: u8) -> bool {
    byte.is_ascii_alphanumeric() || byte == b'_'
}

fn natural_windows(text: &str, remaining: &mut usize) -> [Range<usize>; 2] {
    recall_windows(text, remaining).map(|mut range| {
        let bytes = text.as_bytes();
        // 搜尋窗可能切過英文單字。略過窗邊的不完整單字，避免字首或字尾偽命中。
        if range.start > 0 && ascii_word(bytes[range.start - 1]) {
            while range.start < range.end && ascii_word(bytes[range.start]) {
                range.start += 1;
            }
        }
        if bytes.get(range.end).copied().is_some_and(ascii_word) {
            while range.start < range.end && ascii_word(bytes[range.end - 1]) {
                range.end -= 1;
            }
        }
        range
    })
}

fn natural_position(text: &str, windows: &[Range<usize>; 2], term: &str) -> Option<usize> {
    windows.iter().find_map(|range| {
        let window = &text[range.clone()];
        if !term.is_ascii() {
            return window.find(term).map(|offset| range.start + offset);
        }
        let bytes = window.as_bytes();
        let width = term.len();
        bytes.windows(width).enumerate().find_map(|(offset, word)| {
            ((offset == 0 || !ascii_word(bytes[offset - 1]))
                && word.eq_ignore_ascii_case(term.as_bytes())
                && !bytes.get(offset + width).copied().is_some_and(ascii_word))
                .then_some(range.start + offset)
        })
    })
}

fn natural_mask(text: &str, windows: &[Range<usize>; 2], patterns: &RegexSet) -> u32 {
    windows.iter().fold(0, |mut mask, range| {
        for i in patterns.matches(&text[range.clone()]).iter() {
            mask |= 1 << i;
        }
        mask
    })
}

fn natural_excerpts<'a>(
    messages: &'a [Message],
    omitted: Range<usize>,
    question: &str,
    mut remaining: usize,
) -> Result<Vec<ConversationExcerpt<'a>>> {
    if remaining == 0 {
        return Ok(Vec::new());
    }
    let mut terms = natural_terms(question);
    if terms.len() < 2 { return Ok(Vec::new()); }
    let mut retained = messages[omitted.end..].iter().rev().chain(messages[..omitted.start].iter().rev())
        .filter(|message| message.visible());
    if let Some(message) = retained.next() {
        let windows = natural_windows(&message.content, &mut remaining);
        // 近期原文已有線索時，先用字面比對避免建立不必要的搜尋器。
        terms.retain(|term| natural_position(&message.content, &windows, term).is_none());
        if terms.len() < 2 { return Ok(Vec::new()); }
    }
    let patterns = RegexSet::new(terms.iter().map(|term| {
        let literal = escape(term);
        if term.is_ascii() {
            format!(r"(?i-u:\b{literal}\b)")
        } else {
            literal
        }
    }))?;
    let mut missing = u32::MAX >> (NATURAL_ANCHORS - terms.len());
    // 前綴或近期問答已經提供的線索不用再到舊紀錄搜尋。
    for message in retained {
        let windows = natural_windows(&message.content, &mut remaining);
        missing &= !natural_mask(&message.content, &windows, &patterns);
        if missing.count_ones() < 2 || remaining == 0 { return Ok(Vec::new()); }
    }
    let mut best = None;
    let mut best_score = 1;
    for (first, exchange) in omitted_exchanges(messages, omitted) {
        if remaining == 0 { break; }
        let mut windows: [[Range<usize>; 2]; 2] = std::array::from_fn(|_| [0..0, 0..0]);
        let mut masks = [0; 2];
        for (i, message) in exchange.iter().enumerate() {
            windows[i] = natural_windows(&message.content, &mut remaining);
            masks[i] = natural_mask(&message.content, &windows[i], &patterns) & missing;
        }
        let score = (masks[0] | masks[1]).count_ones();
        if score <= best_score { continue; }
        best_score = score;
        best = Some((first, masks, windows, exchange));
        if score == missing.count_ones() { break; }
    }
    let Some((first, masks, windows, exchange)) = best else { return Ok(Vec::new()); };
    let record = RecallExchange { first, len: exchange.len(), anchors: 0, hits: [[None; RECALL_ANCHORS]; 2] };
    // 同樣能取回原文。優先保留實際命中片段，未命中的配對訊息沿用開頭。
    let mut result = Vec::with_capacity(exchange.len());
    for (index, message) in exchange.iter().enumerate() {
        let position = terms.iter().enumerate().filter(|(bit, _)| masks[index] & (1 << bit) != 0)
            .filter_map(|(_, term)| natural_position(&message.content, &windows[index], term)).min();
        result.push(record.excerpt(messages, index, position, true));
    }
    Ok(result)
}

// 只補回最近一份編號清單中的指定項目，避免把舊清單當成目前的選項。
fn numbered_excerpt<'a>(
    messages: &'a [Message], omitted: Range<usize>, question: &str,
) -> Option<ConversationExcerpt<'a>> {
    static REQUEST: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r"(?i)第\s*([一二三四五六七八九十]|[1-9][0-9]?)\s*(?:項|点|點|個|步|條|项|个|条|番|是|[，。]|$)|\b(?:item|option|step)\s*#?([1-9][0-9]?)\b").unwrap()
    });
    static ENTRY: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(r"^\s*(?:\*\*)?([1-9][0-9]?|[一二三四五六七八九十])(?:[、）)]|[.．](?:\s|\*\*|$))").unwrap()
    });
    let number = |value: &str| value.parse::<usize>().ok().or_else(|| {
        "一二三四五六七八九十".chars().position(|c| value.starts_with(c)).map(|i| i + 1)
    });
    let mut requests = REQUEST.captures_iter(&question[..utf8_prefix_len(question, QUERY_BYTES)]);
    let request = requests.next()?;
    let wanted = number(request.get(1).or_else(|| request.get(2))?.as_str())?;
    if requests.next().is_some() { return None; }
    let mut remaining = RECALL_SCAN_BYTES;
    for index in (omitted.start..messages.len()).rev() {
        let message = &messages[index];
        if !message.visible() { continue; }
        let text = &message.content;
        remaining = remaining.checked_sub(text.len())?;
        let mut fence = None;
        let mut count = 0;
        let mut hit = None;
        let mut offset = 0;
        for line in text.split_inclusive('\n') {
            let start = offset;
            offset += line.len();
            let trimmed = line.trim_start();
            if let Some(marker) = fence {
                if trimmed.starts_with(marker) { fence = None; }
                continue;
            }
            if trimmed.starts_with("```") || trimmed.starts_with("~~~") {
                fence = Some(&trimmed[..3]);
                continue;
            }
            let Some(entry) = ENTRY.captures(line) else { continue; };
            let n = number(&entry[1])?;
            if n == 1 {
                count = 0;
                hit = None;
            }
            if n != count + 1 { continue; }
            count = n;
            if n == wanted { hit = Some(start); }
        }
        if count >= 2 {
            if !omitted.contains(&index) { return None; }
            let source = RecallExchange { first: index, len: 1, anchors: 0, hits: [[None; RECALL_ANCHORS]; 2] };
            return Some(source.excerpt(messages, 0, Some(hit?), false));
        }
    }
    None
}

pub(crate) fn earlier_excerpts<'a>(messages: &'a [Message], omitted: Range<usize>, question: &str) -> Result<Vec<ConversationExcerpt<'a>>> {
    if let Some(item) = numbered_excerpt(messages, omitted.clone(), question) {
        return Ok(vec![item]);
    }
    let anchors = recall_anchors(question)?;
    if anchors.is_empty() { return natural_excerpts(messages, omitted, question, RECALL_SCAN_BYTES); }
    let mut remaining = RECALL_SCAN_BYTES;
    let mut candidates: [Option<RecallExchange>; 1 << RECALL_ANCHORS] = std::array::from_fn(|_| None);
    for (first, exchange) in omitted_exchanges(messages, omitted.clone()) {
        if remaining == 0 { break; }
        let mut record = RecallExchange { first, len: exchange.len(), anchors: 0, hits: [[None; RECALL_ANCHORS]; 2] };
        for (hits, message) in record.hits.iter_mut().zip(exchange) {
            *hits = recall_hits(&message.content, &mut remaining, &anchors);
            for (bit, hit) in hits.iter().enumerate() {
                if hit.is_some() {
                    record.anchors |= 1 << bit;
                }
            }
        }
        let matched = record.anchors;
        if matched != 0 {
            // 由近到遠搜尋，對相同線索組合只保留最新一輪。
            candidates[usize::from(matched)].get_or_insert(record);
            if matched.count_ones() as usize == anchors.len() { break; }
        }
    }
    let matches = candidates.iter().flatten();
    let Some(best) = matches.clone().max_by_key(|record| (record.anchors.count_ones(), record.first)) else {
        if anchors.iter().all(|(_, technical)| *technical) {
            return natural_excerpts(messages, omitted, question, remaining);
        }
        return Ok(Vec::new());
    };
    let pairs = matches.clone().flat_map(|older| {
        matches.clone().filter(move |newer| older.first < newer.first)
            .map(move |newer| (older, newer))
    });
    if let Some((older, newer)) = pairs
        .filter(|(older, newer)| (older.anchors | newer.anchors).count_ones() > best.anchors.count_ones())
        .max_by_key(|(older, newer)| ((older.anchors | newer.anchors).count_ones(), newer.first, older.first))
    {
        return Ok(vec![
            older.matching_excerpt(messages, older.anchors & !newer.anchors),
            newer.matching_excerpt(messages, newer.anchors & !older.anchors),
        ]);
    }
    Ok((0..best.len).map(|index| best.excerpt(messages, index,
        best.hits[index].iter().flatten().copied().next(), false)).collect())
}

pub(crate) fn latest_omitted_exchange(
    messages: &[Message],
    omitted: Range<usize>,
) -> Vec<ConversationExcerpt<'_>> {
    let Some(relative) = messages[omitted.start..].windows(2)
        .rposition(|pair| pair[0].role == "user" && pair[1].role == "assistant") else {
        return Vec::new();
    };
    let first = omitted.start + relative;
    if first + 2 > omitted.end {
        return Vec::new();
    }
    let exchange = RecallExchange { first, len: 2, anchors: 0, hits: [[None; RECALL_ANCHORS]; 2] };
    let mut result = vec![
        exchange.excerpt(messages, 0, None, false),
        exchange.excerpt(messages, 1, None, false),
    ];
    append_tail(messages, &exchange, 1, &mut result);
    result
}

pub(crate) fn task_excerpts(messages: &[Message], first: usize) -> Vec<ConversationExcerpt<'_>> {
    let task = RecallExchange { first, len: 1, anchors: 0, hits: [[None; RECALL_ANCHORS]; 2] };
    let mut result = vec![task.excerpt(messages, 0, None, false)];
    append_tail(messages, &task, 0, &mut result);
    result
}

fn append_tail<'a>(
    messages: &'a [Message], exchange: &RecallExchange, index: usize,
    result: &mut Vec<ConversationExcerpt<'a>>,
) {
    let reply = &messages[exchange.first + index].content;
    // 只在不重疊時加上結尾。從 UTF-8 邊界開始，並保留可查閱原文的位元組位置。
    if reply.len() > EXCERPT_BYTES {
        let mut tail = (reply.len() - EXCERPT_BYTES).max(utf8_prefix_len(reply, EXCERPT_BYTES));
        while !reply.is_char_boundary(tail) { tail += 1; }
        result.push(exchange.excerpt(messages, index, Some(tail + EXCERPT_LEAD_BYTES), false));
    }
}

#[derive(Serialize)]
struct Hit<'a> {
    id: &'a str,
    title: String,
    pinned: bool,
    message: Option<usize>,
    #[serde(skip_serializing_if = "Option::is_none")]
    read_cursor: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    resume_run_id: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    parked_run_id: Option<&'a str>,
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
    let start = utf8_prefix_len(text, hit_start.saturating_sub(EXCERPT_LEAD_BYTES));
    (start, excerpt_at(text, start))
}

fn excerpt_at(text: &str, start: usize) -> String {
    let tail = &text[start..];
    let used = utf8_prefix_len(tail, EXCERPT_BYTES);
    let mut result = String::new();
    if start > 0 {
        result.push('…');
    }
    result.push_str(&display(&tail[..used], EXCERPT_BYTES));
    if used < tail.len() {
        result.push('…');
    }
    result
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

pub fn message_reference(text: &str) -> Option<(&str, usize)> {
    let (id, index) = text.strip_prefix("agenticos:conversation/")?.rsplit_once('#')?;
    let index = index.parse::<usize>().ok().filter(|index| *index > 0)?;
    valid_id(id).then_some((id,index))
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

fn pending_hit<'a>(thread: &'a Thread, pattern: Option<&Regex>, scope: Scope) -> Option<Hit<'a>> {
    let run = match scope {
        Scope::Parked => thread.parked_reply_run()?,
        Scope::Resumable => thread.resumable_run()?,
        _ => return None,
    };
    let question = &thread.messages.last()?.content;
    let matched = pattern.and_then(|pattern| pattern.find(question));
    if matched.is_none() && pattern.is_some_and(|pattern| !pattern.is_match(&thread.title)) {
        return None;
    }
    let (offset, snippet) = matched.map_or_else(
        || (0, excerpt_at(question, 0)),
        |found| excerpt(question, found.start()),
    );
    Some(Hit {
        id: &thread.id,
        title: display(&thread.title, 160),
        pinned: thread.pinned,
        message: None,
        read_cursor: Some(format!("at:{}:{offset}", thread.messages.len())),
        resume_run_id: (scope == Scope::Resumable).then_some(run),
        parked_run_id: (scope == Scope::Parked).then_some(run),
        snippet,
    })
}

fn history_hit<'a>(thread: &'a Thread, pattern: Option<&Regex>) -> Option<Hit<'a>> {
    let (message, snippet, read_cursor) = match pattern {
        Some(pattern) if !pattern.is_match(&thread.title) => {
            let (number, (offset, text)) = thread.messages.iter().enumerate().rev().find_map(|(index,message)| {
                message.visible()
                    .then(|| pattern.find(&message.content))
                    .flatten()
                    .map(|found| (index + 1, excerpt(&message.content, found.start())))
            })?;
            (Some(number), text, Some(format!("at:{number}:{offset}")))
        }
        _ => (None, String::new(), None),
    };
    Some(Hit {
        id: &thread.id,
        title: display(&thread.title, 160),
        pinned: thread.pinned,
        message,
        read_cursor,
        resume_run_id: None,
        parked_run_id: None,
        snippet,
    })
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Scope {
    Active,
    Resumable,
    Parked,
    Archived,
}

impl Scope {
    pub(super) fn from_frame(mode: &str) -> Option<Self> {
        match mode {
            "chats" => Some(Self::Active),
            "parked-chats" => Some(Self::Parked),
            "pending-chats" => Some(Self::Resumable),
            "archived-chats" => Some(Self::Archived),
            _ => None,
        }
    }
}

fn search<'a>(threads: &'a [Thread], query: &str, cursor: usize, scope: Scope) -> Result<Page<'a>> {
    let mut page = Page {
        hits: Vec::with_capacity(PAGE_SIZE),
        next_cursor: None,
    };
    let queue = matches!(scope, Scope::Resumable | Scope::Parked);
    if !queue && let Some((id, index)) = message_reference(query) {
        if cursor == 0
            && let Some(thread) = threads.iter().find(|thread| thread.id == id && thread.archived == (scope == Scope::Archived))
            && let Some(message) = thread.messages.get(index-1).filter(|message| message.visible())
        {
            page.hits.push(Hit {
                id: &thread.id,
                title: display(&thread.title, 160),
                pinned: thread.pinned,
                message: Some(index),
                read_cursor: Some(format!("at:{index}:0")),
                resume_run_id: None,
                parked_run_id: None,
                snippet: excerpt_at(&message.content, 0),
            });
        }
        return Ok(page);
    }
    let pattern = literal_pattern(query)?;
    for (offset, thread) in threads.iter().rev().enumerate().skip(cursor) {
        if thread.archived != (scope == Scope::Archived) || !valid_id(&thread.id) {
            continue;
        }
        let Some(hit) = (if queue { pending_hit(thread, pattern.as_ref(), scope) }
                        else { history_hit(thread, pattern.as_ref()) }) else { continue; };
        if page.hits.len() == PAGE_SIZE {
            page.next_cursor = Some(offset);
            break;
        }
        page.hits.push(hit);
    }
    Ok(page)
}

pub(super) fn frame(threads: &[Thread], request: &str, scope: Scope) -> Result<Option<String>> {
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
    let page = search(threads, query, cursor, scope)?;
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
        "用法  agenticos --conversation-search 關鍵字 [--resumable | --parked | --archived] [--json] [--cursor 索引] [--data-dir 目錄]\n      agenticos --conversation-search --resumable|--parked|--archived [--json] [--cursor 索引] [--data-dir 目錄]";
    let first = args.next().context(USAGE)?;
    if matches!(first.as_str(), "--help" | "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let mut scope = match first.as_str() {
        "--parked" => Scope::Parked,
        "--resumable" => Scope::Resumable,
        "--archived" => Scope::Archived,
        _ => Scope::Active,
    };
    let query = if scope == Scope::Active { &first } else { "" };
    let (mut json, mut cursor, mut directory) = (false, None, None);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--parked" if scope == Scope::Active => scope = Scope::Parked,
            "--resumable" if scope == Scope::Active => scope = Scope::Resumable,
            "--archived" if scope == Scope::Active => scope = Scope::Archived,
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
    let page = search(&data.threads, query, cursor.unwrap_or_default(), scope)?;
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

    #[test]
    fn numbered_follow_up_respects_latest_list_and_ignores_code() {
        let messages = [
            Message { role: "assistant".into(), content: "1. 舊版\n2. 舊方案\n3. 舊項目".into() },
            Message { role: "user".into(), content: "一、保留對話\n二、接續任務\n~~~\n1. 範例\n2. 程式\n~~~".into() },
        ];
        let item = numbered_excerpt(&messages, 0..2, "先做第二項").unwrap();
        assert_eq!(item.message_index, 2);
        assert!(item.excerpt.contains("二、接續任務"));
        assert!(numbered_excerpt(&messages, 0..1, "第二項").is_none());
        for query in ["第三項", "第一項和第二項", "是 Agent", "第 2 版"] {
            assert!(numbered_excerpt(&messages, 0..2, query).is_none());
        }
    }

    #[test]
    fn parked_search_separates_restore_from_resume() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = crate::store::Store::open(dir.path())?;
        let id = store.desktop.current.clone();
        let reply = store.begin_reply(id.clone(), Message {
            role: "user".into(), content: "整理 GPU 紀錄".into(),
        })?;
        store.recover_reply()?;
        assert!(store.set_reply_parked(&id, &reply.run, true)?);
        let mut thread = store.desktop.active()?.clone();
        let threads = std::slice::from_ref(&thread);
        let page = search(threads, "gpu", 0, Scope::Parked)?;
        assert_eq!(page.hits.len(), 1);
        let hit = serde_json::to_value(&page.hits[0])?;
        assert_eq!(hit["parked_run_id"], reply.run);
        assert!(hit.get("resume_run_id").is_none());
        assert!(search(threads, "", 0, Scope::Resumable)?.hits.is_empty());
        assert!(search(threads, "CPU", 0, Scope::Parked)?.hits.is_empty());
        thread.archived = true;
        assert!(search(&[thread], "", 0, Scope::Parked)?.hits.is_empty());
        assert!(store.set_reply_parked(&id, &reply.run, false)?);
        assert!(search(&store.desktop.threads, "", 0, Scope::Parked)?.hits.is_empty());
        Ok(())
    }

    #[test]
    fn pending_search_uses_the_latest_saved_question_and_keeps_cursor_positions() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let mut store = crate::store::Store::open(directory.path())?;
        let id = store.desktop.current.clone();
        let reply = store.begin_reply(id, Message {
            role: "user".into(), content: "驗證 Qwen\n與新 GPU".into(),
        })?;
        store.recover_reply()?;
        let resumed = store.desktop.active()?.clone();
        let mut threads = Vec::new();
        for index in 0..28 {
            let mut entry = resumed.clone();
            entry.id = format!("pending-{index}");
            entry.title = format!("GPU 驗收 {index}");
            entry.messages.insert(0, Message { role: "assistant".into(), content: "較早的提問".into() });
            threads.push(entry);
        }
        // 一般未獲回覆的使用者訊息沒有已保存的嘗試，和可接續的回覆不同。
        threads.push(thread("not-journalled", "GPU 驗收", vec![Message {
            role: "user".into(), content: "Qwen".into(),
        }]));
        assert!(search(&threads, "較早的提問", 0, Scope::Resumable)?.hits.is_empty());
        let first = search(&threads, "qWEN", 0, Scope::Resumable)?;
        assert_eq!(first.hits.len(), 24);
        assert_eq!(first.hits[0].id, "pending-27");
        assert_eq!(first.hits[0].resume_run_id, Some(reply.run.as_str()));
        assert_eq!(first.hits[0].read_cursor.as_deref(), Some("at:2:0"));
        assert_eq!(first.hits[0].message, None);
        assert_eq!(first.hits[0].snippet, "驗證 Qwen 與新 GPU");
        let next = first.next_cursor.unwrap();
        let second = search(&threads, "qWEN", next, Scope::Resumable)?;
        assert_eq!(second.hits.first().unwrap().id, "pending-3");
        assert_eq!(second.hits.len(), 4);
        assert!(second.next_cursor.is_none());
        assert_eq!(search(&threads, "GPU 驗收 27", 0, Scope::Resumable)?.hits.len(), 1);
        let response = frame(&threads, "25\t0\tQwen", Scope::Resumable)?.unwrap();
        assert!(response.starts_with("chat-results\t25\t25\npending-27\t0\tGPU 驗收 27\t驗證 Qwen 與新 GPU\n"));
        Ok(())
    }

    #[test]
    fn recall_does_not_match_an_identifier_cut_by_the_head_window() -> Result<()> {
        let anchors = recall_anchors("AOS_GPU7")?;
        let text = format!("{} AOS_GPU70 {}", "x".repeat(RECALL_EDGE_BYTES - 9), "後".repeat(18_000));
        let mut left = RECALL_SCAN_BYTES;
        let hits = recall_hits(&text, &mut left, &anchors);
        assert!(hits.iter().all(Option::is_none));
        assert!(RECALL_SCAN_BYTES - left <= 2 * RECALL_EDGE_BYTES);
        Ok(())
    }

    #[test]
    fn recall_uses_two_exchanges_that_together_match_the_most_anchors() -> Result<()> {
        let messages = ["UNIT_A1 UNIT_B2", "UNIT_C3 UNIT_D4", "UNIT_A1 UNIT_C3"]
            .map(|content| Message { role: "assistant".into(), content: content.into() });
        let rows = earlier_excerpts(&messages, 0..messages.len(), "UNIT_A1 UNIT_B2 UNIT_C3 UNIT_D4")?;
        assert_eq!(rows.iter().map(|row| row.message_index).collect::<Vec<_>>(), [1, 2]);
        assert!(rows.iter().all(|row| row.matched));
        Ok(())
    }

    #[test]
    fn natural_recall_uses_novel_cjk_matches_without_repeating_retained_messages() -> Result<()> {
        let message = |role: &str, content: &str| Message { role: role.into(), content: content.into() };
        for (question, decision, single_group) in [
            ("請重述顯示驅動驗收流程", "顯示驅動驗收流程已記錄，開啟時請強制旋轉。", "顯示驅動"),
            ("仮想端末の履歴消去手順を教えて", "履歴消去手順に従って試験する。", "履歴消去"),
            ("하드웨어 가속 검증 절차를 알려줘", "하드웨어 가속 검증 결과를 저장했습니다.", "하드웨어"),
        ] {
            let mut messages = [
                message("user", "先記下決定。"),
                message("assistant", decision),
                message("user", "測試另一件事。"),
                message("assistant", single_group),
                message("user", "現在確認更新進度。"),
                message("assistant", "已收到其他項目。"),
            ];
            let result = earlier_excerpts(&messages, 0..4, question)?;
            assert_eq!(result.len(), 2, "{question}");
            assert_eq!(result[0].read_cursor, "at:1:0");
            assert_eq!(result[1].related_read_cursor.as_deref(), Some("at:1:0"));
            assert!(result[1].matched && result[1].excerpt.contains(decision));
            // 最新訊息已提供同一組線索時，應視為已涵蓋。
            messages[5] = message("assistant", decision);
            assert!(earlier_excerpts(&messages, 0..4, question)?.is_empty());
            assert!(earlier_excerpts(&messages, 2..4, question)?.is_empty());
        }
        assert_eq!(natural_terms("𠮷野家新菜單"), ["𠮷野家新", "野家新菜", "家新菜單"]);
        assert!(natural_terms("只有三").is_empty());
        Ok(())
    }

    #[test]
    fn english_recall_matches_whole_words_and_preserves_explicit_lookup() -> Result<()> {
        let decision = "顯示驅動的 THERMAL shutdown threshold is 83 degrees.";
        let mut messages: [Message; 5] = [
            ("user", "Record the operating limits."),
            ("assistant", decision),
            ("user", "Draft terminology."),
            ("assistant", "Thermally optimized shutdowns and thresholds."),
            ("assistant", "The installation succeeded."),
        ]
        .map(|(role, content)| Message { role: role.into(), content: content.into() });
        let question = "What did we decide about the thermal shutdown threshold?";
        assert_eq!(natural_terms(question), ["thermal", "shutdown", "threshold"]);
        assert_eq!(natural_terms("thermal THERMAL threshold"), ["thermal", "threshold"]);
        for question in [
            question,
            "Could you recall ZX404 thermal shutdown threshold?",
            "請回顧顯示驅動 thermal",
        ] {
            let rows = earlier_excerpts(&messages, 0..4, question)?;
            assert_eq!(rows.len(), 2, "{question}");
            assert_eq!(rows[1].read_cursor, "at:2:0");
            assert_eq!(rows[1].related_read_cursor.as_deref(), Some("at:1:0"));
            assert!(rows[1].matched && rows[1].excerpt.contains(decision));
        }
        assert!(earlier_excerpts(&messages, 0..4, "`different phrase` thermal shutdown")?.is_empty());
        assert!(earlier_excerpts(&messages, 0..4, "What should we do about this?")?.is_empty());
        messages[4].content = decision.into();
        assert!(earlier_excerpts(&messages, 0..4, question)?.is_empty());
        Ok(())
    }

    #[test]
    fn english_recall_ignores_words_cut_by_the_scan_window() -> Result<()> {
        let question = format!("{}shutdown thermalized", " ".repeat(QUERY_BYTES - "shutdown thermal".len()));
        assert_eq!(natural_terms(&question), ["shutdown"]);
        let text = format!(
            "{} thermalized {}thermal shutdown",
            "x".repeat(RECALL_EDGE_BYTES - " thermal".len()),
            "x".repeat(RECALL_EDGE_BYTES - "thermal shutdown".len() + 8),
        );
        let mut remaining = RECALL_SCAN_BYTES;
        let windows = natural_windows(&text, &mut remaining);
        let patterns = RegexSet::new([r"(?i-u:\bthermal\b)", r"(?i-u:\bshutdown\b)"])?;
        assert_eq!(natural_mask(&text, &windows, &patterns), 0b10);
        assert_eq!(natural_position(&text, &windows, "thermal"), None);
        assert_eq!(natural_position(&text, &windows, "shutdown"), text.find("shutdown"));
        assert_eq!(RECALL_SCAN_BYTES - remaining, 2 * RECALL_EDGE_BYTES);
        Ok(())
    }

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
        let page = search(&threads, " Résumé ", 0, Scope::Active)?;
        assert_eq!(
            page.hits.iter().map(|hit| hit.id).collect::<Vec<_>>(),
            ["content", "title"]
        );
        assert_eq!(page.hits[0].message, Some(2));
        assert_eq!(page.hits[1].message, None);
        assert!(page.hits[0].snippet.starts_with('…'));
        assert!(page.hits[0].snippet.contains("résumé 交付 完成"));
        let (index, offset) = parse_message_cursor(page.hits[0].read_cursor.as_deref().unwrap())?;
        assert_eq!(index, 1);
        assert!(threads[1].messages[index].content[offset..].contains("résumé 交付"));
        assert!(page.hits[1].read_cursor.is_none());
        assert!(search(&threads, "[.", 0, Scope::Active)?.hits.is_empty());
        Ok(())
    }

    #[test]
    fn explicit_references_skip_internal_messages_and_require_real_byte_boundaries() {
        let messages = [
            ("system", "專用指示"),
            ("user", "歷史請求"),
            ("assistant", "交付結果🌊"),
            ("user", "下一項要求"),
        ].map(|(role, content)| Message { role: role.into(), content: content.into() });
        let refs = referenced_excerpts(&messages,
            "myat:4:0，/at:4:0，at:4:0:5，at:1:0，at:3:1，再比對 at:3:0、at:3:0、at:2:0 及 at:4:0");
        assert_eq!(refs.iter().map(|source| source.read_cursor.as_str()).collect::<Vec<_>>(), ["at:3:0", "at:2:0"]);
        assert_eq!(refs[0].related_read_cursor.as_deref(), Some("at:2:0"));
        assert_eq!(refs[1].related_read_cursor.as_deref(), Some("at:3:0"));
        assert!(referenced_excerpts(&messages, "at:0:0 at:5:0 at:2:999 at:3:18446744073709551616").is_empty());
        let split = format!("{} at:3:01", " ".repeat(QUERY_BYTES-7));
        assert!(referenced_excerpts(&messages, &split).is_empty());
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
        let first = search(&threads, "定位", 0, Scope::Active)?;
        let cursor = first.next_cursor.unwrap();
        let second = search(&threads, "定位", cursor, Scope::Active)?;
        assert_eq!(first.hits.len(), 24);
        assert_eq!(first.hits[0].id, "id72");
        assert_eq!(second.hits[0].id, "id24");
        assert_eq!(second.hits.len(), 13);
        assert!(second.next_cursor.is_none());
        let response = frame(&threads, &format!("7\t{cursor}\t定位"), Scope::Active)?.unwrap();
        assert!(response.starts_with("chat-results\t7\t0\nid24\t0\t定位\t\n"));
        Ok(())
    }
}
