use image::{
    DynamicImage, ImageDecoder, ImageError, ImageFormat, ImageReader, Limits, RgbImage,
    metadata::Orientation,
};
use rustix::fs::{AtFlags, FileType, Mode, OFlags, Stat, fstat, openat, statat};
use std::{
    ffi::OsStr,
    fs::File,
    io::{self, BufRead, BufReader, Cursor, ErrorKind, Read, Seek, Write},
    os::fd::AsFd,
};

pub(super) const MAX_PREVIEW: (u32, u32) = (1600, 1200);
pub(super) const MAX_INPUT: u64 = 64 * 1024 * 1024;
pub(super) const GRID_THUMB_EDGE: u32 = 48;
pub(super) const CLI_THUMB_EDGE: u32 = 512;
const MAX_DIMENSION: u32 = 8192;
const MAX_PIXELS: u64 = 24_000_000;
const MAX_DECODE_BYTES: u64 = 160 * 1024 * 1024;

pub(super) fn viewport(size: &OsStr) -> io::Result<(u32, u32)> {
    let (width, height) = dimensions(size)?;
    Ok((width.min(MAX_PREVIEW.0), height.min(MAX_PREVIEW.1)))
}

pub(crate) fn dimensions(size: &OsStr) -> io::Result<(u32, u32)> {
    let invalid = || io::Error::from(ErrorKind::InvalidInput);
    let (w, h) = size
        .to_str()
        .and_then(|s| s.split_once('x'))
        .ok_or_else(invalid)?;
    let fit = (
        w.parse::<u32>().map_err(|_| invalid())?,
        h.parse::<u32>().map_err(|_| invalid())?,
    );
    if fit.0 == 0 || fit.1 == 0 {
        return Err(invalid());
    }
    Ok(fit)
}

pub(crate) fn format(signature: &[u8]) -> Option<ImageFormat> {
    let format = image::guess_format(signature).ok()?;
    if format == ImageFormat::Bmp {
        // 兩個 ASCII 字元「BM」也可能是文字檔的開頭。
        let header = u32::from_le_bytes(signature.get(14..18)?.try_into().ok()?);
        if !matches!(header, 12 | 16 | 40 | 52 | 56 | 64 | 108 | 124) {
            return None;
        }
    }
    matches!(
        format,
        ImageFormat::Png
            | ImageFormat::Jpeg
            | ImageFormat::Gif
            | ImageFormat::Bmp
            | ImageFormat::WebP
    )
    .then_some(format)
}

pub(super) fn decode_error(err: ImageError) -> io::Error {
    let kind = match err {
        ImageError::Limits(_) => ErrorKind::FileTooLarge,
        ImageError::IoError(err) if err.kind() != ErrorKind::UnexpectedEof => return err,
        _ => ErrorKind::InvalidData,
    };
    kind.into()
}

