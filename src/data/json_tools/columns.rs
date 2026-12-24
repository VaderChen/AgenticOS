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

fn to_columns(raw: &str, matrix: bool) -> Result<String> {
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
    if matrix {
        if cols.is_empty() {
            return Ok("[]".into());
        }
        let mut out = String::with_capacity(raw.len());
        out.push('[');
        for row in 0..=index {
            if row != 0 {
                out.push(',');
            }
            out.push('[');
            for (i, col) in cols.iter().enumerate() {
                if i != 0 {
                    out.push(',');
                }
                out.push_str(if row == 0 {
                    col.key
                } else {
                    col.cells[row - 1]
                });
            }
            out.push(']');
        }
        out.push(']');
        ensure!(out.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        return Ok(out);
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

// 逐列展開，先檢查重複欄名造成的輸出膨脹，再寫入該列。
fn from_matrix(raw: &str) -> Result<String> {
    if raw == "[]" {
        return Ok("[]".into());
    }
    let mut rows = raw.strip_prefix('[').context("請輸入二維陣列")?;
    let mut header = next(&mut rows)?
        .strip_prefix('[')
        .context("首列須為欄名陣列")?;
    let mut names = std::collections::HashSet::new();
    let mut keys = Vec::new();
    let mut extra = 0;
    while header.len() > 1 {
        let key = next(&mut header)?;
        let name = serde_json::from_str::<String>(key).context("欄名須為字串")?;
        ensure!(names.insert(name), "重複欄位 {key}");
        ensure!(keys.len() < MAX_FIELDS, "最多 4096 欄");
        keys.push(key);
        extra += key.len() + 1;
    }
    ensure!(!keys.is_empty() && rows.len() > 1, "須有欄名和至少一列資料");
    let mut out = String::from("[");
    let mut index = 1;
    while rows.len() > 1 {
        index += 1;
        let row = next(&mut rows)?;
        let mut cells = row
            .strip_prefix('[')
            .with_context(|| format!("第 {index} 列須為陣列"))?;
        if index > 2 {
            out.push(',');
        }
        ensure!(
            out.len() + row.len() + extra + 1 <= OUTPUT_LIMIT,
            "JSON 輸出超過 4 MiB"
        );
        out.push('{');
        for (i, key) in keys.iter().enumerate() {
            ensure!(cells.len() > 1, "第 {index} 列缺少欄位 {key}");
            if i != 0 {
                out.push(',');
            }
            out.push_str(key);
            out.push(':');
            out.push_str(next(&mut cells)?);
        }
        ensure!(cells.len() == 1, "第 {index} 列欄位過多");
        out.push('}');
    }
    out.push(']');
    Ok(out)
}

pub(super) fn convert(text: &str, mode: &str) -> Result<String> {
    let mut raw = String::with_capacity(text.len());
    append_document(text, "compact", &mut raw, 0)?;
    match mode {
        "to-columns" | "to-matrix" => to_columns(&raw, mode == "to-matrix"),
        "from-matrix" => from_matrix(&raw),
        "from-columns" => from_columns(&raw),
        _ => anyhow::bail!("未知的欄位轉換模式"),
    }
}
