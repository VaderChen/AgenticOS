//! 小畫家的圖片選取及原子儲存。只接收桌面已選定的本機路徑。
use anyhow::{Result, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use image::{
    DynamicImage, ImageDecoder, ImageFormat, ImageReader, Limits, codecs::bmp::BmpDecoder,
};
use std::{
    ffi::OsString,
    fs::OpenOptions,
    io::{self, Cursor, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};
use tempfile::NamedTempFile;

const MAX_SOURCE: usize = 16 * 1024 * 1024;
pub(super) const MAX_BITMAP: usize = 32 * 1024 * 1024;
pub(super) const MAX_TRANSFER: usize = 4 * 1024 * 1024 - 2048;
const MAX_WIDTH: u32 = 1024;
const MAX_HEIGHT: u32 = 768;

fn image_limits() -> Limits {
    let mut limits = Limits::default();
    limits.max_image_width = Some(8192);
    limits.max_image_height = Some(8192);
    limits.max_alloc = Some(32 * 1024 * 1024);
    limits
}

fn decode(input: &[u8]) -> Result<DynamicImage> {
    let mut reader = ImageReader::new(Cursor::new(input)).with_guessed_format()?;
    reader.limits(image_limits());
    let mut decoder = reader.into_decoder()?;
    ensure!(
        decoder.total_bytes() <= MAX_BITMAP as u64,
        "圖片像素超過大小上限"
    );
    let orientation = decoder
        .orientation()
        .unwrap_or(image::metadata::Orientation::NoTransforms);
    let mut bitmap = DynamicImage::from_decoder(decoder)?;
    bitmap.apply_orientation(orientation);
    Ok(bitmap)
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
    canvas_reply(decode(&bytes)?, &display_name(path), out)
}

fn canvas_reply(decoded: DynamicImage, name: &str, out: &mut impl Write) -> Result<()> {
    let (w, h) = if decoded.width() < decoded.height() {
        (MAX_HEIGHT, MAX_WIDTH)
    } else {
        (MAX_WIDTH, MAX_HEIGHT)
    };
    let bitmap = if decoded.width() > w || decoded.height() > h {
        decoded.thumbnail(w, h)
    } else {
        decoded
    };
    let flat = flatten_image(bitmap);
    let mut encoded = Cursor::new(Vec::new());
    flat.write_to(&mut encoded, ImageFormat::Png)?;
    let payload = STANDARD.encode(encoded.into_inner());
    ensure!(payload.len() <= MAX_TRANSFER, "畫布超過大小上限");
    writeln!(out, "D\t{name}\n{payload}")?;
    Ok(())
}

fn flatten_image(bitmap: DynamicImage) -> image::RgbImage {
    let bitmap = bitmap.into_rgba8();
    let mut flat = image::RgbImage::new(bitmap.width(), bitmap.height());
    for (pixel, out) in bitmap.pixels().zip(flat.pixels_mut()) {
        let opacity = u16::from(pixel[3]);
        for channel in 0..3 {
            out[channel] =
                ((u16::from(pixel[channel]) * opacity + 255 * (255 - opacity) + 127) / 255) as u8;
        }
    }
    flat
}

fn display_name(path: &Path) -> String {
    path.file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .chars()
        .map(|ch| if ch.is_control() { ' ' } else { ch })
        .collect()
}

fn read_payload(length: usize, limit: usize) -> Result<Vec<u8>> {
    ensure!(length > 0 && length <= limit, "剪貼簿長度無效");
    let mut payload = vec![0; length];
    io::stdin().lock().read_exact(&mut payload)?;
    Ok(payload)
}

fn read_bitmap(length: usize) -> Result<DynamicImage> {
    let bytes = read_payload(length, MAX_BITMAP)?;
    let mut decoder = BmpDecoder::new_without_file_header(Cursor::new(bytes))?;
    decoder.set_limits(image_limits())?;
    Ok(DynamicImage::from_decoder(decoder)?)
}

fn read_clipboard_png(length: usize) -> Result<DynamicImage> {
    let payload = read_payload(length, MAX_TRANSFER)?;
    let bytes = STANDARD.decode(payload)?;
    ensure!(
        image::guess_format(&bytes)? == ImageFormat::Png,
        "輸出必須是 PNG"
    );
    decode(&bytes)
}

fn read_canvas(length: usize) -> Result<DynamicImage> {
    let bitmap = read_clipboard_png(length)?;
    ensure!(
        bitmap.width().max(bitmap.height()) <= MAX_WIDTH
            && bitmap.width().min(bitmap.height()) <= MAX_HEIGHT,
        "畫布尺寸無效"
    );
    Ok(bitmap)
}

fn stage_png(parent: &Path, bitmap: DynamicImage) -> Result<NamedTempFile> {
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
    stage_png(parent, read_canvas(length)?)?
        .persist_noclobber(path)
        .map_err(|error| error.error)?;
    saved(parent, path, out)
}

fn paste(directory: &Path, bitmap: DynamicImage, out: &mut impl Write) -> Result<()> {
    let mut file = stage_png(directory, bitmap)?;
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
    let [operation, value, extra @ ..] = args else {
        anyhow::bail!("圖片檔案操作參數不符")
    };
    ensure!(unsafe { libc::geteuid() } != 0, "圖片操作須使用一般帳號");
    let operation = operation.to_str();
    let path = Path::new(value);
    if !matches!(operation, Some("from-bitmap" | "to-bitmap")) {
        ensure!(path.is_absolute(), "圖片路徑須為絕對路徑");
    }
    let length = |value: &OsString| -> Result<usize> { Ok(value.to_string_lossy().parse()?) };
    let mut out = io::stdout().lock();
    let result = match (operation, extra) {
        (Some("open"), []) => image_reply(path, &mut out),
        (Some("save"), [size]) => save(path, length(size)?, &mut out),
        (Some("paste"), [size]) => {
            read_clipboard_png(length(size)?).and_then(|bitmap| paste(path, bitmap, &mut out))
        }
        (Some("paste-bitmap"), [size]) => {
            read_bitmap(length(size)?).and_then(|bitmap| paste(path, bitmap, &mut out))
        }
        (Some("from-bitmap"), []) => {
            read_bitmap(length(value)?).and_then(|bitmap| canvas_reply(bitmap, "", &mut out))
        }
        (Some("to-bitmap"), []) => {
            let bitmap = flatten_image(read_clipboard_png(length(value)?)?);
            let mut bmp = Cursor::new(Vec::new());
            bitmap.write_to(&mut bmp, ImageFormat::Bmp)?;
            const FILE_HEADER: usize = 14;
            const INFO_HEADER: usize = 40;
            // VirtualBox 傳輸 DIB。其 macOS 接收端也會用 BMP 的像素位移檢查 DIB 長度。
            let mut bmp = bmp.into_inner();
            if bmp.len() < FILE_HEADER * 2 + INFO_HEADER {
                bmp.resize(FILE_HEADER * 2 + INFO_HEADER, 0);
            }
            out.write_all(&bmp[FILE_HEADER..])?;
            return Ok(());
        }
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
