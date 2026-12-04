use image::{DynamicImage, ImageDecoder, ImageError, ImageFormat, ImageReader, Limits};
use std::{
    ffi::OsStr,
    io::{self, Cursor, ErrorKind, Read, Write},
};

const MAX_PREVIEW: (u32, u32) = (1600, 1200);
const MAX_INPUT: u64 = 64 * 1024 * 1024;
const MAX_DIMENSION: u32 = 8192;
const MAX_PIXELS: u64 = 24_000_000;
const MAX_DECODE_BYTES: u64 = 160 * 1024 * 1024;

pub(super) fn viewport(size: &OsStr) -> io::Result<(u32, u32)> {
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
    Ok((fit.0.min(MAX_PREVIEW.0), fit.1.min(MAX_PREVIEW.1)))
}

pub(super) fn format(signature: &[u8]) -> Option<ImageFormat> {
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

fn decode_error(err: ImageError) -> io::Error {
    let kind = match err {
        ImageError::Limits(_) => ErrorKind::FileTooLarge,
        ImageError::IoError(err) if err.kind() != ErrorKind::UnexpectedEof => return err,
        _ => ErrorKind::InvalidData,
    };
    kind.into()
}

pub(super) fn write(
    input: impl Read,
    format: ImageFormat,
    fit: Option<(u32, u32)>,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut bytes = Vec::new();
    input.take(MAX_INPUT + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 > MAX_INPUT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let mut reader = ImageReader::with_format(Cursor::new(bytes.as_slice()), format);
    let mut limits = Limits::default();
    limits.max_image_width = Some(MAX_DIMENSION);
    limits.max_image_height = Some(MAX_DIMENSION);
    limits.max_alloc = Some(MAX_DECODE_BYTES);
    reader.limits(limits);
    let mut decoder = reader.into_decoder().map_err(decode_error)?;
    let (source_w, source_h) = decoder.dimensions();
    if source_w == 0 || source_h == 0 {
        return Err(ErrorKind::InvalidData.into());
    }
    if u64::from(source_w) * u64::from(source_h) > MAX_PIXELS
        || decoder.total_bytes() > MAX_DECODE_BYTES
    {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let orientation = decoder
        .orientation()
        .unwrap_or(image::metadata::Orientation::NoTransforms);
    let mut image = DynamicImage::from_decoder(decoder).map_err(decode_error)?;
    drop(bytes);
    image.apply_orientation(orientation);
    let (width, height) = (image.width(), image.height());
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
        image = DynamicImage::ImageRgba8(rgba);
    }
    let (max_w, max_h) = fit.unwrap_or(MAX_PREVIEW);
    if width > max_w || height > max_h {
        image = image.resize(max_w, max_h, image::imageops::FilterType::Triangle);
    }
    let rgb = image.into_rgb8();
    let (w, h) = rgb.dimensions();
    writeln!(out, "I\t{w}\t{h}\t{width}\t{height}")?;
    let mut row = Vec::with_capacity(w as usize * 4);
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
