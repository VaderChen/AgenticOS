//! 只重排已驗證的原文片段，保留同名鍵、字串跳脫寫法及數值精度。
use super::{append_with_limit, sort::token};
use anyhow::{Context, Result, ensure};

pub(super) fn convert(text: &str, encode: bool) -> Result<String> {
    let mut compact = String::with_capacity(text.len());
    // 物件轉成鍵值對時，每個值會多一層陣列。
    append_with_limit(
        text,
        "compact",
        &mut compact,
        0,
        if encode { 127 } else { 128 },
    )?;
    let mut rest = if encode {
        compact.strip_prefix('{').context("請輸入 JSON 物件")?
    } else {
        compact.strip_prefix('[').context("請輸入鍵值對陣列")?
    };
    let mut output = String::with_capacity(compact.len());
    output.push(if encode { '[' } else { '{' });
    let mut index = 0;
    while rest.len() > 1 {
        if index > 0 {
            output.push(',');
        }
        index += 1;
        if encode {
            output.push('[');
            output.push_str(token(&mut rest)?);
            rest = rest.strip_prefix(':').context("鍵名後缺少冒號")?;
            output.push(',');
            output.push_str(token(&mut rest)?);
            output.push(']');
        } else {
            let invalid = || format!("第 {index} 項須為 [字串鍵名, 值]");
            rest = rest.strip_prefix('[').with_context(invalid)?;
            ensure!(rest.starts_with('"'), "{}", invalid());
            output.push_str(token(&mut rest)?);
            rest = rest.strip_prefix(',').with_context(invalid)?;
            output.push(':');
            output.push_str(token(&mut rest)?);
            rest = rest.strip_prefix(']').with_context(invalid)?;
        }
        rest = rest.strip_prefix(',').unwrap_or(rest);
    }
    output.push(if encode { ']' } else { '}' });
    Ok(output)
}
