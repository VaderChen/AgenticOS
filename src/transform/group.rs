//! 依多欄統計，保留第一次出現的順序及數字原文。
use super::{LIMIT, lookup};
use anyhow::{Result, ensure};
use serde_json::value::RawValue;
use std::collections::HashMap;
use std::fmt::Write;

pub(super) struct Groups {
    columns: Vec<(String, Vec<String>)>,
    counts: HashMap<String, (usize, usize)>,
    bytes: usize,
    key: String,
}

impl Groups {
    pub(super) fn new(columns: Vec<(String, Vec<String>)>) -> Result<Self> {
        ensure!(
            columns.iter().all(|(name, _)| name != "\"count\""),
            "分組欄名不可使用 count"
        );
        Ok(Self {
            columns,
            counts: HashMap::new(),
            bytes: 2,
            key: String::new(),
        })
    }

    pub(super) fn push(&mut self, row: &RawValue, index: usize) -> Result<()> {
        build_key(&self.columns, &mut self.key, row, index)?;
        if let Some((_, count)) = self.counts.get_mut(&self.key) {
            *count += 1;
        } else {
            let order = self.counts.len();
            self.bytes += self.key.len() + r#","count":1}"#.len() + usize::from(order != 0);
            ensure!(self.bytes <= LIMIT, "分組結果超過 256 KiB");
            self.counts.insert(self.key.clone(), (order, 1));
        }
        Ok(())
    }

    pub(super) fn write(self, output: &mut String) -> Result<()> {
        let mut groups: Vec<_> = self.counts.into_iter().collect();
        groups.sort_unstable_by_key(|(_, (order, _))| *order);
        for (key, (order, count)) in groups {
            if order != 0 {
                output.push(',');
            }
            write!(output, "{key},\"count\":{count}}}")?;
            ensure!(output.len() < LIMIT, "分組結果超過 256 KiB");
        }
        Ok(())
    }
}

fn build_key(
    columns: &[(String, Vec<String>)],
    key: &mut String,
    row: &RawValue,
    index: usize,
) -> Result<()> {
    // 鍵直接採用輸出物件的前半段，避免欄位含分隔字元時誤合併。
    key.clear();
    for (i, (name, path)) in columns.iter().enumerate() {
        let raw =
            lookup(row, path).map_err(|e| anyhow::anyhow!("第 {index} 列第 {} 欄，{e}", i + 1))?;
        ensure!(
            !raw.starts_with(['{', '[']),
            "第 {index} 列第 {} 欄須為純量",
            i + 1
        );
        key.push(if i == 0 { '{' } else { ',' });
        key.push_str(name);
        key.push(':');
        if raw.starts_with('"') && raw.contains('\\') {
            let decoded: String = serde_json::from_str(raw)?;
            key.push_str(&serde_json::to_string(&decoded)?);
        } else {
            key.push_str(raw);
        }
        ensure!(key.len() <= LIMIT, "分組結果超過 256 KiB");
    }
    Ok(())
}

#[derive(serde::Deserialize, Default)]
#[serde(rename_all = "lowercase")]
pub(super) enum Keep {
    #[default]
    First,
    Last,
}

// 只借用原始列，保留未選欄位和數字精度。序號跨越 JSONL 中的各個陣列。
pub(super) struct Dedup<'a> {
    columns: Vec<(String, Vec<String>)>,
    keep: Keep,
    rows: HashMap<String, (usize, &'a str)>,
    key: String,
    bytes: usize,
    sequence: usize,
}

impl<'a> Dedup<'a> {
    pub(super) fn new(columns: Vec<(String, Vec<String>)>, keep: Keep) -> Self {
        Self {
            columns,
            keep,
            rows: HashMap::new(),
            key: String::new(),
            bytes: 0,
            sequence: 0,
        }
    }
    pub(super) fn push(&mut self, row: &'a RawValue, index: usize) -> Result<()> {
        build_key(&self.columns, &mut self.key, row, index)?;
        self.sequence += 1;
        let entry = (self.sequence, row.get());
        if let Some(stored) = self.rows.get_mut(&self.key) {
            if matches!(self.keep, Keep::Last) {
                *stored = entry;
            }
        } else {
            self.bytes += self.key.len();
            ensure!(self.bytes <= LIMIT, "去重鍵合計超過 256 KiB");
            self.rows.insert(self.key.clone(), entry);
        }
        Ok(())
    }
    pub(super) fn write(self, output: &mut String) -> Result<()> {
        let mut rows: Vec<_> = self.rows.into_values().collect();
        rows.sort_unstable_by_key(|entry| entry.0);
        for (i, (_, row)) in rows.into_iter().enumerate() {
            if i > 0 {
                output.push(',');
            }
            ensure!(output.len() + row.len() < LIMIT, "去重結果超過 256 KiB");
            output.push_str(row);
        }
        Ok(())
    }
}
