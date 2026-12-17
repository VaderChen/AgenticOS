//! 依多欄統計，保留第一次出現的順序及數字原文。
use super::{LIMIT, coalesce::Selector};
use crate::tool_result::FieldStats;
use anyhow::{Context, Result, ensure};
use serde_json::value::RawValue;
use std::borrow::Cow;
use std::collections::{HashMap, HashSet};
use std::fmt::Write;

struct Distinct<'a> {
    path: Vec<String>,
    seen: HashSet<(usize, Cow<'a, str>)>,
    totals: Vec<usize>,
}

pub(super) struct Groups<'a> {
    distinct: Option<Distinct<'a>>,
    stats: Option<(Vec<String>, Vec<FieldStats>)>,
    // 只有要求明細時才借用各列，依群組首次出現的序號保存。
    rows: Option<Vec<Vec<&'a str>>>,
    columns: Vec<(String, Selector)>,
    counts: HashMap<String, (usize, usize)>,
    bytes: usize,
    key: String,
}

impl<'a> Groups<'a> {
    pub(super) fn new(
        columns: Vec<(String, Selector)>,
        include_rows: bool,
        distinct_pointer: Option<&str>,
        stats_pointer: Option<&str>,
    ) -> Result<Self> {
        let distinct = if let Some(pointer) = distinct_pointer {
            Some(Distinct {
                path: super::pointer_path(pointer)?,
                seen: HashSet::new(),
                totals: Vec::new(),
            })
        } else {
            None
        };
        Ok(Self {
            distinct,
            stats: stats_pointer
                .map(super::pointer_path)
                .transpose()?
                .map(|path| (path, Vec::new())),
            rows: include_rows.then(Vec::new),
            columns,
            counts: HashMap::new(),
            bytes: 2,
            key: String::new(),
        })
    }

    pub(super) fn push(&mut self, row: &'a RawValue, index: usize) -> Result<()> {
        build_key(&self.columns, &mut self.key, row, index)?;
        let order = if let Some((order, count)) = self.counts.get_mut(&self.key) {
            *count += 1;
            *order
        } else {
            let order = self.counts.len();
            self.bytes += self.key.len() + r#","count":1}"#.len() + usize::from(order != 0);
            ensure!(self.bytes <= LIMIT, "分組結果超過 256 KiB");
            self.counts.insert(self.key.clone(), (order, 1));
            order
        };
        if let Some(values) = &mut self.distinct {
            let raw = super::lookup(row, &values.path)
                .map_err(|e| anyhow::anyhow!("第 {index} 列統計欄，{e}"))?;
            ensure!(!raw.starts_with(['{', '[']), "第 {index} 列統計欄須為純量");
            if order == values.totals.len() {
                self.bytes += r#","distinct_count":1"#.len();
                ensure!(self.bytes <= LIMIT, "分組結果超過 256 KiB");
                values.totals.push(0);
            }
            if values.seen.insert((order, scalar_key(raw)?)) {
                values.totals[order] += 1;
            }
        }
        if let Some((path, summaries)) = &mut self.stats {
            if summaries.len() == order {
                // 先計入最短輸出，避免大量不同鍵使統計資料無限制成長。
                self.bytes +=
                    r#","stats":{"count":1,"non_numeric":0,"min":0,"max":0,"mean":0}"#.len();
                ensure!(self.bytes <= LIMIT, "分組結果超過 256 KiB");
                summaries.push(FieldStats::default());
            }
            let raw =
                super::lookup(row, path).with_context(|| format!("第 {index} 列數值統計欄"))?;
            // 只解碼數字，字串及容器均計入 non_numeric。
            let value = if raw.starts_with(|c: char| c.is_ascii_digit() || c == '-') {
                let number: serde_json::Number = serde_json::from_str(raw)
                    .with_context(|| format!("第 {index} 列數字超出範圍"))?;
                ensure!(
                    !number.is_f64() || raw.contains(['.', 'e', 'E']) || raw == "-0",
                    "第 {index} 列整數超出統計範圍"
                );
                serde_json::Value::Number(number)
            } else {
                serde_json::Value::Null
            };
            summaries[order]
                .add(value)
                .with_context(|| format!("第 {index} 列數值統計欄"))?;
        }
        if let Some(rows) = &mut self.rows {
            if order == rows.len() {
                self.bytes += r#","rows":[]"#.len();
                rows.push(Vec::new());
            }
            self.bytes += row.get().len() + usize::from(!rows[order].is_empty());
            ensure!(self.bytes <= LIMIT, "分組結果超過 256 KiB");
            rows[order].push(row.get());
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
            write!(output, "{key},\"count\":{count}")?;
            if let Some(values) = &self.distinct {
                write!(output, r#","distinct_count":{}"#, values.totals[order])?;
            }
            if let Some((_, summaries)) = &self.stats {
                write!(output, r#","stats":{}"#, summaries[order].summary())?;
            }
            if let Some(rows) = &self.rows {
                output.push_str(r#","rows":["#);
                for (i, raw) in rows[order].iter().enumerate() {
                    if i != 0 {
                        output.push(',');
                    }
                    output.push_str(raw);
                }
                output.push(']');
            }
            output.push('}');
            ensure!(output.len() < LIMIT, "分組結果超過 256 KiB");
        }
        Ok(())
    }
}

// 相同文字的不同跳脫寫法共用鍵值，數值沿用原始詞元。
pub(super) fn scalar_key(raw: &str) -> Result<Cow<'_, str>> {
    if raw.starts_with('"') && raw.contains('\\') {
        let decoded: String = serde_json::from_str(raw)?;
        Ok(Cow::Owned(serde_json::to_string(&decoded)?))
    } else {
        Ok(Cow::Borrowed(raw))
    }
}

fn build_key(
    columns: &[(String, Selector)],
    key: &mut String,
    row: &RawValue,
    index: usize,
) -> Result<()> {
    // 鍵直接採用輸出物件的前半段，避免欄位含分隔字元時誤合併。
    key.clear();
    for (i, (name, path)) in columns.iter().enumerate() {
        let raw = path
            .pick(row)
            .map_err(|e| anyhow::anyhow!("第 {index} 列第 {} 欄，{e}", i + 1))?;
        ensure!(
            !raw.starts_with(['{', '[']),
            "第 {index} 列第 {} 欄須為純量",
            i + 1
        );
        key.push(if i == 0 { '{' } else { ',' });
        key.push_str(name);
        key.push(':');
        key.push_str(&scalar_key(raw)?);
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
    columns: Vec<(String, Selector)>,
    keep: Keep,
    rows: HashMap<String, (usize, &'a str)>,
    key: String,
    bytes: usize,
    sequence: usize,
}

impl<'a> Dedup<'a> {
    pub(super) fn new(columns: Vec<(String, Selector)>, keep: Keep) -> Self {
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
