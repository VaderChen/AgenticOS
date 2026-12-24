//! 排名以完整內容比較，只在輸出階段縮短過長的項目。
use anyhow::{Result, bail};
use serde_json::{Value, json};
use std::collections::HashMap;

pub(crate) const MODES: [&str; 3] = ["characters", "words", "lines"];

pub(crate) fn count(input: &str, mode: &str) -> Result<Value> {
    let mut counts = HashMap::new();
    let mut total = 0usize;
    let mut add = |item| {
        let (_, count) = counts.entry(item).or_insert((total, 0usize));
        *count += 1;
        total += 1;
    };
    match mode {
        "characters" => {
            for (i, c) in input.char_indices() {
                if !c.is_whitespace() {
                    add(&input[i..i + c.len_utf8()]);
                }
            }
        }
        "words" => input.split_whitespace().for_each(add),
        "lines" => input
            .split(['\r', '\n'])
            .map(str::trim)
            .filter(|v| !v.is_empty())
            .for_each(add),
        _ => bail!("未知的出現次數統計模式"),
    }
    let distinct = counts.len();
    let mut ranked: Vec<_> = counts.into_iter().collect();
    let order = |&(_, (first, count)): &(&str, (usize, usize))| (std::cmp::Reverse(count), first);
    if distinct > 10 {
        ranked.select_nth_unstable_by_key(10, order);
        ranked.truncate(10);
    }
    ranked.sort_unstable_by_key(order);
    let items: Vec<_> = ranked.into_iter().map(|(text, (_, count))| {
        let cut = text.char_indices().nth(80).map(|(i, _)| i);
        json!({"text": &text[..cut.unwrap_or(text.len())], "count": count, "truncated": cut.is_some()})
    }).collect();
    Ok(json!({"total":total,"distinct":distinct,"items":items}))
}

#[test]
fn preserves_first_seen_ties_and_counts_before_truncation() {
    let value = count("丙 甲 乙 甲 丙 乙\u{85}🌏", "characters").unwrap();
    assert_eq!(value["total"], 7);
    assert_eq!(value["items"][0]["text"], "丙");
    assert_eq!(value["items"][2]["count"], 2);
    let value = count("a b c d e f g h i j k k", "words").unwrap();
    assert_eq!(value["distinct"], 11);
    assert_eq!(value["items"].as_array().unwrap().len(), 10);
    assert_eq!(value["items"][0]["text"], "k");
    assert_eq!(value["items"][9]["text"], "i");
    let prefix = "🌏".repeat(80);
    let value = count(
        &format!(" {prefix}\r\n{prefix}a\r{prefix}b\n\n{prefix} "),
        "lines",
    )
    .unwrap();
    assert_eq!(value["distinct"], 3);
    assert_eq!(
        value["items"][0],
        json!({"text":prefix,"count":2,"truncated":false})
    );
    assert_eq!(value["items"][1]["truncated"], true);
    assert!(count("x", "invalid").is_err());
}
