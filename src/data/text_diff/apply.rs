//! 只在記憶體中套用單一文字的統一格式差異。檔頭不作為檔案路徑。
use super::{BYTES, LINES, lines};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::sync::LazyLock;

pub(super) const LIMIT: usize = 2 * 1024 * 1024;
const MARK: &str = "\\ No newline at end of file\n";
static HEADER: LazyLock<regex::Regex> = LazyLock::new(|| {
    regex::Regex::new(r"^@@ -([0-9]+)(?:,([0-9]+))? \+([0-9]+)(?:,([0-9]+))? @@(?: [^\n]*)?\n$")
        .unwrap()
});

fn span(caps: &regex::Captures<'_>, i: usize) -> Result<(usize, usize)> {
    let pos: usize = caps[i].parse()?;
    let count = caps
        .get(i + 1)
        .map_or(Ok(1), |v| v.as_str().parse::<usize>())?;
    let start = pos
        .checked_sub(usize::from(count != 0))
        .context("起始行號無效")?;
    ensure!(start <= LINES && count <= LINES - start, "區塊超過行數上限");
    Ok((start, count))
}

pub(crate) fn apply(text: &str, patch: &str, reverse: bool) -> Result<Value> {
    let source = lines(text)?;
    ensure!(
        patch.len() <= LIMIT && !patch.contains('\0'),
        "差異檔限 2 MiB 且不可含 NUL"
    );
    if patch.is_empty() {
        return Ok(json!({"text":text,"hunks":0,"added":0,"removed":0}));
    }
    let mut input = patch.split_inclusive('\n').peekable();
    for prefix in ["--- ", "+++ "] {
        ensure!(
            input
                .next()
                .is_some_and(|s| s.starts_with(prefix) && s.len() > 5),
            "需要單一文字的統一格式差異檔"
        );
    }
    let (mut old, mut added, mut removed, mut hunks) = (0, 0, 0, 0);
    let mut output = Vec::new();
    while let Some(header) = input.next() {
        hunks += 1;
        let caps = HEADER
            .captures(header)
            .with_context(|| format!("第 {hunks} 區塊標頭無效"))?;
        let (a, before) = span(&caps, if reverse { 3 } else { 1 })?;
        let (b, after) = span(&caps, if reverse { 1 } else { 3 })?;
        ensure!(
            old <= a && a + before <= source.len() && output.len() + a - old == b,
            "第 {hunks} 區塊位置不符"
        );
        output.extend_from_slice(&source[old..a]);
        old = a;
        let prior = added + removed;
        while old < a + before || output.len() < b + after {
            let row = input.next().context("差異檔缺少資料列")?;
            // 反向時只交換兩側行號和操作，行內容及檔尾標記仍按原順序解析。
            let op = match (reverse, row.as_bytes()[0]) {
                (true, b'+') => b'-',
                (true, b'-') => b'+',
                (_, prefix) => prefix,
            };
            ensure!(
                matches!(op, b' ' | b'-' | b'+') && row.ends_with('\n'),
                "第 {hunks} 區塊資料列無效"
            );
            let mut value = &row[1..];
            if input.next_if_eq(&MARK).is_some() {
                value = value.strip_suffix('\n').unwrap();
                ensure!(!value.is_empty(), "檔尾標記無效");
            }
            if op != b'+' {
                ensure!(
                    old < a + before && source[old] == value,
                    "輸入文字第 {} 行不符",
                    old + 1
                );
                old += 1;
            }
            if op != b'-' {
                ensure!(output.len() < b + after, "第 {hunks} 區塊行數不符");
                output.push(value);
            }
            added += usize::from(op == b'+');
            removed += usize::from(op == b'-');
        }
        ensure!(added + removed > prior, "第 {hunks} 區塊沒有變更");
    }
    ensure!(hunks > 0, "差異檔缺少區塊");
    output.extend_from_slice(&source[old..]);
    ensure!(
        output.len() <= LINES && output.iter().map(|s| s.len()).sum::<usize>() <= BYTES,
        "結果超過文字上限"
    );
    ensure!(
        output.iter().rev().skip(1).all(|s| s.ends_with('\n')),
        "檔尾標記後仍有資料"
    );
    let mut result = json!({"hunks":hunks,"added":added,"removed":removed});
    result["text"] = Value::String(output.concat());
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::data::text_diff::compare;

    #[test]
    fn roundtrip_preserves_terminators_and_offsets() -> Result<()> {
        let samples = [
            "",
            "\n",
            "a",
            "a\n",
            "a\r\n",
            "a\r",
            "a\na\n",
            "--- \n+++ \n@@\n",
            "乙\na\n甲\na",
            "乙\nb\na\n乙\n",
        ];
        for a in samples {
            for b in samples {
                for n in [0, 1, 20] {
                    let diff = compare(a, b, n)?;
                    let patch = diff["text"].as_str().unwrap();
                    let result = apply(a, patch, false)?;
                    let restored = apply(b, patch, true)?;
                    assert_eq!(restored["text"], a);
                    assert_eq!(restored["removed"], diff["added"]);
                    assert_eq!(restored["added"], diff["removed"]);
                    assert_eq!(restored["hunks"], diff["hunks"]);
                    assert_eq!(result["text"], b);
                    for key in ["added", "removed", "hunks"] {
                        assert_eq!(result[key], diff[key]);
                    }
                }
            }
        }
        Ok(())
    }

    #[test]
    fn invalid_patch_never_returns_partial_text() {
        for body in [
            "",
            "@@ -1 +1 @@\n-x\n+y\n",
            "@@ -1 +2 @@\n-a\n+A\n",
            "@@ -0 +1 @@\n-a\n+A\n",
            "@@ -1 +1 @@\n-a\n+A",
            "@@ -1 +1 @@\n-a\n+A\n@@ -1 +1 @@\n-a\n+A\n",
            "@@ -1 +1 @@\n-a\n+A\n\\ No newline at end of file\n",
            "@@ -1 +1 @@\n-a\n+A\n--- next\n+++ next\n",
            "@@ -1 +1 @@\n-a\n+A\n@@ -2 +2 @@\n-wrong\n+B\n",
            "@@ -1,18446744073709551615 +1 @@\n-a\n+A\n",
            "@@ -1 +1 @@\n-a\n+\0\n",
        ] {
            assert!(
                apply("a\nb\n", &format!("--- a/text\n+++ b/text\n{body}"), false).is_err(),
                "{body}"
            );
        }
    }
}
