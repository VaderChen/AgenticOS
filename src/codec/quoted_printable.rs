//! 郵件本文的 Quoted-Printable。將資料中的換行也跳脫，保留二進位檔案的行尾。
use anyhow::{Result, ensure};

pub(super) fn encode(input: &[u8]) -> Vec<u8> {
    const HEX: &[u8] = b"0123456789ABCDEF";
    let mut out = Vec::with_capacity(input.len());
    let mut width = 0;
    for &byte in input {
        let literal = matches!(byte, 33..=60 | 62..=126);
        let size = if literal { 1 } else { 3 };
        // 預留折行等號，避免將 =HH 拆到兩行。
        if width + size > 75 {
            out.extend_from_slice(b"=\r\n");
            width = 0;
        }
        if literal {
            out.push(byte);
        } else {
            out.extend_from_slice(&[b'=', HEX[(byte >> 4) as usize], HEX[(byte & 15) as usize]]);
        }
        width += size;
    }
    out
}

pub(super) fn decode(input: &[u8]) -> Result<Vec<u8>> {
    let mut out = Vec::with_capacity(input.len());
    for raw in input.split_inclusive(|&b| b == b'\n') {
        let end = if raw.ends_with(b"\r\n") {
            2
        } else {
            usize::from(raw.ends_with(b"\n"))
        };
        let (mut line, newline) = raw.split_at(raw.len() - end);
        while matches!(line.last(), Some(b' ' | b'\t')) {
            line = &line[..line.len() - 1];
        }
        let soft = end != 0 && line.ends_with(b"=");
        if soft {
            line = &line[..line.len() - 1];
        }
        while let Some((&b, rest)) = line.split_first() {
            if b == b'=' {
                out.push(super::decode_pair(rest)?);
                line = &rest[2..];
            } else {
                ensure!(matches!(b, b'\t' | 32..=126), "郵件本文含未跳脫的位元組");
                out.push(b);
                line = rest;
            }
        }
        if !soft {
            out.extend_from_slice(newline);
        }
    }
    Ok(out)
}
