//! 每四個位元組按大端序轉成五位數。ASCII85 的 z 只代表完整零組。
use anyhow::{Result, ensure};

const DIGITS: &[u8; 85] =
    b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz!#$%&()*+-;<=>?@^_`{|}~";

const Z85: &[u8; 85] = b"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-:+=^!/*?&<>()[]{}@%$#";

pub(super) fn encode(bytes: &[u8], format: &str) -> Result<Vec<u8>> {
    let ascii = format == "ascii85";
    let digits = if format == "z85" {
        ensure!(bytes.len() % 4 == 0, "Z85 輸入長度須為 4 位元組的倍數");
        Z85
    } else {
        DIGITS
    };
    let mut out = Vec::with_capacity(bytes.len() + bytes.len().div_ceil(4));
    for chunk in bytes.chunks(4) {
        let mut word = [0; 4];
        word[..chunk.len()].copy_from_slice(chunk);
        let mut n = u32::from_be_bytes(word);
        if ascii && n == 0 && chunk.len() == 4 {
            out.push(b'z');
            continue;
        }
        let mut group = [0; 5];
        for digit in group.iter_mut().rev() {
            let d = (n % 85) as u8;
            *digit = if ascii { 33 + d } else { digits[d as usize] };
            n /= 85;
        }
        out.extend_from_slice(&group[..chunk.len() + 1]);
    }
    Ok(out)
}

pub(super) fn decode(input: &[u8], format: &str) -> Result<Vec<u8>> {
    let ascii = format == "ascii85";
    let digits = if format == "z85" {
        ensure!(input.len() % 5 == 0, "Z85 文字長度須為 5 的倍數");
        Z85
    } else {
        DIGITS
    };
    let mut table = [u8::MAX; 256];
    for (i, &ch) in digits.iter().enumerate() {
        table[if ascii { 33 + i } else { ch as usize }] = i as u8;
    }
    let mut data = input;
    if ascii {
        data = data.trim_ascii();
        if let Some(body) = data.strip_prefix(b"<~") {
            data = body
                .strip_suffix(b"~>")
                .ok_or_else(|| anyhow::anyhow!("缺少 ASCII85 結尾 ~>"))?;
        }
    }
    let mut out = Vec::with_capacity(data.len());
    let (mut n, mut count) = (0u64, 0);
    for &ch in data {
        if ascii && ch.is_ascii_whitespace() {
            continue;
        }
        if ascii && ch == b'z' {
            ensure!(count == 0, "ASCII85 的 z 必須獨立成組");
            ensure!(out.len() + 4 <= super::LIMIT, "解碼超過 1 MiB");
            out.extend_from_slice(&[0; 4]);
            continue;
        }
        let digit = table[ch as usize];
        ensure!(digit < 85, "無效的 85 進位字元");
        n = n * 85 + u64::from(digit);
        count += 1;
        if count == 5 {
            ensure!(out.len() + 4 <= super::LIMIT, "解碼超過 1 MiB");
            out.extend_from_slice(&u32::try_from(n)?.to_be_bytes());
            n = 0;
            count = 0;
        }
    }
    ensure!(count != 1, "85 進位尾組長度不足");
    if count > 1 {
        // 尾組補最大數字，只取實際承載的位元組。
        for _ in count..5 {
            n = n * 85 + 84;
        }
        ensure!(out.len() + count - 1 <= super::LIMIT, "解碼超過 1 MiB");
        out.extend_from_slice(&u32::try_from(n)?.to_be_bytes()[..count - 1]);
    }
    Ok(out)
}
