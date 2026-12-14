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
        // 鍵直接採用輸出物件的前半段，避免欄位含分隔字元時誤合併。
        self.key.clear();
        for (i, (name, path)) in self.columns.iter().enumerate() {
            let raw = lookup(row, path)
                .map_err(|e| anyhow::anyhow!("第 {index} 列第 {} 欄，{e}", i + 1))?;
            ensure!(
                !raw.starts_with(['{', '[']),
                "第 {index} 列第 {} 欄須為純量",
                i + 1
            );
            self.key.push(if i == 0 { '{' } else { ',' });
            self.key.push_str(name);
            self.key.push(':');
            if raw.starts_with('"') && raw.contains('\\') {
                let decoded: String = serde_json::from_str(raw)?;
                self.key.push_str(&serde_json::to_string(&decoded)?);
            } else {
                self.key.push_str(raw);
            }
            ensure!(self.key.len() <= LIMIT, "分組結果超過 256 KiB");
        }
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
