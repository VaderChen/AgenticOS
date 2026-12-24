//! 逐層處理物件欄位，保留陣列索引及數值原文。
use super::{append_document, sort::token};
use anyhow::{Result, ensure};

use std::collections::HashSet;

#[derive(Clone, Copy, PartialEq)]
pub(super) enum Operation {
    StripNulls,
    Camel,
    Snake,
    Pascal,
    Kebab,
    Constant,
}

pub(super) fn operation(mode: &str) -> Option<Operation> {
    match mode {
        "strip-nulls" => Some(Operation::StripNulls),
        "camel-keys" => Some(Operation::Camel),
        "snake-keys" => Some(Operation::Snake),
        "pascal-keys" => Some(Operation::Pascal),
        "kebab-keys" => Some(Operation::Kebab),
        "constant-keys" => Some(Operation::Constant),
        _ => None,
    }
}

// 只處理 ASCII 識別字，保留前後底線。縮寫末尾遇一般單字時切開，如 HTTPServer。
fn convert(key: &str, op: Operation) -> String {
    let body = key.trim_matches('_');
    if body.is_empty()
        || !body
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-' | b' '))
        || !body.as_bytes()[0].is_ascii_alphabetic()
        || !body.as_bytes().last().unwrap().is_ascii_alphanumeric()
    {
        return key.to_owned();
    }
    let mut out = "_".repeat(key.len() - key.trim_start_matches('_').len());
    let bytes = body.as_bytes();
    let mut boundary = false;
    for (i, &c) in bytes.iter().enumerate() {
        if !c.is_ascii_alphanumeric() {
            boundary = true;
            continue;
        }
        if i > 0 && c.is_ascii_uppercase() {
            boundary |= bytes[i - 1].is_ascii_lowercase()
                || bytes[i - 1].is_ascii_digit()
                || bytes.get(i + 1).is_some_and(u8::is_ascii_lowercase);
        }
        if boundary {
            match op {
                Operation::Snake | Operation::Constant => out.push('_'),
                Operation::Kebab => out.push('-'),
                _ => {}
            }
        }
        let upper = match op {
            Operation::Camel => boundary,
            Operation::Pascal => i == 0 || boundary,
            Operation::Constant => true,
            _ => false,
        };
        out.push(if upper { c.to_ascii_uppercase() } else { c.to_ascii_lowercase() } as char);
        boundary = false;
    }
    out.push_str(&key[key.trim_end_matches('_').len()..]);
    out
}

pub(super) fn append(text: &str, out: &mut String, op: Operation) -> Result<()> {
    let mut compact = String::with_capacity(text.len());
    append_document(text, "compact", &mut compact, 0)?;
    let mut rest = compact.as_str();
    write_value(&mut rest, out, op)?;
    ensure!(rest.is_empty(), "JSON 有多餘的內容");
    Ok(())
}

// 輸入已驗證並限制深度。每次消耗一個值，不重複掃描子樹。
fn write_value(rest: &mut &str, out: &mut String, op: Operation) -> Result<()> {
    let (open, close) = match rest.as_bytes()[0] {
        b'{' => ('{', '}'),
        b'[' => ('[', ']'),
        _ => {
            out.push_str(token(rest)?);
            return Ok(());
        }
    };
    out.push(open);
    *rest = &rest[1..];
    let mut first = true;
    let mut names = HashSet::new();
    while !rest.starts_with(close) {
        let key = if open == '{' {
            let name = token(rest)?;
            *rest = &rest[1..]; // 冒號
            Some(name)
        } else {
            None
        };
        if op == Operation::StripNulls && key.is_some() && rest.starts_with("null") {
            *rest = &rest[4..];
        } else {
            if !first {
                out.push(',');
            }
            first = false;
            if let Some(name) = key {
                if op == Operation::StripNulls {
                    out.push_str(name);
                } else {
                    let original: String = serde_json::from_str(name)?;
                    let changed = convert(&original, op);
                    if changed == original {
                        out.push_str(name);
                    } else {
                        out.push_str(&serde_json::to_string(&changed)?);
                    }
                    ensure!(names.insert(changed), "鍵名轉換後出現重複欄位");
                }
                out.push(':');
            }
            write_value(rest, out, op)?;
        }
        *rest = rest.strip_prefix(',').unwrap_or(rest);
    }
    *rest = &rest[1..];
    out.push(close);
    Ok(())
}

#[cfg(test)]
mod tests {
    use crate::data::json_tools::transform;

    #[test]
    fn case_conversion_preserves_paths_values_and_record_boundaries() {
        let source = r#"{"XMLHttpRequest":"API_Key","_URLValue_":1e999,"db.host":-0,"角色ID":null,"/a/B":[{"item_no":9007199254740993}]}"#;
        let expected = r#"{"xmlHttpRequest":"API_Key","_urlValue_":1e999,"db.host":-0,"角色ID":null,"/a/B":[{"itemNo":9007199254740993}]}"#;
        assert_eq!(transform(source, "camel-keys").unwrap(), expected);
        let lines = "{\"ID\":1}\r\n \r\n{\"id\":2}\r\n";
        assert_eq!(
            transform(lines, "snake-keys-jsonl").unwrap(),
            "{\"id\":1}\n{\"id\":2}"
        );
        let failed = format!("{lines}{}", r#"{"nested":[{"userID":1,"user\u005fid":2}]}"#);
        let message = transform(&failed, "snake-keys-jsonl")
            .unwrap_err()
            .to_string();
        assert!(message.contains("第 4 行") && message.contains("重複欄位"));
    }
}
