//! 在位元組層轉換表示法。僅命令列可讀寫未編碼的二進位資料。
mod base58;
mod base85;
mod hexdump;
mod subject;
mod quoted_printable;
use anyhow::{Context, Result, bail, ensure};
use base64::{
    Engine,
    engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD},
};
use serde_json::json;
use std::io::{Read, Write};

pub(crate) const ID: &str = "development.codec";
pub(crate) const FORMATS: [&str; 29] = [
    "utf8",
    "base64",
    "base64url",
    "base32",
    "base32hex",
    "base58",
    "ascii85",
    "base85",
    "z85",
    "hex",
    "url",
    "form",
    "json-string",
    "xml-text",
    "codepoints",
    "unicode-escape",
    "binary",
    "octal",
    "json-bytes",
    "hex-array",
    "hex-escape",
    "utf8-lf",
    "utf8-crlf",
    "utf8-cr",
    "hexdump",
    "quoted-printable",
    "utf16le-hex",
    "utf16be-hex",
    "mime-subject",
];
const LIMIT: usize = 1 << 20;
const HELP: &str = "agenticos --codec 來源格式 目標格式 [檔案|-]
utf8-lf、utf8-crlf、utf8-cr 將混合換行統一成指定格式，保留末尾換行狀態。
可用格式為 utf8、utf8-lf、utf8-crlf、utf8-cr、base64、base64url、base32、base32hex、base58、ascii85、base85、z85、hex、url、form、json-string、xml-text、codepoints、unicode-escape、binary、octal、json-bytes、hex-array、hex-escape、hexdump、quoted-printable、utf16le-hex、utf16be-hex、mime-subject 和 raw。
utf16le-hex 和 utf16be-hex 用十六進位表示 UTF-16。命令列另支援 utf16le、utf16be 直接讀寫二進位檔，保留原有 BOM。
base58 使用 Bitcoin 字母表，最多 4096 位元組，保留前置零。
z85 使用 ZeroMQ 字母表，每 4 位元組對應 5 個字元，不自動補齊。
mime-subject 可解讀 UTF-8 / US-ASCII 郵件主旨的 B 或 Q 編碼，輸出 UTF-8 B 編碼。
quoted-printable 適用於 MIME 郵件本文，保留原始位元組，長行以等號和 CRLF 折行。
hexdump 採用 hexdump -Cv 格式，包含位移、ASCII 預覽與末行總長。
binary 每組八位，octal 每組三位。json-bytes 使用 [0,255]，hex-array 使用 {0x00,0xFF}，hex-escape 使用連續的 \\x00\\xFF。
codepoints 用空白分隔 Unicode 碼位（U+0041 U+1F9E9），unicode-escape 使用連續的 UTF-16 跳脫碼（\\u0041）。
Base32 和 Base32hex 接受大小寫，須保留等號填補。url 代表單一 URL 元件，form 代表單一表單欄位（+ 表示空格），json-string 包含外層雙引號，xml-text 處理 XML 1.0 文字實體和數字參照，raw 代表原始位元組。
預設讀取標準輸入，最多 1 MiB。輸出不另加換行。";

pub(crate) fn manifest() -> Result<crate::apps::Manifest> {
    crate::apps::parse(&json!({
        "format":1,"revision":13,"id":ID,"category":"development",
        "name":{"en":"Data Converter","zh-TW":"編解碼工具","ja":"データ変換","ko":"데이터 변환"},
        "fields":[],"actions":[],
        "view":{"type":"web","html":include_str!("../apps/codec/index.html"),"script":concat!(include_str!("../apps/codec/base32.js"), "\n", include_str!("../apps/codec/base58.js"), "\n", include_str!("../apps/codec/base85.js"), "\n", include_str!("../apps/codec/codec.js"))}
    }).to_string())
}

fn alphabet(format: &str) -> &'static [u8; 32] {
    match format {
        "base32" => b"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567",
        "base32hex" => b"0123456789ABCDEFGHIJKLMNOPQRSTUV",
        _ => unreachable!(),
    }
}

