//! 只取清單指定的圖示。預覽不安裝 APK、不執行程式碼，也不展開整份 XAPK。
use super::{manifest_info, package};
use anyhow::{Context, Result, ensure};
use std::io::{Cursor, Write};
use std::path::Path;

const EDGE: u32 = 96;
const MAX_IMAGE: u64 = 4 << 20;
fn word(data: &[u8], pos: usize) -> Option<usize> {
    Some(u16::from_le_bytes(data.get(pos..pos + 2)?.try_into().ok()?) as usize)
}
fn dword(data: &[u8], pos: usize) -> Option<usize> {
    Some(u32::from_le_bytes(data.get(pos..pos + 4)?.try_into().ok()?) as usize)
}
fn chunk(data: &[u8], pos: usize) -> Option<(usize, usize, &[u8])> {
    let tail = data.get(pos..)?;
    let header = word(tail, 2)?;
    let body = tail.get(..dword(tail, 4)?)?;
    (header >= 8 && header <= body.len()).then_some((word(tail, 0)?, header, body))
}

// 只查一個資源 ID，支援 Android 的一般、16 位元和稀疏索引。
fn value(t: &[u8], header: usize, index: usize) -> Option<usize> {
    let count = dword(t, 12)?;
    let start = dword(t, 16)?;
    let flags = *t.get(9)?;
    if count > 65536 || start < header || start > t.len() {
        return None;
    }
    let offsets = t.get(header..start)?;
    let offset = if flags & 1 != 0 {
        let entries = offsets.get(..count * 4)?;
        let mut lo = 0;
        let mut hi = count;
        while lo < hi {
            let mid = (lo + hi) / 2;
            if word(entries, mid * 4)? < index {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if word(entries, lo * 4)? != index {
            return None;
        }
        word(entries, lo * 4 + 2)? * 4
    } else if index >= count {
        return None;
    } else if flags & 2 != 0 {
        let n = word(offsets, index * 2)?;
        if n == 65535 {
            return None;
        }
        n * 4
    } else {
        dword(offsets, index * 4)?
    };
    let entry = t.get(start.checked_add(offset)?..)?;
    let flags = word(entry, 2)?;
    if flags & 1 != 0 {
        return None;
    }
    if flags & 8 != 0 {
        return (flags >> 8 == 3).then(|| dword(entry, 4)).flatten();
    }
    let size = word(entry, 0)?;
    if size < 8 || entry.get(size + 3) != Some(&3) {
        return None;
    }
    dword(entry, size + 4)
}
fn bitmap_path(table: &[u8], id: usize) -> Option<String> {
    let (2, mut pos, root) = chunk(table, 0)? else {
        return None;
    };
    let mut pool = &[][..];
    let mut best = None;
    let mut budget = 65536usize;
    while pos < root.len() {
        budget = budget.checked_sub(1)?;
        let (kind, mut at, pkg) = chunk(root, pos)?;
        pos += pkg.len();
        if kind == 1 {
            pool = pkg;
        }
        if kind != 0x200 || at < 284 || dword(pkg, 8)? != id >> 24 {
            continue;
        }
        let extra = if at >= 288 { dword(pkg, 284)? } else { 0 };
        while at < pkg.len() {
            budget = budget.checked_sub(1)?;
            let (kind, h, t) = chunk(pkg, at)?;
            at += t.len();
            if kind != 0x201 || h < 36 || t[8] as usize + extra != (id >> 16) & 255 {
                continue;
            }
            let Some(n) = value(t, h, id & 65535) else {
                continue;
            };
            let density = word(t, 34)?;
            if best.as_ref().is_some_and(|(d, _)| *d >= density) {
                continue;
            }
            let Some(path) = manifest_info::string(pool, n) else {
                continue;
            };
            if path.starts_with("res/")
                && [".png", ".webp", ".jpg", ".jpeg"]
                    .iter()
                    .any(|s| path.ends_with(s))
            {
                best = Some((density, path));
            }
        }
    }
    best.map(|(_, p)| p)
}
fn extract(path: &Path) -> Result<Vec<u8>> {
    let file = std::fs::File::open(path)?;
    let info = file.metadata()?;
    ensure!(info.is_file() && info.len() <= super::LIMIT, "套件大小無效");
    let mut zip = package::Archive::new(file)?;
    if zip.index_for_name("AndroidManifest.xml").is_none() {
        let doc: serde_json::Value =
            serde_json::from_slice(&package::read(&mut zip, "manifest.json", 1 << 20)?)?;
        let name = doc["icon"].as_str().unwrap_or("icon.png");
        ensure!(
            name.len() <= 256 && !name.contains(['/', '\\']),
            "圖示檔名錯誤"
        );
        if zip.index_for_name(name).is_some() {
            return package::read(&mut zip, name, MAX_IMAGE);
        }
        // 有些 XAPK 的清單列了 icon.png，實際只附主 APK 及架構分包。
        // 直接在未壓縮的主分包內尋址，預覽不複製整份 APK。
        let splits = doc["split_apks"].as_array().context("缺少分包清單")?;
        ensure!(splits.len() <= 64, "分包數量超過上限");
        let mut bases = splits.iter().filter(|s| s["id"] == "base");
        let base = bases
            .next()
            .and_then(|s| s["file"].as_str())
            .context("找不到主分包")?;
        ensure!(
            bases.next().is_none() && base.ends_with(".apk") && !base.contains(['/', '\\']),
            "主分包名稱錯誤"
        );
        if zip.by_name(base)?.compression() == zip::CompressionMethod::Stored {
            return apk(zip::ZipArchive::new(zip.by_name_seek(base)?)?);
        }
        let data = package::read(&mut zip, base, 32 << 20)?;
        return apk(zip::ZipArchive::new(Cursor::new(data))?);
    }
    apk(zip)
}
fn apk<R: std::io::Read + std::io::Seek>(mut zip: zip::ZipArchive<R>) -> Result<Vec<u8>> {
    let manifest = package::read(&mut zip, "AndroidManifest.xml", 4 << 20)?;
    let meta = manifest_info::metadata(&manifest).context("無法讀取清單")?;
    let id = meta["application_icon"].as_u64().context("沒有應用圖示")?;
    let table = package::read(&mut zip, "resources.arsc", 64 << 20)?;
    let path = bitmap_path(&table, id as usize).context("由 Android 載入圖示")?;
    package::read(&mut zip, &path, MAX_IMAGE)
}
fn rgba(data: &[u8]) -> Result<Vec<u8>> {
    let mut reader = image::ImageReader::new(Cursor::new(data)).with_guessed_format()?;
    let mut limits = image::Limits::default();
    limits.max_image_width = Some(2048);
    limits.max_image_height = Some(2048);
    limits.max_alloc = Some(32 << 20);
    reader.limits(limits);
    let icon = reader
        .decode()?
        .resize(EDGE, EDGE, image::imageops::FilterType::Triangle)
        .to_rgba8();
    let mut square = image::RgbaImage::new(EDGE, EDGE);
    image::imageops::replace(
        &mut square,
        &icon,
        ((EDGE - icon.width()) / 2).into(),
        ((EDGE - icon.height()) / 2).into(),
    );
    Ok(square.into_raw())
}
pub(crate) fn preview(path: &Path) -> Result<()> {
    std::io::stdout()
        .lock()
        .write_all(&rgba(&extract(path)?)?)?;
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bounded_chunks() {
        assert!(chunk(&[0; 8], 0).is_none());
        assert!(chunk(&[2, 0, 8, 0, 255, 255, 255, 255], 0).is_none());
        assert!(bitmap_path(&[2, 0, 8, 0, 8, 0, 0, 0], 0x7f010000).is_none());
        assert!(rgba(b"invalid").is_err());
    }
    #[test]
    fn offsets() {
        for flags in [0, 1, 2] {
            let mut table = [0u8; 56];
            table[9] = flags;
            table[12] = 1;
            table[16] = 40;
            table[40] = 8;
            table[48] = 8;
            table[51] = 3;
            table[52] = 17;
            assert_eq!(value(&table, 36, 0), Some(17));
            assert_eq!(value(&table, 36, 1), None);
            assert_eq!(value(&table[..39], 36, 0), None);
        }
    }
}
