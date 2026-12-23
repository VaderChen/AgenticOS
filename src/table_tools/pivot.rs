//! 先依列鍵與類別分組，再把各組的統計值放到對應欄位。
use super::{MAX_CELLS, Rows, grouped, indices};
use anyhow::{Result, ensure};
use std::collections::{HashMap, HashSet};

pub(super) fn expand(
    rows: &Rows,
    width: usize,
    keys: &[usize],
    pivot: &[usize],
    metrics: &[(&str, usize)],
    totals: bool,
    column_totals: bool,
) -> Result<(Rows, Option<Vec<String>>)> {
    ensure!(
        !keys.is_empty() && pivot.len() == 1,
        "樞紐分析需要分組欄及一個樞紐欄"
    );
    let span = metrics.len().max(1);
    let field = indices(pivot, width)?[0];
    ensure!(!keys.contains(&field), "樞紐欄不可同時作為分組欄");
    let mut axes = keys.to_vec();
    axes.push(field);
    let groups = grouped(rows, 1, &axes, metrics)?;
    let mut header = groups[0][..keys.len()].to_vec();
    let mut columns = HashMap::new();
    let mut positions = HashMap::new();
    let mut remaining = super::MAX_BYTES;
    for row in &groups[1..] {
        let name = row[keys.len()].as_str();
        if !columns.contains_key(name) {
            ensure!(!name.trim().is_empty(), "樞紐分析欄名不可空白");
            columns.insert(name, header.len());
            if span == 1 {
                header.push(name.to_owned());
            } else {
                for metric in &groups[0][axes.len() + 1..] {
                    let bytes = name.len() + 1 + metric.len();
                    ensure!(bytes <= remaining, "樞紐分析欄名超過 256 KiB");
                    remaining -= bytes;
                    header.push(format!("{name}_{metric}"));
                }
            }
        }
        let next = positions.len() + 1;
        positions.entry(&row[..keys.len()]).or_insert(next);
    }
    if totals {
        header.extend(
            groups[0][groups[0].len() - span..]
                .iter()
                .map(|s| format!("total_{s}")),
        );
    }
    let mut seen = HashSet::new();
    ensure!(
        header
            .iter()
            .all(|s| !s.trim().is_empty() && seen.insert(s)),
        "樞紐分析輸出欄名不可空白或重複"
    );
    let width = header.len();
    ensure!(
        (positions.len() + 1 + usize::from(column_totals && !positions.is_empty())) * width <= MAX_CELLS,
        "樞紐分析結果超過 {MAX_CELLS} 格"
    );
    let mut output = Vec::with_capacity(positions.len() + 1);
    output.push(header);
    for row in &groups[1..] {
        let fields = &row[..keys.len()];
        let index = positions[fields];
        if index == output.len() {
            let mut record = fields.to_vec();
            record.resize_with(width, String::new);
            output.push(record);
        }
        let column = columns[row[keys.len()].as_str()];
        output[index][column..column + span].clone_from_slice(&row[row.len() - span..]);
    }
    drop(positions);
    drop(columns);
    drop(groups);
    if totals {
        // 平均、中位數、相異值等都需要跨類別的原始明細。沿用相同的分組順序。
        for (target, mut row) in output[1..]
            .iter_mut()
            .zip(grouped(rows, 1, keys, metrics)?.into_iter().skip(1))
        {
            debug_assert_eq!(target[..keys.len()], row[..keys.len()]);
            target.truncate(width - span);
            target.extend(row.drain(row.len() - span..));
        }
    }
    // grouped 以第一次出現的順序回傳類別，與上方展開的欄序相同。
    if !column_totals || output.len() == 1 {
        return Ok((output, None));
    }
    let mut footer = vec![String::new(); keys.len()];
    footer[0] = "total".into();
    ensure!(
        output[1..].iter().all(|row| row[..keys.len()] != footer),
        "分組鍵與總計標籤 total 重複，請先調整分組值"
    );
    for mut row in grouped(rows, 1, &[field], metrics)?.into_iter().skip(1) {
        footer.extend(row.drain(row.len() - span..));
    }
    if totals {
        let mut grand = grouped(rows, 1, &[], metrics)?.pop().unwrap();
        footer.extend(grand.drain(grand.len() - span..));
    }
    debug_assert_eq!(footer.len(), width);
    Ok((output, Some(footer)))
}

