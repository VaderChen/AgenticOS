//! 只處理已通過語法與深度檢查的緊湊 JSON，避免將物件轉成會合併同名鍵的映射。
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Deserializer, value::RawValue};

pub(super) fn sorted(mut text: &str, strict: bool) -> Result<String> {
    let mut out = String::with_capacity(text.len());
    write_value(&mut text, &mut out, strict)?;
    ensure!(text.is_empty(), "JSON 有多餘的內容");
    Ok(out)
}

pub(super) fn token<'a>(text: &mut &'a str) -> Result<&'a str> {
    let raw = <&RawValue>::deserialize(&mut Deserializer::from_str(text))?.get();
    *text = &text[raw.len()..];
    Ok(raw)
}

fn write_value(text: &mut &str, out: &mut String, strict: bool) -> Result<()> {
    if let Some(rest) = text.strip_prefix('[') {
        *text = rest;
        out.push('[');
        while !text.starts_with(']') {
            write_value(text, out, strict)?;
            if let Some(rest) = text.strip_prefix(',') {
                *text = rest;
                out.push(',');
            }
        }
        *text = &text[1..];
        out.push(']');
    } else if let Some(rest) = text.strip_prefix('{') {
        *text = rest;
        let mut fields = Vec::new();
        let mut values = String::new();
        while !text.starts_with('}') {
            let key = token(text)?;
            let name = serde_json::from_str::<String>(key)?;
            *text = text
                .strip_prefix(':')
                .ok_or_else(|| anyhow::anyhow!("JSON 鍵名後缺少冒號"))?;
            let start = values.len();
            write_value(text, &mut values, strict)?;
            fields.push((name, key, start..values.len()));
            if let Some(rest) = text.strip_prefix(',') {
                *text = rest;
            }
        }
        *text = &text[1..];
        // 與 WebView 使用相同的 UTF-16 排序。穩定排序保留重複鍵的相對順序。
        fields.sort_by(|a, b| a.0.encode_utf16().cmp(b.0.encode_utf16()));
        ensure!(
            !strict || fields.windows(2).all(|p| p[0].0 != p[1].0),
            "JSON 物件有重複鍵"
        );
        out.push('{');
        for (i, (_, key, range)) in fields.into_iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push_str(key);
            out.push(':');
            out.push_str(&values[range]);
        }
        out.push('}');
    } else {
        let raw = token(text)?;
        if strict && raw.starts_with('"') {
            serde_json::from_str::<String>(raw)?;
        }
        out.push_str(raw);
    }
    Ok(())
}