pub(crate) fn read(input: impl Read) -> io::Result<Vec<u8>> {
    let mut bytes = Vec::new();
    input.take(MAX_INPUT + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 > MAX_INPUT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(bytes)
}

pub(super) fn decoder(
    input: impl BufRead + Seek + 'static,
    format: ImageFormat,
) -> io::Result<impl ImageDecoder> {
    let mut reader = ImageReader::with_format(input, format);
    let mut limits = Limits::default();
    limits.max_image_width = Some(MAX_DIMENSION);
    limits.max_image_height = Some(MAX_DIMENSION);
    limits.max_alloc = Some(MAX_DECODE_BYTES);
    reader.limits(limits);
    let decoder = reader.into_decoder().map_err(decode_error)?;
    let (source_w, source_h) = decoder.dimensions();
    if source_w == 0 || source_h == 0 {
        return Err(ErrorKind::InvalidData.into());
    }
    if u64::from(source_w) * u64::from(source_h) > MAX_PIXELS
        || decoder.total_bytes() > MAX_DECODE_BYTES
    {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(decoder)
}

pub(super) fn orientation(decoder: &mut impl ImageDecoder) -> Orientation {
    decoder.orientation().unwrap_or(Orientation::NoTransforms)
}

pub(crate) fn decode(bytes: Vec<u8>, format: ImageFormat) -> io::Result<DynamicImage> {
    let mut decoder = decoder(Cursor::new(bytes), format)?;
    let orientation = orientation(&mut decoder);
    let mut image = DynamicImage::from_decoder(decoder).map_err(decode_error)?;
    image.apply_orientation(orientation);
    Ok(image)
}

pub(crate) fn white_background(image: DynamicImage) -> DynamicImage {
    if image.color().has_alpha() {
        // 先合成到預覽的白色底板，再取樣，保留透明邊緣的色彩。
        let mut rgba = image.into_rgba8();
        for pixel in rgba.pixels_mut() {
            let alpha = u32::from(pixel[3]);
            for channel in &mut pixel.0[..3] {
                *channel = ((u32::from(*channel) * alpha + 255 * (255 - alpha) + 127) / 255) as u8;
            }
            pixel[3] = 255;
        }
        DynamicImage::ImageRgba8(rgba)
    } else {
        image
    }
}

pub(super) fn write(
    input: impl Read,
    format: ImageFormat,
    fit: Option<(u32, u32)>,
    out: &mut impl Write,
) -> io::Result<()> {
    let image = decode(read(input)?, format)?;
    let (width, height) = (image.width(), image.height());
    let rgb = fit_rgb(image, fit.unwrap_or(MAX_PREVIEW));
    let (w, h) = rgb.dimensions();
    writeln!(out, "I\t{w}\t{h}\t{width}\t{height}")?;
    write_pixels(&rgb, out)
}

fn fit_rgb(image: DynamicImage, (width, height): (u32, u32)) -> RgbImage {
    let image = white_background(image);
    if image.width() > width || image.height() > height {
        image.resize(width, height, image::imageops::FilterType::Triangle).into_rgb8()
    } else {
        image.into_rgb8()
    }
}

fn same_file_version(a: &Stat, b: &Stat) -> bool {
    a.st_dev == b.st_dev
        && a.st_ino == b.st_ino
        && a.st_size == b.st_size
        && a.st_mtime == b.st_mtime
        && a.st_mtime_nsec == b.st_mtime_nsec
        && a.st_ctime == b.st_ctime
        && a.st_ctime_nsec == b.st_ctime_nsec
}

pub(super) fn thumbnail(directory: impl AsFd, name: &OsStr, edge: u32) -> io::Result<RgbImage> {
    let before = statat(&directory, name, AtFlags::SYMLINK_NOFOLLOW)?;
    if FileType::from_raw_mode(before.st_mode) != FileType::RegularFile {
        return Err(ErrorKind::Unsupported.into());
    }
    if before.st_size as u64 > MAX_INPUT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let fd = openat(
        &directory, name,
        OFlags::RDONLY | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::NOCTTY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    if !same_file_version(&before, &fstat(&fd)?) {
        return Err(ErrorKind::WouldBlock.into());
    }
    let mut file = BufReader::new(File::from(fd));
    let format = format(file.fill_buf()?).ok_or(ErrorKind::Unsupported)?;
    let image = decode(read(&mut file)?, format)?;
    let result = fit_rgb(image, (edge, edge));
    if !same_file_version(&before, &statat(directory, name, AtFlags::SYMLINK_NOFOLLOW)?) {
        return Err(ErrorKind::WouldBlock.into());
    }
    Ok(result)
}

pub(crate) fn write_pixels(rgb: &RgbImage, out: &mut impl Write) -> io::Result<()> {
    let mut row = Vec::with_capacity(rgb.width() as usize * 4);
    for pixels in rgb.rows() {
        row.clear();
        for p in pixels {
            // Linux 桌面使用小端序的 0x00RRGGBB 圖層像素。
            row.extend_from_slice(&[p[2], p[1], p[0], 0]);
        }
        out.write_all(&row)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use image::{Rgb, RgbImage, Rgba, RgbaImage};

    #[test]
    fn common_raster_images_use_a_bounded_aspect_fit_and_binary_rows() {
        let img = DynamicImage::ImageRgb8(RgbImage::from_pixel(80, 40, Rgb([30, 100, 190])));
        for kind in [
            ImageFormat::Png,
            ImageFormat::Jpeg,
            ImageFormat::Gif,
            ImageFormat::Bmp,
            ImageFormat::WebP,
        ] {
            let mut source = Cursor::new(Vec::new());
            img.write_to(&mut source, kind).unwrap();
            assert_eq!(format(source.get_ref()), Some(kind));
            source.set_position(0);
            let mut bytes = Vec::new();
            write(source, kind, Some((40, 40)), &mut bytes).unwrap();
            let header = b"I\t40\t20\t80\t40\n";
            assert!(bytes.starts_with(header), "{kind:?}");
            assert_eq!(bytes.len(), header.len() + 40 * 20 * 4);
            assert!((bytes[header.len()] as i32 - 190).abs() <= 2, "{kind:?}");
        }
    }

    #[test]
    fn transparent_pixels_use_white_and_small_images_stay_their_size() {
        let img = DynamicImage::ImageRgba8(RgbaImage::from_pixel(2, 1, Rgba([0, 0, 255, 128])));
        let mut source = Cursor::new(Vec::new());
        img.write_to(&mut source, ImageFormat::Png).unwrap();
        source.set_position(0);
        let mut bytes = Vec::new();
        write(source, ImageFormat::Png, None, &mut bytes).unwrap();
        assert_eq!(&bytes, b"I\t2\t1\t2\t1\n\xff\x7f\x7f\0\xff\x7f\x7f\0");
    }

    #[test]
    fn excessive_dimensions_and_corrupt_input_never_emit_an_image_header() {
        let img = DynamicImage::ImageRgb8(RgbImage::new(MAX_DIMENSION + 1, 1));
        let mut source = Cursor::new(Vec::new());
        img.write_to(&mut source, ImageFormat::Png).unwrap();
        source.set_position(0);
        let mut bytes = Vec::new();
        assert_eq!(
            write(source, ImageFormat::Png, None, &mut bytes)
                .unwrap_err()
                .kind(),
            ErrorKind::FileTooLarge
        );
        assert_eq!(
            write(
                &b"\x89PNG\r\n\x1a\n"[..],
                ImageFormat::Png,
                None,
                &mut bytes
            )
            .unwrap_err()
            .kind(),
            ErrorKind::InvalidData
        );
        assert!(bytes.is_empty());
    }

    #[test]
    fn text_starting_with_bm_is_not_treated_as_a_bitmap() {
        assert_eq!(format(b"BMC firmware report and observations\n"), None);
    }
}
