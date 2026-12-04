//! 解析目前網路命名空間的 Linux 協定計數。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{collections::BTreeMap, fs};

pub(super) type Counts = BTreeMap<&'static str, Option<u64>>;
pub(super) type Activity = BTreeMap<&'static str, Counter>;

#[derive(Serialize)]
pub(super) struct Counter {
    pub(super) total: Option<u64>,
    pub(super) increase: Option<u64>,
}

fn add(counts: &mut Counts, name: &str, value: &str) -> Result<()> {
    if let Some(count) = counts.get_mut(name) {
        ensure!(count.is_none(), "統計欄位 {name} 重複");
        *count = Some(
            value
                .parse()
                .with_context(|| format!("統計欄位 {name} 格式無效"))?,
        );
    }
    Ok(())
}

fn collect_counts<'a>(
    fields: &[&'static str],
    rows: impl Iterator<Item = Result<(&'a str, &'a str)>>,
) -> Result<Counts> {
    let mut counts: Counts = fields.iter().map(|&name| (name, None)).collect();
    for row in rows {
        let (name, value) = row?;
        add(&mut counts, name, value)?;
    }
    ensure!(counts.values().any(Option::is_some), "缺少可辨識的統計欄位");
    Ok(counts)
}

pub(super) fn parse_paired(text: &str, group: &str, fields: &[&'static str]) -> Result<Counts> {
    let mut rows = text
        .lines()
        .filter_map(|line| line.strip_prefix(group)?.strip_prefix(':'));
    let names = rows
        .next()
        .context("核心未提供指定的統計表格")?
        .split_ascii_whitespace();
    let values = rows
        .next()
        .context("統計表格缺少數值列")?
        .split_ascii_whitespace();
    ensure!(
        rows.next().is_none() && names.clone().count() == values.clone().count(),
        "統計表格的欄名與數值列無法配對"
    );
    collect_counts(fields, names.zip(values).map(Ok))
}

pub(super) fn parse_prefixed(text: &str, group: &str, fields: &[&'static str]) -> Result<Counts> {
    let rows = text.lines().filter_map(|line| {
        let mut columns = line.split_ascii_whitespace();
        let name = columns.next()?.strip_prefix(group)?;
        if !fields.contains(&name) {
            return None;
        }
        let row = (|| -> Result<_> {
            let value = columns
                .next()
                .with_context(|| format!("統計欄位 {name} 缺少數值"))?;
            ensure!(columns.next().is_none(), "統計欄位 {name} 格式無效");
            Ok((name, value))
        })();
        Some(row)
    });
    collect_counts(fields, rows)
}

pub(super) fn read_counts(
    path: &str,
    group: &str,
    fields: &[&'static str],
    parse: fn(&str, &str, &[&'static str]) -> Result<Counts>,
) -> Result<Counts> {
    let text = fs::read_to_string(path).with_context(|| format!("無法讀取 {path}"))?;
    parse(&text, group, fields).with_context(|| format!("無法解讀 {path} 的 {group} 統計"))
}

pub(super) fn compare(current: &Counts, previous: Option<&Counts>) -> Activity {
    current
        .iter()
        .map(|(&name, &total)| {
            let earlier = previous.and_then(|counts| counts.get(name).copied().flatten());
            // 無法分辨計數回捲與核心重置，回落時僅保留本次總數。
            let increase = total
                .zip(earlier)
                .and_then(|(new, old)| new.checked_sub(old));
            (name, Counter { total, increase })
        })
        .collect()
}
