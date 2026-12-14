//! 與圖片預覽共用解碼規則，先完成轉檔，最後以新檔名公開。
use super::{
    image_preview,
    transfer::{Event, fd_path, open_parent},
    transfer_progress::{Progress, cancel_pending},
};
use image::{
    DynamicImage, ImageDecoder, ImageFormat, codecs::jpeg::JpegEncoder, imageops::FilterType,
    metadata::Orientation,
};
use serde::Serialize;
use std::{
    ffi::OsStr,
    fs::{self, File, OpenOptions},
    io::{self, BufRead, BufReader, BufWriter, ErrorKind, Seek, SeekFrom, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};

fn input(path: &Path) -> io::Result<(BufReader<File>, ImageFormat)> {
    let resolved = fs::canonicalize(path)?;
    if !fs::symlink_metadata(&resolved)?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let source = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(resolved)?;
    let metadata = source.metadata()?;
    if !metadata.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    if metadata.len() > image_preview::MAX_INPUT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let mut reader = BufReader::new(source);
    let format = image_preview::format(reader.fill_buf()?).ok_or(ErrorKind::Unsupported)?;
    Ok((reader, format))
}

fn format_name(format: ImageFormat) -> String {
    format!("{format:?}").to_ascii_lowercase()
}

pub(super) fn info(path: &Path, out: &mut impl Write) -> io::Result<()> {
    let (reader, format) = input(path)?;
    let mut decoder = image_preview::decoder(reader, format)?;
    let (stored_width, stored_height) = decoder.dimensions();
    let orientation = image_preview::orientation(&mut decoder);
    let (width, height) = match orientation {
        Orientation::Rotate90
        | Orientation::Rotate270
        | Orientation::Rotate90FlipH
        | Orientation::Rotate270FlipH => (stored_height, stored_width),
        _ => (stored_width, stored_height),
    };
    serde_json::to_writer(
        &mut *out,
        &serde_json::json!({
            "format": format_name(format),
            "width": width, "height": height,
            "stored_width": stored_width, "stored_height": stored_height,
            "exif_orientation": orientation.to_exif(),
            "has_alpha": decoder.color_type().has_alpha(),
        }),
    )?;
    writeln!(out)
}

fn export_format(path: &Path) -> io::Result<ImageFormat> {
    let extension = path.extension().ok_or(ErrorKind::InvalidInput)?;
    for (keys, format) in [
        (&["png"][..], ImageFormat::Png),
        (&["jpg", "jpeg"], ImageFormat::Jpeg),
        (&["webp"], ImageFormat::WebP),
    ] {
        if keys.iter().any(|key| extension.eq_ignore_ascii_case(key)) {
            return Ok(format);
        }
    }
    Err(io::Error::new(
        ErrorKind::Unsupported,
        "請使用 PNG、JPEG 或 WebP 副檔名",
    ))
}

fn scale_alpha<T: Copy + Into<u32> + TryFrom<u32>>(
    data: &mut [T],
    channels: usize,
    max: u32,
    premultiply: bool,
) {
    for pixel in data.chunks_exact_mut(channels) {
        let (opacity, color) = pixel.split_last_mut().expect("像素有透明度通道");
        let opacity = (*opacity).into();
        if opacity == max {
            continue;
        }
        for value in color {
            let channel = (*value).into();
            let value_at_alpha = if premultiply {
                (channel * opacity + max / 2) / max
            } else if opacity == 0 {
                0
            } else {
                ((channel * max + opacity / 2) / opacity).min(max)
            };
            *value = T::try_from(value_at_alpha).ok().expect("色值在通道範圍內");
        }
    }
}

fn change_alpha(image: &mut DynamicImage, premultiply: bool) {
    match image {
        DynamicImage::ImageLumaA8(pixels) => scale_alpha(pixels.as_mut(), 2, 255, premultiply),
        DynamicImage::ImageRgba8(pixels) => scale_alpha(pixels.as_mut(), 4, 255, premultiply),
        DynamicImage::ImageLumaA16(pixels) => scale_alpha(pixels.as_mut(), 2, 65535, premultiply),
        DynamicImage::ImageRgba16(pixels) => scale_alpha(pixels.as_mut(), 4, 65535, premultiply),
        _ => {}
    }
}

fn resize(mut image: DynamicImage, fit: (u32, u32)) -> DynamicImage {
    if image.width() <= fit.0 && image.height() <= fit.1 {
        return image;
    }
    change_alpha(&mut image, true);
    let mut resized = image.resize(fit.0, fit.1, FilterType::Triangle);
    change_alpha(&mut resized, false);
    resized
}

struct ExportFile<'a> {
    file: BufWriter<&'a mut File>,
    cancellable: bool,
}

impl Write for ExportFile<'_> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        if self.cancellable && cancel_pending() {
            return Err(ErrorKind::ConnectionAborted.into());
        }
        self.file.write(bytes)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.file.flush()
    }
}

impl Seek for ExportFile<'_> {
    fn seek(&mut self, pos: SeekFrom) -> io::Result<u64> {
        self.file.seek(pos)
    }
}