fn encode32(bytes: &[u8], format: &str) -> Vec<u8> {
    let symbols = alphabet(format);
    let size = bytes.len().div_ceil(5) * 8;
    let mut out = Vec::with_capacity(size);
    let mut bits = 0;
    let mut buffer = 0u16;
    for &byte in bytes {
        buffer = (buffer << 8) | u16::from(byte);
        bits += 8;
        while bits >= 5 {
            bits -= 5;
            out.push(symbols[((buffer >> bits) & 31) as usize]);
        }
    }
    if bits > 0 {
        out.push(symbols[((buffer << (5 - bits)) & 31) as usize]);
    }
    out.resize(size, b'=');
    out
}

// 每八個符號為一組。最後不足一個位元組的部分只允許零位元。
fn decode32(data: &[u8], format: &str) -> Result<Vec<u8>> {
    let digits = data.iter().position(|&b| b == b'=').unwrap_or(data.len());
    let length = digits * 5 / 8;
    ensure!(
        data.len() == length.div_ceil(5) * 8
            && digits == (length * 8).div_ceil(5)
            && data[digits..].iter().all(|&b| b == b'='),
        "Base32 長度或填補錯誤"
    );
    let mut table = [u8::MAX; 256];
    for (index, &symbol) in alphabet(format).iter().enumerate() {
        table[symbol as usize] = index as u8;
        table[symbol.to_ascii_lowercase() as usize] = index as u8;
    }
    let mut out = Vec::with_capacity(length);
    let mut bits = 0;
    let mut buffer = 0u16;
    for &byte in &data[..digits] {
        let digit = table[byte as usize];
        ensure!(digit < 32, "Base32 字元錯誤");
        buffer = (buffer << 5) | u16::from(digit);
        bits += 5;
        if bits >= 8 {
            bits -= 8;
            out.push((buffer >> bits) as u8);
        }
    }
    ensure!(buffer & ((1 << bits) - 1) == 0, "Base32 尾端位元錯誤");
    Ok(out)
}

fn decode_pair(bytes: &[u8]) -> Result<u8> {
    ensure!(bytes.len() >= 2, "十六進位數字不完整");
    let digit = |v: u8| (v as char).to_digit(16).context("無效的十六進位數字");
    Ok((digit(bytes[0])? * 16 + digit(bytes[1])?) as u8)
}
// XML 1.0 字元資料。僅做單層轉換，不解析標籤或自訂實體。
fn xml_char(ch: char) -> bool {
    matches!(ch, '\t' | '\n' | '\r' | ' '..='\u{d7ff}' | '\u{e000}'..='\u{fffd}' | '\u{10000}'..='\u{10ffff}')
}

fn xml_text(bytes: &[u8], encode: bool) -> Result<Vec<u8>> {
    let input = std::str::from_utf8(bytes).context("XML 文字需要有效的 UTF-8")?;
    ensure!(input.chars().all(xml_char), "含有 XML 1.0 不允許的字元");
    let mut out = String::with_capacity(input.len());
    if encode {
        for ch in input.chars() {
            out.push_str(match ch {
                '&' => "&amp;",
                '<' => "&lt;",
                '>' => "&gt;",
                '"' => "&quot;",
                '\'' => "&apos;",
                '\t' => "&#9;",
                '\n' => "&#10;",
                '\r' => "&#13;",
                _ => {
                    out.push(ch);
                    continue;
                }
            });
        }
    } else {
        ensure!(!input.contains('<') && !input.contains("]]>"), "請輸入已跳脫的 XML 文字");
        let mut parts = input.split('&');
        out.push_str(parts.next().unwrap_or_default());
        for part in parts {
            let (entity, tail) = part.split_once(';').context("XML 實體缺少分號")?;
            let ch = match entity {
                "amp" => '&',
                "lt" => '<',
                "gt" => '>',
                "quot" => '"',
                "apos" => '\'',
                _ => {
                    let (digits, radix) = if let Some(hex) = entity.strip_prefix("#x") {
                        (hex, 16)
                    } else {
                        (entity.strip_prefix('#').context("不支援的 XML 實體")?, 10)
                    };
                    ensure!(!digits.starts_with('+'), "無效的 XML 字元參照");
                    u32::from_str_radix(digits, radix).ok()
                        .and_then(char::from_u32).filter(|&c| xml_char(c))
                        .context("無效的 XML 字元參照")?
                }
            };
            out.push(ch);
            out.push_str(tail);
        }
    }
    Ok(out.into_bytes())
}

