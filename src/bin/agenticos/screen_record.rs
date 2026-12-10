use anyhow::{Result, ensure};
use image::{ExtendedColorType, codecs::jpeg::JpegEncoder};
use std::io::{Read, Seek, SeekFrom, Write};

const END: u64 = 1 << 63;

fn integer_bytes(value: u64, bytes: &mut [u8; 8]) -> &[u8] {
    *bytes = value.to_be_bytes();
    &bytes[(value.leading_zeros() / 8).min(7) as usize..]
}

fn header(out: &mut impl Write, id: u32, size: usize) -> Result<()> {
    let mut bytes = [0; 8];
    out.write_all(integer_bytes(u64::from(id), &mut bytes))?;
    let size = size as u64;
    let width = (1..=8)
        .find(|width| size < (1 << (7 * width)) - 1)
        .ok_or_else(|| anyhow::anyhow!("畫格資料過大"))?;
    let value = (size | (1 << (7 * width))).to_be_bytes();
    out.write_all(&value[8 - width..])?;
    Ok(())
}

fn element(out: &mut impl Write, id: u32, data: &[u8]) -> Result<()> {
    header(out, id, data.len())?;
    out.write_all(data)?;
    Ok(())
}

fn number(out: &mut impl Write, id: u32, value: u64) -> Result<()> {
    element(out, id, integer_bytes(value, &mut [0; 8]))
}

fn begin(out: &mut (impl Write + Seek), width: u32, height: u32) -> Result<u64> {
    let mut ebml = Vec::new();
    number(&mut ebml, 0x42f7, 1)?; // EBMLReadVersion
    number(&mut ebml, 0x42f2, 4)?; // EBMLMaxIDLength
    number(&mut ebml, 0x42f3, 8)?; // EBMLMaxSizeLength
    element(&mut ebml, 0x4282, b"matroska")?;
    number(&mut ebml, 0x4287, 4)?; // DocTypeVersion
    number(&mut ebml, 0x4285, 2)?; // DocTypeReadVersion
    element(out, 0x1a45dfa3, &ebml)?;
    out.write_all(&[0x18, 0x53, 0x80, 0x67, 0xff])?; // Segment, unknown size

    let mut info = Vec::new();
    number(&mut info, 0x2ad7b1, 1_000_000)?; // TimestampScale, 1 ms
    element(&mut info, 0x4d80, b"AgenticOS")?;
    element(&mut info, 0x5741, b"AgenticOS")?;
    element(&mut info, 0x4489, &0f64.to_be_bytes())?; // Duration, patched on commit
    element(out, 0x1549a966, &info)?;
    let duration = out.stream_position()? - 8;

    let mut track = Vec::new();
    number(&mut track, 0xd7, 1)?; // TrackNumber
    number(&mut track, 0x73c5, 1)?; // TrackUID
    number(&mut track, 0x83, 1)?; // TrackType, video
    number(&mut track, 0x9c, 0)?; // FlagLacing
    element(&mut track, 0x86, b"V_MJPEG")?;
    let mut video = Vec::new();
    number(&mut video, 0xb0, width.into())?;
    number(&mut video, 0xba, height.into())?;
    element(&mut track, 0xe0, &video)?;
    let mut tracks = Vec::new();
    element(&mut tracks, 0xae, &track)?;
    element(out, 0x1654ae6b, &tracks)?;
    Ok(duration)
}

fn frame(out: &mut impl Write, at: u64, until: u64, jpeg: &[u8]) -> Result<()> {
    // 每幀用自己的 Cluster，時間戳記可跨任意長度的靜止畫面。
    let mut block = Vec::with_capacity(12);
    header(&mut block, 0xa1, jpeg.len() + 4)?;
    block.extend_from_slice(&[0x81, 0, 0, 0]); // Track 1, cluster-relative time 0
    let mut duration = Vec::with_capacity(10);
    number(&mut duration, 0x9b, until - at)?; // BlockDuration
    let group_size = block.len() + jpeg.len() + duration.len();
    let mut cluster = Vec::with_capacity(20);
    number(&mut cluster, 0xe7, at)?;
    header(&mut cluster, 0xa0, group_size)?;
    header(out, 0x1f43b675, cluster.len() + group_size)?;
    out.write_all(&cluster)?;
    out.write_all(&block)?;
    out.write_all(jpeg)?;
    out.write_all(&duration)?;
    Ok(())
}

pub fn encode(
    mut input: impl Read,
    mut out: impl Write + Seek,
    width: u32,
    height: u32,
) -> Result<()> {
    ensure!(
        (1..=1280).contains(&width)
            && (1..=1280).contains(&height)
            && u64::from(width) * u64::from(height) <= 1280 * 720,
        "錄影尺寸無效"
    );
    let position = begin(&mut out, width, height)?;
    let mut rgb = vec![0; width as usize * height as usize * 3];
    let mut jpeg = Vec::new();
    let mut previous = None;
    let duration = loop {
        let mut header = [0; 8];
        input.read_exact(&mut header)?;
        let header = u64::from_le_bytes(header);
        let at = header & !END;
        if let Some(old) = previous {
            ensure!(at > old, "錄影時間戳記不連續");
            frame(&mut out, old, at, &jpeg)?;
        } else {
            ensure!(header == 0, "錄影沒有起始畫格");
        }
        if header & END != 0 {
            ensure!(input.read(&mut [0])? == 0, "錄影結束後仍有資料");
            break at;
        }
        input.read_exact(&mut rgb)?;
        jpeg.clear();
        JpegEncoder::new_with_quality(&mut jpeg, 78).encode(
            &rgb,
            width,
            height,
            ExtendedColorType::Rgb8,
        )?;
        previous = Some(at);
    };
    out.seek(SeekFrom::Start(position))?;
    out.write_all(&(duration as f64).to_be_bytes())?;
    out.flush()?;
    Ok(())
}
