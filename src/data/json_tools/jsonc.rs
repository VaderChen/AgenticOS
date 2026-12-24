//! 將註解與尾端逗號改成空白，保留換行、原始值及重複鍵，交由嚴格 JSON 解析器驗證。
use anyhow::{Result, ensure};

pub(super) fn strip(text: &str) -> Result<String> {
    let mut data = text
        .strip_prefix('\u{feff}')
        .unwrap_or(text)
        .as_bytes()
        .to_vec();
    let mut i = 0;
    let mut quoted = false;
    let mut comma = None;
    let mut previous = None;
    while i < data.len() {
        let c = data[i];
        if quoted {
            if c == b'\\' {
                i += 2;
                continue;
            }
            if c == b'"' {
                quoted = false;
            }
            i += 1;
            continue;
        }
        if c == b'/' && matches!(data.get(i + 1), Some(b'/' | b'*')) {
            let start = i;
            let block = data[i + 1] == b'*';
            i += 2;
            if block {
                while i + 1 < data.len() && &data[i..i + 2] != b"*/" {
                    i += 1;
                }
                ensure!(i + 1 < data.len(), "JSONC 區塊註解未結束");
                i += 2;
            } else {
                while i < data.len() && !matches!(data[i], b'\r' | b'\n') {
                    i += 1;
                }
            }
            for byte in &mut data[start..i] {
                if !matches!(*byte, b'\r' | b'\n') {
                    *byte = b' ';
                }
            }
            continue;
        }
        if !matches!(c, b' ' | b'\t' | b'\r' | b'\n') {
            if let Some(at) = comma.take()
                && matches!(c, b']' | b'}')
            {
                data[at] = b' ';
            }
            // 不把 [,] 或 [1,,] 當作合法的空陣列或單元素陣列。
            if c == b',' && !matches!(previous, None | Some(b'[' | b'{' | b',' | b':')) {
                comma = Some(i);
            }
            quoted = c == b'"';
            previous = Some(c);
        }
        i += 1;
    }
    Ok(String::from_utf8(data)?)
}