fn decode_unicode(input: &[u8], format: &str) -> Result<Vec<u8>> {
    let text = std::str::from_utf8(input)?;
    let gap = [' ', '\t', '\r', '\n'];
    if format == "codepoints" {
        let mut out = String::with_capacity(text.len() / 2);
        for token in text.split(gap).filter(|s| !s.is_empty()) {
            let digits = token
                .strip_prefix("U+")
                .or_else(|| token.strip_prefix("u+"))
                .context("請以空白分隔 U+XXXX 碼位")?;
            ensure!(
                (4..=6).contains(&digits.len()) && digits.bytes().all(|b| b.is_ascii_hexdigit()),
                "碼位需要四到六個十六進位數字"
            );
            out.push(
                char::from_u32(u32::from_str_radix(digits, 16)?)
                    .context("無效的 Unicode 純量值")?,
            );
        }
        return Ok(out.into_bytes());
    }
    let raw = text.trim_matches(gap).as_bytes();
    let mut units = Vec::with_capacity(raw.len() / 6);
    for chunk in raw.chunks(6) {
        ensure!(
            chunk.len() == 6
                && chunk.starts_with(br"\u")
                && chunk[2..].iter().all(u8::is_ascii_hexdigit),
            r"請輸入連續的 \uXXXX 跳脫碼"
        );
        units.push(u16::from_be_bytes([
            decode_pair(&chunk[2..4])?,
            decode_pair(&chunk[4..])?,
        ]));
    }
    Ok(String::from_utf16(&units)
        .context("UTF-16 代理對不完整")?
        .into_bytes())
}

fn encode_unicode(input: &[u8], format: &str) -> Result<Vec<u8>> {
    use std::fmt::Write;
    let text = std::str::from_utf8(input).context("Unicode 轉換需要有效的 UTF-8")?;
    let mut out = String::with_capacity(text.len() * 3);
    if format == "codepoints" {
        for ch in text.chars() {
            if !out.is_empty() {
                out.push(' ');
            }
            write!(out, "U+{:04X}", ch as u32)?;
        }
    } else {
        for unit in text.encode_utf16() {
            write!(out, r"\u{unit:04X}")?;
        }
    }
    Ok(out.into_bytes())
}

fn decode_bytes(input: &[u8], format: &str) -> Result<Vec<u8>> {
    let gap = [' ', '\t', '\r', '\n'];
    let text = std::str::from_utf8(input)?.trim_matches(gap);
    if format == "hex-escape" {
        return text
            .as_bytes()
            .chunks(4)
            .map(|unit| {
                ensure!(
                    unit.len() == 4 && unit.starts_with(br"\x"),
                    "請輸入連續的反斜線 x 及兩位十六進位數字"
                );
                decode_pair(&unit[2..])
            })
            .collect();
    }
    if matches!(format, "binary" | "octal") {
        let (width, radix) = if format == "binary" { (8, 2) } else { (3, 8) };
        let mut bytes = Vec::with_capacity(text.len() / width);
        for group in text.split(gap).filter(|s| !s.is_empty()) {
            ensure!(
                group.len() % width == 0 && group.is_ascii(),
                "位元組位數不完整"
            );
            for unit in group.as_bytes().chunks_exact(width) {
                ensure!(unit[0].is_ascii_digit(), "位元組須為無號數字");
                bytes.push(
                    u8::from_str_radix(std::str::from_utf8(unit)?, radix)
                        .context("無效的位元組數值")?,
                );
            }
        }
        return Ok(bytes);
    }
    let json = format == "json-bytes";
    let (left, right) = if json { ('[', ']') } else { ('{', '}') };
    let body = text
        .strip_prefix(left)
        .and_then(|v| v.strip_suffix(right))
        .context("請輸入完整位元組陣列")?
        .trim_matches(gap);
    if body.is_empty() {
        return Ok(Vec::new());
    }
    let body = if json {
        body
    } else {
        body.strip_suffix(',').unwrap_or(body)
    };
    body.split(',')
        .enumerate()
        .map(|(i, field)| {
            let value = field.trim_matches(gap);
            if json {
                ensure!(
                    value.len() <= 3
                        && !value.is_empty()
                        && (value == "0" || !value.starts_with('0'))
                        && value.bytes().all(|b| b.is_ascii_digit()),
                    "第 {} 項須為 0 到 255 的整數",
                    i + 1
                );
                value
                    .parse::<u8>()
                    .with_context(|| format!("第 {} 項超出位元組範圍", i + 1))
            } else {
                let digits = value
                    .strip_prefix("0x")
                    .or_else(|| value.strip_prefix("0X"))
                    .filter(|v| v.len() == 2)
                    .with_context(|| format!("第 {} 項須為 0xNN", i + 1))?;
                decode_pair(digits.as_bytes())
            }
        })
        .collect()
}

