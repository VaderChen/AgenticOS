//! 主表可以有重複資料，對照表的非空鍵則必須唯一。
use super::{MAX_CELLS, Output, Rows, encode, indices, parse_rows};
use anyhow::{Result, ensure};
use std::collections::{HashMap, HashSet};

#[derive(serde::Deserialize, Default)]
#[serde(rename_all = "lowercase")]
enum Mode {
    #[default]
    Left,
    Inner,
    Anti,
    Full,
    Right,
    Unmatched,
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Join {
    left: Vec<usize>,
    right: Vec<usize>,
    #[serde(default)]
    mode: Mode,
    #[serde(default)]
    source: bool,
}

fn key<'a>(row: &'a [String], columns: &[usize]) -> Option<Vec<&'a str>> {
    columns
        .iter()
        .map(|&i| (!row[i].is_empty()).then_some(row[i].as_str()))
        .collect()
}

fn headers(rows: &Rows) -> Result<HashSet<&str>> {
    let mut names = HashSet::new();
    for field in &rows[0] {
        ensure!(
            !field.trim().is_empty() && names.insert(field.as_str()),
            "首列欄名不可空白或重複"
        );
    }
    Ok(names)
}

pub(crate) fn join(
    input: &str,
    from: &str,
    to: &str,
    lookup: &str,
    format: &str,
    raw: &str,
) -> Result<Output> {
    ensure!(raw.len() <= super::QUERY_BYTES, "合併條件超過 32 KiB");
    join_with(input, from, to, lookup, format, serde_json::from_str(raw)?)
}

pub(crate) fn join_with(
    input: &str,
    from: &str,
    to: &str,
    lookup: &str,
    format: &str,
    spec: Join,
) -> Result<Output> {
    ensure!(
        spec.left.len() == spec.right.len(),
        "兩份表格的配對欄數須相同"
    );
    let mut rows = parse_rows(input, from)?;
    let other = parse_rows(lookup, format)?;
    let left = indices(&spec.left, rows[0].len())?;
    let right = indices(&spec.right, other[0].len())?;
    let mut names = headers(&rows)?;
    headers(&other)?;
    let mut index = HashMap::new();
    for (i, row) in other.iter().enumerate().skip(1) {
        if let Some(k) = key(row, &right) {
            ensure!(
                index.insert(k, i).is_none(),
                "對照表第 {} 列的配對鍵重複",
                i + 1
            );
        }
    }
    let excluded: HashSet<_> = right.iter().copied().collect();
    let fields: Vec<_> = (0..other[0].len())
        .filter(|i| !matches!(spec.mode, Mode::Anti) && !excluded.contains(i))
        .collect();
    let main_width = rows[0].len();
    let width = main_width + fields.len() + usize::from(spec.source);
    ensure!(width <= MAX_CELLS, "合併結果超過 {MAX_CELLS} 格");
    let mut extra = Vec::new();
    for &i in &fields {
        let title = &other[0][i];
        ensure!(
            names.insert(title),
            "兩份表格有同名輸出欄位 {title}，請先重新命名"
        );
        extra.push(title.clone());
    }
    if spec.source {
        ensure!(
            names.insert("_source"),
            "來源欄 _source 已存在，請先重新命名"
        );
        extra.push("_source".into());
    }
    drop(names);
    rows[0].extend(extra);
    // 在複製對照欄位以前限制展開量，避免多列配對到同一個大型儲存格。
    let mut remaining = 1024 * 1024usize;
    let mut result = Vec::new();
    let append_other = matches!(spec.mode, Mode::Full | Mode::Right | Mode::Unmatched);
    let mut used = if append_other {
        vec![false; other.len()]
    } else {
        Vec::new()
    };
    let mut charge = |value: &str| -> Result<String> {
        ensure!(value.len() <= remaining, "對照資料展開超過 1 MiB");
        remaining -= value.len();
        Ok(value.to_owned())
    };
    for (i, mut row) in rows.into_iter().enumerate() {
        if i > 0 {
            let found = key(&row, &left).and_then(|k| index.get(&k).copied());
            if append_other && let Some(n) = found {
                used[n] = true;
            }
            match spec.mode {
                Mode::Inner | Mode::Right if found.is_none() => continue,
                Mode::Anti | Mode::Unmatched if found.is_some() => continue,
                _ => {}
            }
            ensure!(
                result.len() < MAX_CELLS / width,
                "合併結果超過 {MAX_CELLS} 格"
            );
            for &j in &fields {
                row.push(charge(found.map_or("", |n| other[n][j].as_str()))?);
            }
            if spec.source {
                row.push(charge(if found.is_some() { "both" } else { "left" })?);
            }
        }
        result.push(row);
    }
    // 依對照表原順序附加未配對列。即使複合鍵不完整，也保留各欄原文。
    for (n, matched) in used.into_iter().enumerate().skip(1) {
        if matched {
            continue;
        }
        ensure!(
            result.len() < MAX_CELLS / width,
            "合併結果超過 {MAX_CELLS} 格"
        );
        let mut row = vec![String::new(); main_width];
        for (&l, &r) in left.iter().zip(&right) {
            row[l] = charge(&other[n][r])?;
        }
        for &j in &fields {
            row.push(charge(&other[n][j])?);
        }
        if spec.source {
            row.push(charge("right")?);
        }
        result.push(row);
    }
    encode(result, width, to)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn compound_keys_and_missing_rows() -> Result<()> {
        let a = "sku,store\n01,A\n01,A\n1,B\n,A";
        let b = "店\t貨號\t價\nA\t01\t9\nB\t01\t8\nA\t\t3";
        for (mode, want) in [
            ("left", "sku,store,價\n01,A,9\n01,A,9\n1,B,\n,A,"),
            ("inner", "sku,store,價\n01,A,9\n01,A,9"),
            ("anti", "sku,store\n1,B\n,A"),
        ] {
            let raw = serde_json::json!({"left":[1,2],"right":[2,1],"mode":mode});
            assert_eq!(
                join(a, "csv", "csv", b, "tsv", &raw.to_string())?.text,
                want
            );
        }
        Ok(())
    }
    #[test]
    fn reconcile_empty_and_overlapping_keys() -> Result<()> {
        let spec = r#"{"left":[2],"right":[1],"mode":"full","source":true}"#;
        let run = |a, b| join(a, "csv", "csv", b, "csv", spec);
        assert_eq!(
            run("name,id", "key,v\nx,X")?.text,
            "name,id,v,_source\n,x,X,right"
        );
        assert_eq!(
            run("name,id\na,x", "key,v")?.text,
            "name,id,v,_source\na,x,,left"
        );
        assert_eq!(
            run("name,id\na,x", "key,v\nx,X")?.text,
            "name,id,v,_source\na,x,X,both"
        );
        assert!(run("_source,id", "key,v").is_err());
        assert!(run("name,id", "key,_source").is_err());
        assert!(run("name,id", &format!("key,v\n{}", ",v\n".repeat(8192))).is_err());
        Ok(())
    }
    #[test]
    fn ambiguous_and_oversized_joins_fail() {
        let raw = r#"{"left":[1],"right":[1]}"#;
        for other in ["id,v\na,1\na,2", "id,name\na,1", "id,id\na,1", "id,\na,1"] {
            assert!(join("id,name\na,x", "csv", "csv", other, "csv", raw).is_err());
        }
        assert!(
            join(
                &format!("id\n{}", "a\n".repeat(10)),
                "csv",
                "csv",
                &format!("id,v\na,{}", "z".repeat(110000)),
                "csv",
                raw
            )
            .is_err()
        );
    }
}
