//! 清單的數字片段按有效位數與字典序比較，避免整數溢位。
use anyhow::{Result, bail};
use std::{cmp::Ordering, collections::HashMap};

pub(crate) const MODES: [&str; 7] = [
    "asc",
    "desc",
    "unique",
    "duplicates",
    "reverse",
    "trim",
    "nonblank",
];

fn number<'a>(s: &mut &'a str) -> &'a str {
    let n = s.bytes().take_while(u8::is_ascii_digit).count();
    let (digits, tail) = s.split_at(n);
    *s = tail;
    digits.trim_start_matches('0')
}

fn natural(mut a: &str, mut b: &str) -> Ordering {
    while let (Some(x), Some(y)) = (a.chars().next(), b.chars().next()) {
        if x.is_ascii_digit() && y.is_ascii_digit() {
            let (l, r) = (number(&mut a), number(&mut b));
            let order = l.len().cmp(&r.len()).then_with(|| l.cmp(r));
            if !order.is_eq() {
                return order;
            }
        } else {
            if x != y {
                return x.cmp(&y);
            }
            a = &a[x.len_utf8()..];
            b = &b[y.len_utf8()..];
        }
    }
    a.len().cmp(&b.len())
}

pub(crate) fn run(input: &str, mode: &str) -> Result<String> {
    let normalized = input.replace("\r\n", "\n").replace('\r', "\n");
    let mut lines: Vec<_> = normalized.split_terminator('\n').collect();
    match mode {
        "asc" => lines.sort_by(|a, b| natural(a, b)),
        "desc" => lines.sort_by(|a, b| natural(b, a)),
        "reverse" => lines.reverse(),
        "trim" => lines.iter_mut().for_each(|s| *s = s.trim()),
        "nonblank" => lines.retain(|s| !s.trim().is_empty()),
        "unique" | "duplicates" => {
            let mut counts = HashMap::new();
            for &s in &lines {
                *counts.entry(s).or_insert(0usize) += 1;
            }
            lines.retain(|s| counts.remove(s).is_some_and(|n| mode == "unique" || n > 1));
        }
        _ => bail!("不支援的逐行操作"),
    }
    let mut result = lines.join("\n");
    if !lines.is_empty() && (normalized.ends_with('\n') || lines.last() == Some(&"")) {
        result.push('\n');
    }
    Ok(result)
}