/// 保留未選欄的原始順序。先核算展開量，避免重複複製過長的鍵值或欄名。
pub(super) fn unpivot(rows: &Rows, fields: &[usize]) -> Result<Rows> {
    let names = &rows[0];
    let selected: HashSet<_> = fields.iter().copied().collect();
    let keys: Vec<_> = (0..names.len()).filter(|i| !selected.contains(i)).collect();
    let size = 1 + (rows.len() - 1) * fields.len();
    ensure!(
        size <= MAX_CELLS / (keys.len() + 2),
        "欄轉列結果超過 {MAX_CELLS} 格"
    );
    let mut seen = HashSet::new();
    ensure!(
        names
            .iter()
            .all(|s| !s.trim().is_empty() && seen.insert(s.as_str())),
        "欄名不能空白或重複"
    );
    ensure!(
        keys.iter()
            .all(|&i| !matches!(names[i].as_str(), "variable" | "value")),
        "保留欄名與 variable 或 value 重複"
    );
    let labels: usize = fields.iter().map(|&i| names[i].len()).sum();
    let mut remaining = super::MAX_BYTES;
    let mut output = Vec::with_capacity(size);
    let mut heading: Vec<_> = keys.iter().map(|&i| names[i].clone()).collect();
    heading.extend(["variable".into(), "value".into()]);
    output.push(heading);
    for row in &rows[1..] {
        let key_bytes: usize = keys.iter().map(|&i| row[i].len()).sum();
        let extra = labels + key_bytes * (fields.len() - 1);
        ensure!(extra <= remaining, "欄轉列新增文字超過 256 KiB");
        remaining -= extra;
        for &col in fields {
            let mut record = Vec::with_capacity(keys.len() + 2);
            record.extend(keys.iter().map(|&i| row[i].clone()));
            record.extend([names[col].clone(), row[col].clone()]);
            output.push(record);
        }
    }
    Ok(output)
}

#[cfg(test)]
mod tests {
    use super::super::{Query, query};
    use anyhow::Result;

