// 只解碼目前與下一格。索引首項是表格長度，末項指向檔尾。
use anyhow::{Result, ensure};
use std::io::Write;

pub(super) fn render() -> Result<()> {
    let second: usize = std::env::args().nth(2).unwrap_or_default().parse()?;
    ensure!(second < 86400);
    let data: &[u8] = include_bytes!("../../../assets/day-cycle.mjpg");
    let offset = |i: usize| u32::from_le_bytes(data[i * 4..i * 4 + 4].try_into().unwrap()) as usize;
    let count = offset(0) / 4 - 1;
    ensure!(count > 0 && offset(0) <= data.len() && offset(count) == data.len());
    let first = second * count / 86400;
    let mut out = std::io::stdout().lock();
    out.write_all(&(count as u32).to_le_bytes())?;
    for i in [first, (first + 1) % count] {
        let image = image::load_from_memory_with_format(
            &data[offset(i)..offset(i + 1)],
            image::ImageFormat::Jpeg,
        )?
        .into_rgb8();
        ensure!(image.dimensions() == (1280, 720));
        out.write_all(image.as_raw())?;
    }
    Ok(())
}
