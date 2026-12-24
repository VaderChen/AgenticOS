//! hexdump -Cv 的完整輸出。檢查位移、預覽與末行總長，避免貼上截斷的資料。
use anyhow::{Context, Result, ensure};
use std::io::Write;

fn row(out: &mut Vec<u8>, offset: usize, chunk: &[u8]) {
    const HEX: &[u8] = b"0123456789abcdef";
    let start = out.len();
    write!(out, "{offset:08x}  ").unwrap();
    for (index, &byte) in chunk.iter().enumerate() {
        if index == 8 {
            out.push(b' ');
        }
        out.extend_from_slice(&[HEX[(byte >> 4) as usize], HEX[(byte & 15) as usize], b' ']);
    }
    out.resize(start + 60, b' ');
    out.push(b'|');
    out.extend(
        chunk
            .iter()
            .map(|&b| if (32..=126).contains(&b) { b } else { b'.' }),
    );
    out.push(b'|');
}

pub(super) fn encode(bytes: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(bytes.len().div_ceil(16) * 79 + 9);
    for (i, chunk) in bytes.chunks(16).enumerate() {
        row(&mut out, i * 16, chunk);
        out.push(b'\n');
    }
    if !bytes.is_empty() {
        writeln!(out, "{:08x}", bytes.len()).unwrap();
    }
    out
}

pub(super) fn decode(input: &[u8]) -> Result<Vec<u8>> {
    if input.is_empty() {
        return Ok(Vec::new());
    }
    let mut lines = std::str::from_utf8(input)?.lines();
    let end = lines.next_back().context("缺少總長")?;
    let mut out = Vec::new();
    let mut check = Vec::with_capacity(78);
    for (i, line) in lines.enumerate() {
        let offset = out.len();
        ensure!(
            offset % 16 == 0 && (63..=78).contains(&line.len()),
            "第 {} 列不完整，請使用 hexdump -Cv",
            i + 1
        );
        for j in 0..line.len() - 62 {
            let pos = 10 + 3 * j + usize::from(j >= 8);
            out.push(super::decode_pair(&line.as_bytes()[pos..])?);
        }
        check.clear();
        row(&mut check, offset, &out[offset..]);
        ensure!(
            check == line.as_bytes(),
            "第 {} 列的位移、格式或 ASCII 預覽不符",
            i + 1
        );
    }
    ensure!(end == format!("{:08x}", out.len()), "缺少末行或總長不符");
    Ok(out)
}