fn encode_bytes(bytes: &[u8], format: &str) -> Result<Vec<u8>> {
    use std::fmt::Write;
    let (open, separator, close, width) = match format {
        "binary" => ("", " ", "", 9),
        "octal" => ("", " ", "", 4),
        "json-bytes" => ("[", ",", "]", 4),
        "hex-array" => ("{", ", ", "}", 6),
        _ => ("", "", "", 4),
    };
    let mut out = String::with_capacity(bytes.len() * width + 2);
    out.push_str(open);
    for (i, value) in bytes.iter().enumerate() {
        if i > 0 {
            out.push_str(separator);
        }
        match format {
            "binary" => write!(out, "{value:08b}")?,
            "octal" => write!(out, "{value:03o}")?,
            "json-bytes" => write!(out, "{value}")?,
            "hex-array" => write!(out, "0x{value:02X}")?,
            _ => write!(out, "\\x{value:02X}")?,
        }
    }
    out.push_str(close);
    Ok(out.into_bytes())
}

// 回傳每行正文與實際終止符。檔尾已有換行時不另計一個空行。
pub(crate) fn lines_with_endings(mut text: &str) -> impl Iterator<Item = (&str, &str)> {
    std::iter::from_fn(move || {
        if text.is_empty() {
            return None;
        }
        let index = text.find(['\r', '\n']).unwrap_or(text.len());
        let (line, tail) = text.split_at(index);
        let width = if tail.starts_with("\r\n") { 2 } else { usize::from(!tail.is_empty()) };
        let (ending, rest) = tail.split_at(width);
        text = rest;
        Some((line, ending))
    })
}

fn normalize_lines(input: &[u8], format: &str) -> Result<Vec<u8>> {
    let text = std::str::from_utf8(input).context("換行轉換需要有效的 UTF-8")?;
    let separator = match format {
        "utf8-lf" => "\n",
        "utf8-crlf" => "\r\n",
        "utf8-cr" => "\r",
        _ => bail!("不支援的換行格式"),
    };
    let mut out = String::with_capacity(text.len());
    for (line, ending) in lines_with_endings(text) {
        out.push_str(line);
        if !ending.is_empty() {
            out.push_str(separator);
        }
    }
    Ok(out.into_bytes())
}

fn decode_utf16(bytes: &[u8], format: &str) -> Result<Vec<u8>> {
    ensure!(bytes.len() % 2 == 0, "UTF-16 位元組數必須為偶數");
    let little = format.starts_with("utf16le");
    let units = bytes.chunks_exact(2).map(|pair| {
        let word = [pair[0], pair[1]];
        if little { u16::from_le_bytes(word) } else { u16::from_be_bytes(word) }
    });
    let mut text = String::with_capacity(bytes.len());
    for ch in char::decode_utf16(units) {
        text.push(ch.context("UTF-16 代理對不完整")?);
    }
    Ok(text.into_bytes())
}

