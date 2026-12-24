//! 從已驗證的 JSON 詞元合併同一位置的型別，不保存範例值或整份語法樹。
use super::{OUTPUT_LIMIT, append_with_limit, sort::token};
use anyhow::{Result, ensure};
use serde_json::{Value, json};
use std::collections::BTreeMap;

const TYPES: [&str; 7] = [
    "null", "boolean", "integer", "number", "string", "array", "object",
];

#[derive(Default)]
struct Shape {
    types: [bool; 7],
    objects: usize,
    fields: BTreeMap<String, Field>,
    items: Option<Box<Shape>>,
}

#[derive(Default)]
struct Field {
    last: usize,
    present: usize,
    shape: Shape,
}

impl Shape {
    // 外層已驗證結構並移除字串外的空白，每個物件用流水號檢查重複鍵。
    fn observe(&mut self, rest: &mut &str, fields: &mut usize) -> Result<()> {
        match rest.as_bytes()[0] {
            b'{' => {
                self.types[6] = true;
                self.objects += 1;
                *rest = &rest[1..];
                while !rest.starts_with('}') {
                    let name = serde_json::from_str::<String>(token(rest)?)?;
                    let field = self.fields.entry(name).or_default();
                    ensure!(field.last != self.objects, "JSON 物件有重複鍵");
                    if field.present == 0 {
                        *fields += 1;
                        ensure!(*fields <= 4096, "規格欄位總數超過 4096");
                    }
                    field.present += 1;
                    field.last = self.objects;
                    *rest = &rest[1..];
                    field.shape.observe(rest, fields)?;
                    *rest = rest.strip_prefix(',').unwrap_or(rest);
                }
                *rest = &rest[1..];
            }
            b'[' => {
                self.types[5] = true;
                *rest = &rest[1..];
                while !rest.starts_with(']') {
                    self.items
                        .get_or_insert_with(Default::default)
                        .observe(rest, fields)?;
                    *rest = rest.strip_prefix(',').unwrap_or(rest);
                }
                *rest = &rest[1..];
            }
            _ => {
                let raw = token(rest)?;
                let kind = match raw.as_bytes()[0] {
                    b'n' => 0,
                    b't' | b'f' => 1,
                    b'"' => {
                        if raw.contains('\\') {
                            serde_json::from_str::<String>(raw)?;
                        }
                        4
                    }
                    _ if raw.contains(['.', 'e', 'E']) => 3,
                    _ => 2,
                };
                self.types[kind] = true;
            }
        }
        Ok(())
    }

    fn schema(mut self) -> Value {
        if self.types[3] {
            self.types[2] = false;
        }
        let types: Vec<_> = TYPES
            .into_iter()
            .zip(self.types)
            .filter_map(|(name, seen)| seen.then_some(name))
            .collect();
        let mut out = Value::Object(Default::default());
        if let Some(item) = self.items {
            out["items"] = item.schema();
        }
        if !self.fields.is_empty() {
            let mut required = Vec::new();
            let mut properties = serde_json::Map::new();
            for (name, field) in self.fields {
                if field.present == self.objects {
                    required.push(name.clone());
                }
                properties.insert(name, field.shape.schema());
            }
            out["properties"] = Value::Object(properties);
            if !required.is_empty() {
                out["required"] = json!(required);
            }
        }
        out["type"] = if types.len() == 1 {
            json!(types[0])
        } else {
            json!(types)
        };
        out
    }
}

pub(super) fn derive(text: &str, lines: bool) -> Result<(Value, usize)> {
    let mut records = 0;
    let mut shape = Shape::default();
    let mut fields = 0;
    // 逐行共用同一份規格，暫存空間只需容納最長的一筆。
    let mut compact = String::new();
    let mut add = |record: &str| -> Result<()> {
        compact.clear();
        append_with_limit(record, "compact", &mut compact, 0, 20)?;
        records += 1;
        shape.observe(&mut compact.as_str(), &mut fields)
    };
    if lines {
        for (i, line) in text.lines().enumerate() {
            if !line.trim_matches([' ', '\t', '\r']).is_empty() {
                add(line).map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
            }
        }
        ensure!(records > 0, "請提供至少一筆 JSONL 資料");
    } else {
        add(text)?;
    }
    drop(compact);
    Ok((shape.schema(), records))
}

pub(super) fn infer(text: &str, lines: bool) -> Result<String> {
    let (schema, _) = derive(text, lines)?;
    let result = serde_json::to_string_pretty(&schema)?;
    ensure!(result.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::data::json_tools::schema::Schema;

    fn infer(text: &str) -> Result<String> {
        super::infer(text, false)
    }
    #[test]
    fn schema_accepts_samples() -> Result<()> {
        for text in [
            r#"[{"id":1,"b":false},{"id":null,"a":[]},7,{"id":2.5}]"#,
            r#"{"a":[[],[{"x":"ok"}],[{"y":true}]]}"#,
            r#"[{},{"a":1}]"#,
            "[1e2,3]",
            "null",
            "[]",
        ] {
            let s: Value = serde_json::from_str(&infer(text)?)?;
            assert!(Schema::new(&s)?.matches(&serde_json::from_str(text)?)?);
        }
        let s: Value =
            serde_json::from_str(&infer(r#"[{"id":1,"b":false},{"id":null},7,{"id":2.5}]"#)?)?;
        assert_eq!(s["items"]["required"], json!(["id"]));
        assert_eq!(
            s["items"]["properties"]["id"]["type"],
            json!(["null", "number"])
        );
        assert!(!Schema::new(&s)?.matches(&json!([{"b":true}]))?);
        assert!(infer(r#"[{"a":0,"\u0061":1}]"#).is_err());
        assert!(infer(&format!("{}0{}", "[".repeat(21), "]".repeat(21))).is_err());
        Ok(())
    }
}
