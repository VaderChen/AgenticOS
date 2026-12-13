// 只讀內嵌封面，避免依標籤中的路徑讀取其他檔案。
use anyhow::{Context, Result, ensure};
use std::io::{Cursor, Read, Write};

fn number(data: &mut &[u8], sync: bool) -> Option<usize> {
    let n = data.split_off(..4)?;
    n.iter().try_fold(0usize, |v, &b| {
        if sync && b > 127 {
            None
        } else {
            Some((v << if sync { 7 } else { 8 }) + b as usize)
        }
    })
}
fn picture(mut data: &[u8]) -> Option<&[u8]> {
    if data.starts_with(b"fLaC") {
        data = &data[4..];
        loop {
            let header = data.split_off(..4)?;
            let size = u32::from_be_bytes([0, header[1], header[2], header[3]]) as usize;
            let mut block = data.split_off(..size)?;
            if header[0] & 127 == 6 {
                number(&mut block, false)?;
                for _ in 0..2 {
                    let n = number(&mut block, false)?;
                    block.split_off(..n)?;
                }
                block.split_off(..16)?;
                let n = number(&mut block, false)?;
                return block.get(..n);
            }
            if header[0] & 128 != 0 {
                return None;
            }
        }
    }
    if data.starts_with(b"ID3") && matches!(data.get(3), Some(3 | 4)) {
        let sync = data[3] == 4;
        data = data.get(6..)?;
        let size = number(&mut data, true)?;
        data = data.get(..size)?;
        while !data.is_empty() {
            let id = data.split_off(..4)?;
            let n = number(&mut data, sync)?;
            data.split_off(..2)?;
            let frame = data.split_off(..n)?;
            if id == b"APIC" {
                let width = if matches!(frame.first()?, 1 | 2) {
                    2
                } else {
                    1
                };
                let mime_end = frame[1..].iter().position(|&b| b == 0)? + 1;
                let desc = frame.get(mime_end + 2..)?;
                let end = desc
                    .chunks_exact(width)
                    .position(|s| s.iter().all(|&x| x == 0))?;
                return desc.get((end + 1) * width..);
            }
        }
    }
    None
}
pub fn run() -> Result<()> {
    let mut path = Vec::new();
    std::io::stdin().take(4096).read_to_end(&mut path)?;
    use std::os::unix::ffi::OsStrExt;
    let file = std::fs::File::open(std::ffi::OsStr::from_bytes(&path))?;
    ensure!(file.metadata()?.is_file());
    let mut data = Vec::new();
    file.take(8 * 1024 * 1024).read_to_end(&mut data)?;
    let mut reader = image::ImageReader::new(Cursor::new(picture(&data).context("無封面")?))
        .with_guessed_format()?;
    let mut limits = image::Limits::default();
    limits.max_image_width = Some(4096);
    limits.max_image_height = Some(4096);
    limits.max_alloc = Some(96 << 20);
    reader.limits(limits);
    let thumb = reader.decode()?.thumbnail(256, 256).to_rgb8();
    let mut out = vec![0u8; 256 * 256 * 4];
    for (x, y, rgb) in thumb.enumerate_pixels() {
        let i =
            (((y + (256 - thumb.height()) / 2) * 256 + x + (256 - thumb.width()) / 2) * 4) as usize;
        out[i..i + 4].copy_from_slice(&[rgb[2], rgb[1], rgb[0], 255]);
    }
    Ok(std::io::stdout().write_all(&out)?)
}