fn encode_utf16(bytes: &[u8], format: &str) -> Result<Vec<u8>> {
    let text = std::str::from_utf8(bytes).context("轉成 UTF-16 需要有效的 UTF-8")?;
    let little = format.starts_with("utf16le");
    let mut out = Vec::with_capacity(bytes.len() * 2);
    for unit in text.encode_utf16() {
        let pair = if little { unit.to_le_bytes() } else { unit.to_be_bytes() };
        if format.ends_with("-hex") {
            const DIGITS: &[u8] = b"0123456789ABCDEF";
            for byte in pair {
                out.extend([DIGITS[(byte >> 4) as usize], DIGITS[(byte & 15) as usize]]);
            }
        } else {
            out.extend(pair);
        }
    }
    Ok(out)
}

pub(crate) fn convert(input: &[u8], from: &str, to: &str) -> Result<Vec<u8>> {
    ensure!(input.len() <= LIMIT, "輸入超過 1 MiB");
    let bytes = match from {
        "raw" => input.to_vec(),
        "utf16le" | "utf16be" => decode_utf16(input, from)?,
        "ascii85" | "base85" | "z85" => base85::decode(input, from)?,
        "base58" => base58::decode(input)?,
        "hexdump" => hexdump::decode(input)?,
        "mime-subject" => subject::decode(input)?,
        "quoted-printable" => quoted_printable::decode(input)?,
        "utf8-lf" | "utf8-crlf" | "utf8-cr" => normalize_lines(input, from)?,
        "xml-text" => xml_text(input, false)?,
        "binary" | "octal" | "json-bytes" | "hex-array" | "hex-escape" => {
            decode_bytes(input, from)?
        }
        "codepoints" | "unicode-escape" => decode_unicode(input, from)?,
        "utf8" => std::str::from_utf8(input)?.as_bytes().to_vec(),
        "base64" | "base64url" | "base32" | "base32hex" | "hex" | "utf16le-hex" | "utf16be-hex" => {
            let compact: Vec<u8> = input
                .iter()
                .copied()
                .filter(|b| !matches!(b, b' ' | b'\t' | b'\n' | b'\r'))
                .collect();
            match from {
                "base32" | "base32hex" => decode32(&compact, from)?,
                "hex" | "utf16le-hex" | "utf16be-hex" => {
                    let bytes = compact.chunks(2).map(decode_pair).collect::<Result<Vec<_>>>()?;
                    if from == "hex" { bytes } else { decode_utf16(&bytes, from)? }
                }
                "base64" => STANDARD.decode(compact).context("Base64 格式錯誤")?,
                _ => URL_SAFE_NO_PAD
                    .decode(compact)
                    .context("請使用不含填補字元的 Base64URL")?,
            }
        }
        "json-string" => serde_json::from_slice::<String>(input)
            .map_err(|_| anyhow::anyhow!("請輸入單一有效的 JSON 字串"))?
            .into_bytes(),
        "url" | "form" => {
            std::str::from_utf8(input)?;
            let mut output = Vec::with_capacity(input.len());
            let mut i = 0;
            while i < input.len() {
                if input[i] == b'%' {
                    output.push(
                        decode_pair(&input[i + 1..])
                            .with_context(|| format!("位元組 {} 的百分比編碼錯誤", i + 1))?,
                    );
                    i += 3;
                } else {
                    output.push(if from == "form" && input[i] == b'+' {
                        b' '
                    } else {
                        input[i]
                    });
                    i += 1;
                }
            }
            output
        }
        _ => bail!("{HELP}"),
    };
    match to {
        "raw" => Ok(bytes),
        "utf16le" | "utf16be" | "utf16le-hex" | "utf16be-hex" => encode_utf16(&bytes, to),
        "ascii85" | "base85" | "z85" => base85::encode(&bytes, to),
        "base58" => base58::encode(&bytes),
        "hexdump" => Ok(hexdump::encode(&bytes)),
        "mime-subject" => subject::encode(&bytes),
        "quoted-printable" => Ok(quoted_printable::encode(&bytes)),
        "utf8-lf" | "utf8-crlf" | "utf8-cr" => normalize_lines(&bytes, to),
        "xml-text" => xml_text(&bytes, true),
        "binary" | "octal" | "json-bytes" | "hex-array" | "hex-escape" => encode_bytes(&bytes, to),
        "codepoints" | "unicode-escape" => encode_unicode(&bytes, to),
        "utf8" => {
            std::str::from_utf8(&bytes).context("資料不是有效的 UTF-8，請改用十六進位")?;
            Ok(bytes)
        }
        "base32" | "base32hex" => Ok(encode32(&bytes, to)),
        "base64" => Ok(STANDARD.encode(bytes).into_bytes()),
        "base64url" => Ok(URL_SAFE_NO_PAD.encode(bytes).into_bytes()),
        "json-string" => Ok(serde_json::to_vec(
            std::str::from_utf8(&bytes).context("JSON 字串需要有效的 UTF-8")?,
        )?),
        "hex" | "url" | "form" => {
            const DIGITS: &[u8] = b"0123456789ABCDEF";
            let mut out = Vec::with_capacity(bytes.len() * if to == "hex" { 2 } else { 3 });
            let safe = if to == "form" { b"-._*" } else { b"-._~" };
            for b in bytes {
                if to != "hex" {
                    if to == "form" && b == b' ' {
                        out.push(b'+');
                        continue;
                    }
                    if b.is_ascii_alphanumeric() || safe.contains(&b) {
                        out.push(b);
                        continue;
                    }
                    out.push(b'%');
                }
                out.push(DIGITS[(b >> 4) as usize]);
                out.push(DIGITS[(b & 15) as usize]);
            }
            Ok(out)
        }
        _ => bail!("{HELP}"),
    }
}
pub(crate) fn text(input: &str, from: &str, to: &str) -> Result<String> {
    ensure!(
        FORMATS.contains(&from) && FORMATS.contains(&to),
        "不支援此編解碼格式"
    );
    Ok(String::from_utf8(convert(input.as_bytes(), from, to)?)?)
}
pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[opt] if opt=="--help"||opt=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    let [from, to, tail @ ..] = args else {
        bail!("{HELP}")
    };
    ensure!(
        tail.len() <= 1
            && [from, to]
                .iter()
                .all(|v| matches!(v.as_str(), "raw" | "utf16le" | "utf16be") || FORMATS.contains(&v.as_str())),
        "{HELP}"
    );
    let reader: Box<dyn Read> = match tail.first().map(String::as_str) {
        None | Some("-") => Box::new(std::io::stdin().lock()),
        Some(path) => Box::new(std::fs::File::open(path)?),
    };
    let mut input = Vec::new();
    reader.take(LIMIT as u64 + 1).read_to_end(&mut input)?;
    std::io::stdout()
        .lock()
        .write_all(&convert(&input, from, to)?)?;
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn codec_install_respects_uninstall_on_restart() -> Result<()> {
        let home = tempfile::tempdir()?;
        let root = std::path::Path::new(".");
        let mut store = crate::store::Store::open(home.path())?;
        store.seed(root)?;
        let app = &store.desktop.apps[ID];
        assert!(app.installed && !crate::workbench_apps::trusted(app));
        store.update(|desktop| desktop.install(ID, false))?;
        store.update(|desktop| {
            let prior = &mut desktop.apps.get_mut(ID).unwrap().manifest;
            prior.revision = 7;
            prior.view = None;
            Ok(())
        })?;
        drop(store);
        let mut reopened = crate::store::Store::open(home.path())?;
        reopened.seed(root)?;
        assert!(!reopened.desktop.apps[ID].installed);
        assert!(reopened.desktop.apps[ID].manifest == manifest()?);
        Ok(())
    }
    #[test]
    fn base32_vectors_and_padding() -> Result<()> {
        for (plain, standard, extended) in [
            ("", "", ""),
            ("f", "MY======", "CO======"),
            ("fo", "MZXQ====", "CPNG===="),
            ("foo", "MZXW6===", "CPNMU==="),
            ("foob", "MZXW6YQ=", "CPNMUOG="),
            ("fooba", "MZXW6YTB", "CPNMUOJ1"),
            ("foobar", "MZXW6YTBOI======", "CPNMUOJ1E8======"),
        ] {
            for (format, encoded) in [("base32", standard), ("base32hex", extended)] {
                assert_eq!(text(plain, "utf8", format)?, encoded);
                assert_eq!(text(&encoded.to_ascii_lowercase(), format, "utf8")?, plain);
            }
        }
        assert_eq!(text("m y= = ==\n==", "base32", "utf8")?, "f");
        for invalid in [
            "MZ======",
            "MY=",
            "MY=======",
            "MY====A=",
            "========",
            "M0======",
            "MY======MY======",
            "MY======\u{b}",
        ] {
            assert!(text(invalid, "base32", "hex").is_err());
        }
        assert!(text("W0======", "base32hex", "hex").is_err());
        Ok(())
    }

    #[test]
    fn unicode_roundtrip() -> Result<()> {
        let raw = "A中🧩e\u{301}\0\u{10ffff}";
        let points = "U+0041 U+4E2D U+1F9E9 U+0065 U+0301 U+0000 U+10FFFF";
        let escaped = r"\u0041\u4E2D\uD83E\uDDE9\u0065\u0301\u0000\uDBFF\uDFFF";
        assert_eq!(text(raw, "utf8", "codepoints")?, points);
        assert_eq!(text(points, "codepoints", "unicode-escape")?, escaped);
        assert_eq!(text(escaped, "unicode-escape", "utf8")?, raw);
        assert_eq!(text(" u+4e2d\nU+1f9e9 ", "codepoints", "utf8")?, "中🧩");
        for format in ["codepoints", "unicode-escape"] {
            assert_eq!(text("", format, "utf8")?, "");
            assert!(text("FF", "hex", format).is_err());
        }
        for invalid in ["U+123", "U+110000", "U+D800", "U++123", "U+0041U+0042"] {
            assert!(text(invalid, "codepoints", "utf8").is_err());
        }
        for invalid in [
            r"\uD800",
            r"\uDC00",
            r"\uD800\u0041",
            r"\u123",
            r"\u00GG",
            r"\u0041x",
        ] {
            assert!(text(invalid, "unicode-escape", "utf8").is_err());
        }
        Ok(())
    }

    #[test]
    fn codec_roundtrip() -> Result<()> {
        let raw: Vec<u8> = (0..=255).collect();
        for format in [
            "base64",
            "base64url",
            "base32",
            "base32hex",
            "hex",
            "hexdump",
            "quoted-printable",
            "z85",
            "url",
            "form",
        ] {
            let encoded = convert(&raw, "raw", format)?;
            assert_eq!(convert(&encoded, format, "raw")?, raw);
        }
        assert_eq!(text("中 +/", "utf8", "url")?, "%E4%B8%AD%20%2B%2F");
        assert_eq!(text("+%20", "url", "utf8")?, "+ ");
        assert_eq!(text("FB FF", "hex", "base64url")?, "-_8");
        assert_eq!(text("中 +~*&=", "utf8", "form")?, "%E4%B8%AD+%2B%7E*%26%3D");
        assert_eq!(text("+%2B%20", "form", "url")?, "%20%2B%20");
        assert_eq!(
            text(r#""\ud83e\udde9\n\"""#, "json-string", "utf8")?,
            "🧩\n\""
        );
        assert_eq!(text("\u{000b}\t", "utf8", "json-string")?, r#""\u000b\t""#);
        assert!(text("FF", "hex", "json-string").is_err());
        for (src, format) in [
            ("%", "form"),
            (r#""\ud800""#, "json-string"),
            ("null", "json-string"),
            ("[]", "json-string"),
            ("Zh==", "base64"),
            ("Zg==", "base64url"),
            ("F", "hex"),
            ("FF", "hex"),
            ("%F", "url"),
            ("%GG", "url"),
            ("x", "raw"),
        ] {
            assert!(text(src, format, "utf8").is_err());
        }
        assert!(convert(&vec![0; LIMIT + 1], "raw", "hex").is_err());
        Ok(())
    }
}
