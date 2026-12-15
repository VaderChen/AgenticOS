//! 以第一列的欄序對齊物件。值只借用已驗證的 JSON 片段，不轉成浮點數。
use super::{OUTPUT_LIMIT, append_document, sort::token};
use anyhow::{Context, Result, ensure};
use std::collections::HashMap;

const MAX_FIELDS: usize = 4096;

struct Column<'a> {
    key: &'a str,
    cells: Vec<&'a str>,
}

fn next<'a>(rest: &mut &'a str) -> Result<&'a str> {
    let item = token(rest)?;
    *rest = rest.strip_prefix(',').unwrap_or(rest);
    Ok(item)
}

fn fields<'a>(
    row: &'a str,
    index: usize,
    mut visit: impl FnMut(&'a str, String, &'a str) -> Result<()>,
) -> Result<()> {
    let mut rest = row
        .strip_prefix('{')
        .with_context(|| format!("第 {index} 筆須為物件"))?;
    ensure!(rest.len() > 1, "第 {index} 筆不得為空物件");
    while rest.len() > 1 {
        let key = token(&mut rest)?;
        rest = rest.strip_prefix(':').context("缺少欄位值")?;
        visit(key, serde_json::from_str(key)?, next(&mut rest)?)?;
    }
    Ok(())
}

fn to_columns(raw: &str) -> Result<String> {
    let mut rest = raw.strip_prefix('[').context("請輸入物件陣列")?;
    let mut slots = HashMap::new();
    let mut cols: Vec<Column<'_>> = Vec::new();
    let mut index = 0;
    while rest.len() > 1 {
        index += 1;
        let mut count = 0;
        fields(next(&mut rest)?, index, |key, name, value| {
            let slot = if let Some(&slot) = slots.get(&name) {
                slot
            } else {
                ensure!(index == 1, "第 {index} 筆含首筆沒有的欄位 {key}");
                ensure!(cols.len() < MAX_FIELDS, "最多 4096 欄");
                slots.insert(name, cols.len());
                cols.push(Column {
                    key,
                    cells: Vec::new(),
                });
                cols.len() - 1
            };
            ensure!(
                cols[slot].cells.len() < index,
                "第 {index} 筆重複欄位 {key}"
            );
            cols[slot].cells.push(value);
            count += 1;
            Ok(())
        })?;
        if count < cols.len() {
            let missing = cols
                .iter()
                .find(|c| c.cells.len() < index)
                .context("欄位不一致")?;
            anyhow::bail!("第 {index} 筆缺少欄位 {}", missing.key);
        }
    }
    let mut out = String::with_capacity(raw.len() + cols.len() * 2);
    out.push('{');
    for (i, col) in cols.into_iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        out.push_str(col.key);
        out.push_str(":[");
        for (row, value) in col.cells.into_iter().enumerate() {
            if row > 0 {
                out.push(',');
            }
            out.push_str(value);
        }
        out.push(']');
    }
    out.push('}');
    Ok(out)
}

fn from_columns(raw: &str) -> Result<String> {
    if raw == "{}" {
        return Ok("[]".into());
    }
    let mut names = std::collections::HashSet::new();
    let mut cols = Vec::new();
    let (mut height, mut overhead, mut payload) = (0, 2u64, 0u64);
    fields(raw, 1, |key, name, array| {
        ensure!(names.insert(name), "重複欄位 {key}");
        ensure!(names.len() <= MAX_FIELDS, "最多 4096 欄");
        let mut rest = array
            .strip_prefix('[')
            .with_context(|| format!("欄位 {key} 須為陣列"))?;
        let mut cells = Vec::new();
        while rest.len() > 1 {
            let value = next(&mut rest)?;
            payload += value.len() as u64;
            cells.push(value);
        }
        if cols.is_empty() {
            height = cells.len();
        }
        ensure!(
            height > 0 && cells.len() == height,
            "欄位 {key} 須非空且與首欄等長"
        );
        overhead += key.len() as u64 + 2;
        cols.push(Column { key, cells });
        Ok(())
    })?;
    // 反向轉換會在每筆重複欄名。先算出完整 UTF-8 長度，再配置輸出。
    let size = 1 + height as u64 * overhead + payload;
    ensure!(size <= OUTPUT_LIMIT as u64, "JSON 輸出超過 4 MiB");
    let mut out = String::with_capacity(size as usize);
    out.push('[');
    for row in 0..height {
        if row > 0 {
            out.push(',');
        }
        out.push('{');
        for (i, col) in cols.iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push_str(col.key);
            out.push(':');
            out.push_str(col.cells[row]);
        }
        out.push('}');
    }
    out.push(']');
    debug_assert_eq!(out.len(), size as usize);
    Ok(out)
}

pub(super) fn convert(text: &str, encode: bool) -> Result<String> {
    let mut raw = String::with_capacity(text.len());
    append_document(text, "compact", &mut raw, 0)?;
    if encode {
        to_columns(&raw)
    } else {
        from_columns(&raw)
    }
}