fn encode(image: DynamicImage, format: ImageFormat, output: &mut ExportFile<'_>) -> io::Result<()> {
    match format {
        ImageFormat::Jpeg => {
            let image = image_preview::white_background(image).into_rgb8();
            JpegEncoder::new_with_quality(output, 90).encode(
                &image,
                image.width(),
                image.height(),
                image::ExtendedColorType::Rgb8,
            )
        }
        ImageFormat::WebP if image.color().has_alpha() => {
            DynamicImage::ImageRgba8(image.into_rgba8()).write_to(output, format)
        }
        ImageFormat::WebP => DynamicImage::ImageRgb8(image.into_rgb8()).write_to(output, format),
        _ => image.write_to(output, format),
    }
    .map_err(image_preview::decode_error)
}

#[derive(Serialize)]
struct Report {
    format: String,
    width: u32,
    height: u32,
}

#[derive(Default, serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Transform {
    crop: Option<[u32; 4]>,
    #[serde(default)]
    rotate: u16,
    flip: Option<Flip>,
    fit: Option<(u32, u32)>,
}

#[derive(serde::Deserialize)]
#[serde(rename_all = "lowercase")]
enum Flip {
    Horizontal,
    Vertical,
}

pub(super) fn transform(
    source: &Path,
    destination: &Path,
    raw: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    if raw.len() > 4096 {
        return Err(ErrorKind::InvalidInput.into());
    }
    let options: Transform =
        serde_json::from_slice(raw.as_encoded_bytes()).map_err(|_| ErrorKind::InvalidInput)?;
    if !matches!(options.rotate, 0 | 90 | 180 | 270) || matches!(options.fit, Some((0, _) | (_, 0)))
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    let report = convert(
        source,
        destination,
        options,
        &mut Progress::start(out, false, 3)?,
    )?;
    serde_json::to_writer(&mut *out, &report)?;
    writeln!(out)
}

fn convert(
    source: &Path,
    destination: &Path,
    options: Transform,
    progress: &mut Progress<'_>,
) -> io::Result<Report> {
    let format = export_format(destination)?;
    let (parent, name) = open_parent(destination)?;
    let parent_path = fd_path(&parent);
    let output_path = parent_path.join(name);
    match fs::symlink_metadata(&output_path) {
        Ok(_) => return Err(ErrorKind::AlreadyExists.into()),
        Err(error) if error.kind() == ErrorKind::NotFound => {}
        Err(error) => return Err(error),
    }
    progress.observe(Event::Checkpoint)?;
    let (reader, source_format) = input(source)?;
    let bytes = image_preview::read(reader)?;
    progress.observe(Event::Checkpoint)?;
    let mut image = image_preview::decode(bytes, source_format)?;
    progress.completed = 1;
    progress.observe(Event::Checkpoint)?;
    // 以套用 EXIF 後的顯示座標裁切，接著旋轉、鏡射，最後等比例縮小。
    if let Some([x, y, w, h]) = options.crop {
        if w == 0
            || h == 0
            || w > image.width()
            || h > image.height()
            || x > image.width() - w
            || y > image.height() - h
        {
            return Err(ErrorKind::InvalidInput.into());
        }
        image = image.crop_imm(x, y, w, h);
    }
    use Orientation::*;
    image.apply_orientation(match (options.rotate, options.flip) {
        (0, None) => NoTransforms,
        (90, None) => Rotate90,
        (180, None) => Rotate180,
        (270, None) => Rotate270,
        (0, Some(Flip::Horizontal)) | (180, Some(Flip::Vertical)) => FlipHorizontal,
        (0, Some(Flip::Vertical)) | (180, Some(Flip::Horizontal)) => FlipVertical,
        (90, Some(Flip::Horizontal)) | (270, Some(Flip::Vertical)) => Rotate90FlipH,
        (270, Some(Flip::Horizontal)) | (90, Some(Flip::Vertical)) => Rotate270FlipH,
        _ => return Err(ErrorKind::InvalidInput.into()),
    });
    if let Some(fit) = options.fit {
        image = resize(image, fit);
    }
    let report = Report {
        format: format_name(format),
        width: image.width(),
        height: image.height(),
    };
    progress.completed = 2;
    progress.observe(Event::Checkpoint)?;
    let mut staged = tempfile::Builder::new()
        .prefix(".agenticos-image-")
        .tempfile_in(&parent_path)?;
    let result = {
        let mut output = ExportFile {
            file: BufWriter::new(staged.as_file_mut()),
            cancellable: progress.enabled(),
        };
        encode(image, format, &mut output).and_then(|()| output.flush())
    };
    progress.observe(Event::Checkpoint)?;
    result?;
    staged.as_file().sync_all()?;
    progress.observe(Event::Checkpoint)?;
    staged
        .persist_noclobber(output_path)
        .map_err(|error| error.error)?;
    Ok(report)
}

pub(super) fn run(
    source: &Path,
    destination: &Path,
    fit: Option<&OsStr>,
    ui: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let fit = fit.map(image_preview::dimensions).transpose()?;
    let report = convert(
        source,
        destination,
        Transform {
            fit,
            ..Default::default()
        },
        &mut Progress::start(out, ui, 3)?,
    )?;
    if ui {
        return writeln!(out, "D\t{}\t{}", report.width, report.height);
    }
    serde_json::to_writer(&mut *out, &report)?;
    writeln!(out)
}
