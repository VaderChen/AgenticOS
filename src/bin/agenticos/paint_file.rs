//! 小畫家的圖片選取及原子儲存。只接收桌面已選定的本機路徑。
use anyhow::{Result, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use image::{DynamicImage, ImageFormat, ImageReader, Limits};
use std::{
    ffi::OsString,
    fs::OpenOptions,
    io::{self, Cursor, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};
use tempfile::NamedTempFile;

const MAX_SOURCE: usize = 16 * 1024 * 1024;
const MAX_TRANSFER: usize = 4 * 1024 * 1024 - 2048;
const MAX_WIDTH: u32 = 1024;
const MAX_HEIGHT: u32 = 768;

fn decode(input: &[u8]) -> Result<DynamicImage> {
    let mut reader = ImageReader::new(Cursor::new(input)).with_guessed_format()?;
    let mut limits = Limits::default();
    limits.max_image_width = Some(8192);
    limits.max_image_height = Some(8192);
    limits.max_alloc = Some(32 * 1024 * 1024);
    reader.limits(limits);
    Ok(reader.decode()?)
}

fn image_reply(path: &Path, out: &mut impl Write) -> Result<()> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    ensure!(file.metadata()?.is_file(), "請選擇一般圖片檔案");
    let mut bytes = Vec::new();
    file.take((MAX_SOURCE + 1) as u64).read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= MAX_SOURCE, "圖片檔案超過大小上限");
    let decoded = decode(&bytes)?;
    let bitmap = if decoded.width() > MAX_WIDTH || decoded.height() > MAX_HEIGHT {
        decoded.thumbnail(MAX_WIDTH, MAX_HEIGHT)
    } else {
        decoded
    };
    let bitmap = bitmap.to_rgba8();
    let mut flat = image::RgbImage::new(bitmap.width(), bitmap.height());
    for (pixel, out) in bitmap.pixels().zip(flat.pixels_mut()) {
        let opacity = u16::from(pixel[3]);
        for channel in 0..3 {
            out[channel] =
                ((u16::from(pixel[channel]) * opacity + 255 * (255 - opacity) + 127) / 255) as u8;
        }
    }
    let mut encoded = Cursor::new(Vec::new());
    flat.write_to(&mut encoded, ImageFormat::Png)?;
    let payload = STANDARD.encode(encoded.into_inner());
    ensure!(payload.len() <= MAX_TRANSFER, "畫布超過大小上限");
    writeln!(out, "D\t{}\n{payload}", display_name(path))?;
    Ok(())
}

fn display_name(path: &Path) -> String {
    path.file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .chars()
        .map(|ch| if ch.is_control() { ' ' } else { ch })
        .collect()
}

fn read_canvas(length: usize) -> Result<DynamicImage> {
    ensure!(length > 0 && length <= MAX_TRANSFER, "輸出長度無效");
    let mut payload = vec![0; length];
    io::stdin().lock().read_exact(&mut payload)?;
    let bytes = STANDARD.decode(payload)?;
    ensure!(
        image::guess_format(&bytes)? == ImageFormat::Png,
        "輸出必須是 PNG"
    );
    let bitmap = decode(&bytes)?;
    ensure!(
        bitmap.width() <= MAX_WIDTH && bitmap.height() <= MAX_HEIGHT,
        "畫布尺寸無效"
    );
    Ok(bitmap)
}

fn stage_png(parent: &Path, length: usize) -> Result<NamedTempFile> {
    let bitmap = read_canvas(length)?;
    let mut file = NamedTempFile::new_in(parent)?;
    bitmap.write_to(file.as_file_mut(), ImageFormat::Png)?;
    file.as_file().sync_all()?;
    Ok(file)
}

fn saved(parent: &Path, path: &Path, out: &mut impl Write) -> Result<()> {
    let synced = std::fs::File::open(parent)
        .and_then(|dir| dir.sync_all())
        .is_ok();
    writeln!(
        out,
        "{}\t{}",
        if synced { "S" } else { "U" },
        display_name(path)
    )?;
    Ok(())
}

fn save(path: &Path, length: usize, out: &mut impl Write) -> Result<()> {
    ensure!(
        path.extension()
            .is_some_and(|ext| ext.eq_ignore_ascii_case("png")),
        "請使用 PNG 副檔名"
    );
    let parent = path
        .parent()
        .ok_or_else(|| anyhow::anyhow!("缺少輸出目錄"))?;
    stage_png(parent, length)?
        .persist_noclobber(path)
        .map_err(|error| error.error)?;
    saved(parent, path, out)
}

fn paste(directory: &Path, length: usize, out: &mut impl Write) -> Result<()> {
    let mut file = stage_png(directory, length)?;
    for index in 1..=1000 {
        let path = directory.join(if index == 1 {
            "Clipboard.png".into()
        } else {
            format!("Clipboard {index}.png")
        });
        match file.persist_noclobber(&path) {
            Ok(_) => return saved(directory, &path, out),
            Err(error) if error.error.kind() == io::ErrorKind::AlreadyExists => file = error.file,
            Err(error) => return Err(error.error.into()),
        }
    }
    Err(io::Error::new(
        io::ErrorKind::AlreadyExists,
        "已用完剪貼簿圖片的自動命名範圍",
    )
    .into())
}

pub(super) fn run(args: &[OsString]) -> Result<()> {
    let [operation, path, extra @ ..] = args else {
        anyhow::bail!("圖片檔案操作參數不符")
    };
    ensure!(unsafe { libc::geteuid() } != 0, "圖片操作須使用一般帳號");
    let path = Path::new(path);
    ensure!(path.is_absolute(), "圖片路徑須為絕對路徑");
    let mut out = io::stdout().lock();
    let result = match (operation.to_str(), extra) {
        (Some("open"), []) => image_reply(path, &mut out),
        (Some("save"), [length]) => save(path, length.to_string_lossy().parse()?, &mut out),
        (Some("paste"), [length]) => paste(path, length.to_string_lossy().parse()?, &mut out),
        _ => anyhow::bail!("圖片檔案操作參數不符"),
    };
    if let Err(error) = result {
        let code = match error.downcast_ref::<io::Error>().map(io::Error::kind) {
            Some(io::ErrorKind::AlreadyExists) => "exists",
            Some(io::ErrorKind::PermissionDenied) => "permission",
            _ => "invalid_image",
        };
        writeln!(out, "E\t{code}")?;
    }
    Ok(())
}
