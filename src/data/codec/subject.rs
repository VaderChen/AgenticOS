//! 單一郵件主旨值。每個編碼詞都必須獨立構成完整文字。
use super::{Engine, STANDARD};
use anyhow::{Result, bail, ensure};

fn check(text: &str) -> Result<()> {
    ensure!(
        !text.chars().any(|c| c.is_control() && c != '\t'),
        "主旨不可包含換行或控制字元"
    );
    Ok(())
}

pub(super) fn encode(input: &[u8]) -> Result<Vec<u8>> {
    let mut rest = std::str::from_utf8(input)?;
    check(rest)?;
    let mut out = String::new();
    // 39 位元組編成 52 字元，連同編碼標記與 Subject 欄名仍可放在第一行。
    while !rest.is_empty() {
        let mut end = rest.len().min(39);
        while !rest.is_char_boundary(end) {
            end -= 1;
        }
        if !out.is_empty() {
            out.push_str("\r\n ");
        }
        out.push_str("=?UTF-8?B?");
        STANDARD.encode_string(&rest.as_bytes()[..end], &mut out);
        out.push_str("?=");
        rest = &rest[end..];
    }
    Ok(out.into_bytes())
}

fn decode_word(word: &str) -> Result<Vec<u8>> {
    ensure!(word.len() <= 75, "主旨編碼詞過長");
    let inner = word
        .strip_prefix("=?")
        .and_then(|s| s.strip_suffix("?="))
        .ok_or_else(|| anyhow::anyhow!("主旨編碼詞不完整"))?;
    let mut parts = inner.split('?');
    let (Some(charset), Some(kind), Some(data), None) =
        (parts.next(), parts.next(), parts.next(), parts.next())
    else {
        bail!("主旨編碼詞格式錯誤");
    };
    let ascii = charset.eq_ignore_ascii_case("us-ascii");
    ensure!(
        ascii || charset.eq_ignore_ascii_case("utf-8"),
        "主旨僅支援 UTF-8 與 US-ASCII"
    );
    ensure!(!data.is_empty(), "主旨編碼詞不可為空");
    let bytes = if kind.eq_ignore_ascii_case("b") {
        STANDARD.decode(data)?
    } else if kind.eq_ignore_ascii_case("q") {
        let mut out = Vec::with_capacity(data.len());
        let mut chars = data.bytes();
        while let Some(c) = chars.next() {
            out.push(match c {
                b'_' => b' ',
                b'=' => {
                    let mut digit = || {
                        chars
                            .next()
                            .and_then(|v| (v as char).to_digit(16))
                            .ok_or_else(|| anyhow::anyhow!("主旨 Q 編碼錯誤"))
                    };
                    (digit()? * 16 + digit()?) as u8
                }
                byte => byte,
            });
        }
        out
    } else {
        bail!("主旨僅支援 B 或 Q 編碼");
    };
    ensure!(!ascii || bytes.is_ascii(), "主旨包含非 ASCII 資料");
    check(std::str::from_utf8(&bytes)?)?;
    Ok(bytes)
}

pub(super) fn decode(input: &[u8]) -> Result<Vec<u8>> {
    ensure!(input.is_ascii(), "編碼主旨須為 ASCII");
    let text = std::str::from_utf8(input)?.replace("\r\n", "\n");
    let mut out = Vec::with_capacity(input.len());
    let mut previous = false;
    for (i, line) in text.split('\n').enumerate() {
        check(line)?;
        ensure!(
            i == 0 || line.starts_with([' ', '\t']),
            "主旨續行須以空白開頭"
        );
    }
    let unfolded = text.replace('\n', "");
    let mut rest = unfolded.as_str();
    while !rest.is_empty() {
        let token = rest.trim_start_matches([' ', '\t']);
        let word = &token[..token.find([' ', '\t']).unwrap_or(token.len())];
        let encoded = word.starts_with("=?");
        if !(previous && encoded) {
            out.extend_from_slice(&rest.as_bytes()[..rest.len() - token.len()]);
        }
        if encoded {
            out.extend(decode_word(word)?);
        } else {
            out.extend_from_slice(word.as_bytes());
        }
        previous = encoded;
        rest = &token[word.len()..];
    }
    Ok(out)
}
