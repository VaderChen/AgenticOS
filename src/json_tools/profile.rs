//! 每筆只檢查第一層欄位。不保留來源值，也不把數字轉成浮點數。
use super::{OUTPUT_LIMIT, append_document, sort::token};
use anyhow::{Context, Result, ensure};
use std::collections::HashMap;

#[derive(Default, serde::Serialize)]
struct Field {
    name: String,
    missing: usize,
    nulls: usize,
    booleans: usize,
    numbers: usize,
    strings: usize,
    arrays: usize,
    objects: usize,
    #[serde(skip)]
    last_seen: usize,
}

#[derive(Default)]
struct Profile {
    records: usize,
    fields: Vec<Field>,
    positions: HashMap<String, usize>,
}

impl Profile {
    // 僅接收通過語法和深度檢查、已移除字串外空白的 JSON。
    fn add(&mut self, record: &str) -> Result<()> {
        let mut rest = record.strip_prefix('{').context("每筆資料必須是物件")?;
        self.records += 1;
        while !rest.starts_with('}') {
            let key = serde_json::from_str::<String>(token(&mut rest)?)?;
            let index = if let Some(&index) = self.positions.get(&key) {
                index
            } else {
                let index = self.fields.len();
                ensure!(index < 4096, "欄位總數超過 4096");
                self.positions.insert(key.clone(), index);
                self.fields.push(Field {
                    name: key,
                    ..Field::default()
                });
                index
            };
            let field = &mut self.fields[index];
            ensure!(field.last_seen != self.records, "同一筆資料有重複欄名");
            field.last_seen = self.records;
            rest = rest.strip_prefix(':').context("欄名後缺少冒號")?;
            match token(&mut rest)?.as_bytes()[0] {
                b'n' => field.nulls += 1,
                b't' | b'f' => field.booleans += 1,
                b'"' => field.strings += 1,
                b'[' => field.arrays += 1,
                b'{' => field.objects += 1,
                _ => field.numbers += 1,
            }
            rest = rest.strip_prefix(',').unwrap_or(rest);
        }
        Ok(())
    }

    fn finish(self) -> Result<String> {
        let mut out = format!(r#"{{"records":{},"fields":["#, self.records);
        for (i, mut field) in self.fields.into_iter().enumerate() {
            field.missing = self.records
                - (field.nulls
                    + field.booleans
                    + field.numbers
                    + field.strings
                    + field.arrays
                    + field.objects);
            if i != 0 {
                out.push(',');
            }
            out.push('\n');
            out.push_str(&serde_json::to_string(&field)?);
        }
        out.push_str("\n]}");
        ensure!(out.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        Ok(out)
    }
}

pub(super) fn run(text: &str, lines: bool) -> Result<String> {
    let mut profile = Profile::default();
    let mut compact = String::new();
    if lines {
        for (i, line) in text.lines().enumerate() {
            if line.trim_matches([' ', '\t', '\r']).is_empty() {
                continue;
            }
            compact.clear();
            append_document(line, "compact", &mut compact, 0)
                .and_then(|_| profile.add(&compact))
                .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
        }
    } else {
        append_document(text, "compact", &mut compact, 0)?;
        let mut rest = compact.strip_prefix('[').context("請輸入 JSON 物件陣列")?;
        while !rest.starts_with(']') {
            let record = token(&mut rest)?;
            let number = profile.records + 1;
            profile
                .add(record)
                .map_err(|e| anyhow::anyhow!("第 {number} 筆，{e}"))?;
            rest = rest.strip_prefix(',').unwrap_or(rest);
        }
    }
    profile.finish()
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};

    #[test]
    fn field_profile_tracks_missing_null_and_mixed_types() -> Result<()> {
        let records = [
            r#"{"id":1e999,"a/b":null}"#,
            r#"{"id":"01","a/b":[]}"#,
            r#"{"id":true,"a/b":{"nested":99}}"#,
            "{}",
        ];
        let a = run(&format!("[{}]", records.join(",")), false)?;
        assert_eq!(a, run(&records.join("\r\n \t\n"), true)?);
        assert_eq!(
            serde_json::from_str::<Value>(&a)?,
            json!({"records":4,"fields":[
                {"name":"id","missing":1,"nulls":0,"booleans":1,"numbers":1,"strings":1,"arrays":0,"objects":0},
                {"name":"a/b","missing":1,"nulls":1,"booleans":0,"numbers":0,"strings":0,"arrays":1,"objects":1}
            ]})
        );
        assert_eq!(run("[]", false)?, run(" \n\t", true)?);
        assert!(run(r#"[{"a":1,"\u0061":2}]"#, false).is_err());
        assert!(
            run("{}\n\nfalse", true)
                .unwrap_err()
                .to_string()
                .contains("第 3 行")
        );
        let fields = (0..4097).map(|i| format!(r#""{i}":0"#)).collect::<Vec<_>>();
        assert!(run(&format!("{{{}}}", fields[..4096].join(",")), true).is_ok());
        assert!(run(&format!("{{{}}}", fields.join(",")), true).is_err());
        Ok(())
    }
}