    #[test]
    fn unpivot_validates_shape_and_preserves_text() -> Result<()> {
        let run = |input: &str, spec: &str| -> Result<String> {
            Ok(query(input, "csv", "csv", &Query::parse(spec)?)?.text)
        };
        let spec = r#"{"header":true,"unpivot":[2,3]}"#;
        let input = "店,01,02\n甲,001,\n乙,2,3";
        assert_eq!(
            run(input, spec)?,
            "店,variable,value\n甲,01,001\n甲,02,\n乙,01,2\n乙,02,3"
        );
        assert_eq!(
            run(
                input,
                r#"{"header":true,"unpivot":[2,3],"filter":{"column":1,"equals":"乙"},"sort":{"column":3,"numeric":true,"descending":true},"columns":[3,2],"limit":1}"#
            )?,
            "value,variable\n3,02"
        );
        assert_eq!(
            run("A,B", r#"{"header":true,"unpivot":[1,2]}"#)?,
            "variable,value"
        );
        for q in [
            r#"{"unpivot":[1]}"#,
            r#"{"header":true,"unpivot":[2,2]}"#,
            r#"{"header":true,"unpivot":[1],"sum":[2]}"#,
            r#"{"header":true,"unpivot":[]}"#,
        ] {
            assert!(run(input, q).is_err());
        }
        for bad in ["value,A,B", "A,B,B", "A, ,C"] {
            assert!(run(bad, spec).is_err());
        }
        let large = format!("A,{},C\n1,2,3\n1,2,3", "x".repeat(135000));
        assert!(
            run(&large, spec)
                .unwrap_err()
                .to_string()
                .contains("256 KiB")
        );
        let dense = format!("A,B,C{}", "\n1,2,3".repeat(5500));
        assert!(run(&dense, spec).unwrap_err().to_string().contains("32768"));
        Ok(())
    }

    #[test]
    fn pivot_totals_use_filtered_details() -> Result<()> {
        let run = |data: &str, spec: &str| -> Result<String> {
            Ok(query(data, "csv", "csv", &Query::parse(spec)?)?.text)
        };
        let data = "區,月,額\n甲,A,2\n乙,B,6\n甲,B,2\n甲,A,8\n甲,C,100";
        let stats = r#"{"header":true,"group_by":[1],"pivot":[2],"pivot_totals":true,"avg":[3],"median":[3],"distinct":[3],"filter":{"column":2,"one_of":["A","B"]},"sort":{"column":8,"numeric":true,"descending":true},"columns":[1,8,9,10]}"#;
        assert_eq!(
            run(data, stats)?,
            "區,total_avg_3,total_median_3,total_distinct_3\n乙,6,6,1\n甲,4,2,2"
        );
        let counts = r#"{"header":true,"group_by":[1],"pivot":[2],"pivot_totals":true}"#;
        assert_eq!(
            run(data, counts)?,
            "區,A,B,C,total_count\n甲,2,1,1,4\n乙,,1,,1"
        );
        assert_eq!(run("區,月", counts)?, "區,total_count");
        assert!(run("區,月\n甲,total_count", counts).is_err());
        assert!(run(data, r#"{"pivot_totals":true}"#).is_err());
        Ok(())
    }

    #[test]
    fn pivot_orders_filters_and_checks_sparse_size() -> Result<()> {
        let input = "區,月,件數\n甲,02,0.1\n乙,01,3\n甲,02,0.2\n甲,01,7";
        let run = |data: &str, spec: &str| -> Result<String> {
            Ok(query(data, "csv", "csv", &Query::parse(spec)?)?.text)
        };
        let count = r#"{"header":true,"group_by":[1],"pivot":[2]}"#;
        assert_eq!(run(input, count)?, "區,02,01\n甲,2,1\n乙,,1");
        assert_eq!(
            run(
                input,
                r#"{"header":true,"group_by":[1],"pivot":[2],"sum":[3],"sort":{"column":3,"numeric":true},"columns":[3,1,2]}"#
            )?,
            "01,區,02\n3,乙,\n7,甲,0.3"
        );
        assert_eq!(
            run(
                input,
                r#"{"header":true,"group_by":[1],"pivot":[2],"filter":{"column":2,"equals":"02"},"avg":[3]}"#
            )?,
            "區,02\n甲,0.15"
        );
        let multi = r#"{"header":true,"group_by":[1],"pivot":[2],"avg":[3],"max":[3]}"#;
        assert_eq!(
            run(input, multi)?,
            "區,02_avg_3,02_max_3,01_avg_3,01_max_3\n甲,0.15,0.2,7,7\n乙,,,3,3"
        );
        assert!(run("02_avg_3,月,件數\n甲,02,1", multi).is_err());
        assert!(run("區,月,件數\n甲, ,1", multi).is_err());
        assert!(run(&format!("區,月,件數\n甲,{},1", "x".repeat(132000)), multi).is_err());
        assert_eq!(run("區,月", count)?, "區");
        for invalid in ["區,月\n甲,區", "區,月\n甲, "] {
            assert!(run(invalid, count).is_err());
        }
        for invalid in [
            r#"{"group_by":[1],"pivot":[2]}"#,
            r#"{"header":true,"pivot":[2]}"#,
            r#"{"header":true,"group_by":[1],"pivot":[1]}"#,
        ] {
            assert!(run(input, invalid).is_err());
        }
        let sparse = (0..200).fold(String::from("區,月"), |mut s, i| {
            s.push_str(&format!("\n{i},{i}"));
            s
        });
        assert!(
            run(&sparse, count)
                .unwrap_err()
                .to_string()
                .contains("32768")
        );
        Ok(())
    }

    #[test]
    fn column_totals_recalculate_filtered_unpaged_records() -> Result<()> {
        let input = "區,月,額,會員\n乙,二,1,A\n甲,一,9,A\n乙,二,2,B\n甲,二,3,A\n略,一,100,C";
        let run = |options: &str| -> Result<String> {
            let raw = format!(r#"{{"header":true,"group_by":[1],"pivot":[2],"pivot_column_totals":true,"filter":{{"column":1,"not_equals":"略"}},{options}}}"#);
            Ok(query(input, "csv", "csv", &Query::parse(&raw)?)?.text)
        };
        assert_eq!(run(r#""pivot_totals":true"#)?,
            "區,二,一,total_count\n乙,2,,2\n甲,1,1,2\ntotal,3,1,4");
        assert_eq!(run(r#""avg":[3],"distinct":[4],"pivot_totals":true,"limit":1"#)?,
            "區,二_avg_3,二_distinct_4,一_avg_3,一_distinct_4,total_avg_3,total_distinct_4\n乙,1.5,2,,,1.5,2\ntotal,2,2,9,1,3.75,2");
        assert_eq!(run(r#""sort":{"column":1,"descending":true},"median":[3],"rank":[2],"columns":[1,2,4],"offset":1"#)?,
            "區,二,rank_2\n乙,1.5,2\ntotal,2,");
        assert_eq!(run(r#""limit":0"#)?, "區,二,一");
        assert_eq!(run(r#""offset":2"#)?, "區,二,一");
        Ok(())
    }

    #[test]
    fn column_totals_require_pivot_and_unambiguous_label() -> Result<()> {
        let run = |text: &str, options: &str| -> Result<String> {
            let raw = format!(r#"{{"header":true,"pivot_column_totals":true,{options}}}"#);
            Ok(query(text, "csv", "csv", &Query::parse(&raw)?)?.text)
        };
        let spec = r#""group_by":[1,2],"pivot":[3]"#;
        assert_eq!(run("區,店,月\ntotal,南,一\n北,東,二", spec)?,
                   "區,店,一,二\ntotal,南,1,\n北,東,,1\ntotal,,1,1");
        assert_eq!(run("區,店,月", spec)?, "區,店");
        assert!(run("區,店,月\ntotal,,一", spec).is_err());
        assert!(run("區,店,月\n甲,乙,一", r#""group_by":[1]"#).is_err());
        let mut edge = "鍵,欄".to_string();
        for n in 0..255 {
            edge.push_str(&format!("\n{n},{}", n % 127));
        }
        assert!(run(&edge, r#""group_by":[1],"pivot":[2]"#).is_err());
        Ok(())
    }
}
