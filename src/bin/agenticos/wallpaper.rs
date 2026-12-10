use super::{files::image_preview, layout_storage, open};
use anyhow::{Context, Result, bail, ensure};
use image::{ImageFormat, Rgb, RgbImage, codecs::jpeg::JpegEncoder, imageops};
use rustix::fs::{FlockOperation, Mode, OFlags, flock};
use std::{
    ffi::{OsStr, OsString},
    fs::{self, OpenOptions},
    io::{self, BufWriter, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};

const BACKGROUND: u32 = 0x26384b;
const LIMIT: usize = 8 * 1024 * 1024;
const USAGE: &str = "用法 agenticos --wallpaper status [--json] | color '#RRGGBB' | image 路徑 [fill|fit] | layout fill|fit | default | show | open";

#[derive(Clone, Copy, PartialEq, Eq)]
enum ModeKind {
    Default,
    Color,
    Fill,
    Fit,
}

impl ModeKind {
    fn name(self) -> &'static str {
        match self {
            Self::Default => "default",
            Self::Color => "color",
            Self::Fill => "fill",
            Self::Fit => "fit",
        }
    }

    fn image(self) -> bool {
        matches!(self, Self::Fill | Self::Fit)
    }
}

struct Profile {
    mode: ModeKind,
    color: u32,
    picture: Vec<u8>,
}

impl Default for Profile {
    fn default() -> Self {
        Self {
            mode: ModeKind::Default,
            color: BACKGROUND,
            picture: Vec::new(),
        }
    }
}

fn color(value: &str) -> Result<u32> {
    let value = value.strip_prefix('#').unwrap_or(value);
    ensure!(
        value.len() == 6 && value.bytes().all(|byte| byte.is_ascii_hexdigit()),
        "請輸入六位數 RGB 色碼"
    );
    Ok(u32::from_str_radix(value, 16)?)
}

fn layout(value: &OsStr) -> Result<ModeKind> {
    if value == "fit" {
        Ok(ModeKind::Fit)
    } else if value == "fill" {
        Ok(ModeKind::Fill)
    } else {
        bail!("桌布配置請使用 fill 或 fit");
    }
}

impl Profile {
    fn load(path: &Path) -> Result<Self> {
        let Some(body) = layout_storage::load(path, LIMIT)? else {
            return Ok(Self::default());
        };
        let end = body
            .iter()
            .take(32)
            .position(|&byte| byte == b'\n')
            .context("桌布設定標頭無效")?;
        let (metadata, picture) = body.split_at(end + 1);
        let mut fields = std::str::from_utf8(&metadata[..end])?.split('\t');
        ensure!(fields.next() == Some("v1"), "不支援的桌布設定版本");
        let mode = match fields.next() {
            Some("default") => ModeKind::Default,
            Some("color") => ModeKind::Color,
            Some("fill") => ModeKind::Fill,
            Some("fit") => ModeKind::Fit,
            _ => bail!("桌布配置無效"),
        };
        let color = color(fields.next().context("缺少桌布色碼")?)?;
        ensure!(
            fields.next().is_none() && mode.image() != picture.is_empty(),
            "桌布設定無效"
        );
        Ok(Self {
            mode,
            color,
            picture: picture.to_vec(),
        })
    }

    fn save(&self, path: &Path) -> Result<()> {
        let mut body = format!("v1\t{}\t{:06x}\n", self.mode.name(), self.color).into_bytes();
        body.extend_from_slice(&self.picture);
        ensure!(body.len() <= LIMIT, "桌布設定超出大小限制");
        layout_storage::save(path, &body)
    }

    fn from_args(path: &Path, args: &[OsString]) -> Result<Self> {
        match args {
            [action] if action == "default" => Ok(Self::default()),
            [action, value] if action == "color" => Ok(Self {
                mode: ModeKind::Color,
                color: color(value.to_str().context(USAGE)?)?,
                picture: Vec::new(),
            }),
            [action, value] if action == "layout" => {
                let mut profile = Self::load(path)?;
                ensure!(profile.mode.image(), "請先選擇桌布圖片");
                profile.mode = layout(value)?;
                Ok(profile)
            }
            [action, source, rest @ ..] if action == "image" && rest.len() <= 1 => {
                let mode = rest
                    .first()
                    .map(|value| layout(value))
                    .transpose()?
                    .unwrap_or(ModeKind::Fill);
                let file = OpenOptions::new()
                    .read(true)
                    .custom_flags(libc::O_NONBLOCK)
                    .open(source)?;
                ensure!(file.metadata()?.is_file(), "桌布來源必須是一般圖片檔");
                let bytes = image_preview::read(file)?;
                let format = image_preview::format(&bytes).context("不支援的桌布圖片格式")?;
                let image = image_preview::white_background(image_preview::decode(bytes, format)?);
                let image = if image.width().max(image.height()) > 1920 {
                    image.resize(1920, 1920, imageops::FilterType::Triangle)
                } else {
                    image
                };
                let mut picture = Vec::new();
                JpegEncoder::new_with_quality(&mut picture, 88).encode_image(&image.into_rgb8())?;
                Ok(Self {
                    mode,
                    color: BACKGROUND,
                    picture,
                })
            }
            _ => bail!(USAGE),
        }
    }

    fn render(&mut self, width: u32, height: u32) -> Result<Option<RgbImage>> {
        if !self.mode.image() {
            return Ok(None);
        }
        let image = image_preview::decode(std::mem::take(&mut self.picture), ImageFormat::Jpeg)?;
        let filter = imageops::FilterType::Triangle;
        if self.mode == ModeKind::Fill {
            return Ok(Some(
                image.resize_to_fill(width, height, filter).into_rgb8(),
            ));
        }
        let image = image.resize(width, height, filter).into_rgb8();
        let mut background = RgbImage::from_pixel(
            width,
            height,
            Rgb([
                (self.color >> 16) as u8,
                (self.color >> 8) as u8,
                self.color as u8,
            ]),
        );
        imageops::replace(
            &mut background,
            &image,
            i64::from((width - image.width()) / 2),
            i64::from((height - image.height()) / 2),
        );
        Ok(Some(background))
    }
}

fn mutate<T>(
    path: &Path,
    args: &[OsString],
    finish: impl FnOnce(&mut Profile) -> Result<T>,
) -> Result<T> {
    let directory = path.parent().context("找不到桌布設定目錄")?;
    fs::create_dir_all(directory)?;
    let lock = rustix::fs::open(
        directory.join(".wallpaper.lock"),
        OFlags::CREATE | OFlags::RDWR | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::CLOEXEC,
        Mode::RUSR | Mode::WUSR,
    )?;
    let meta = rustix::fs::fstat(&lock)?;
    ensure!(
        rustix::fs::FileType::from_raw_mode(meta.st_mode) == rustix::fs::FileType::RegularFile
            && meta.st_uid == rustix::process::geteuid().as_raw()
            && meta.st_mode & 0o077 == 0,
        "桌布鎖定檔的權限不符"
    );
    flock(&lock, FlockOperation::LockExclusive)?;
    let mut profile = Profile::from_args(path, args)?;
    let result = finish(&mut profile)?;
    profile.save(path)?;
    Ok(result)
}

fn notify(action: &[u8]) -> Result<()> {
    let mut channel =
        open::desktop_channel(b'h', action).map_err(|(_, detail)| anyhow::Error::msg(detail))?;
    let mut reply = [0];
    channel
        .read_exact(&mut reply)
        .context("桌面未確認桌布操作")?;
    ensure!(reply[0] == 0, "桌面目前無法執行這項操作");
    Ok(())
}

pub(super) fn command(args: Vec<OsString>) -> Result<()> {
    let path = layout_storage::location("wallpaper")?;
    match args.as_slice() {
        [] => println!("{USAGE}"),
        [action] if action == "--help" => println!("{USAGE}"),
        [action] if action == "show" || action == "open" => notify(action.as_encoded_bytes())?,
        [action, flags @ ..] if action == "status" && (flags.is_empty() || flags == ["--json"]) => {
            let profile = Profile::load(&path)?;
            let mode = profile.mode.name();
            let color = format!("#{:06x}", profile.color);
            if flags.is_empty() {
                println!("{mode}\t{color}");
            } else {
                println!("{}", serde_json::json!({"mode": mode, "color": color}));
            }
        }
        _ => {
            mutate(&path, &args, |_| Ok(()))?;
            let _ = notify(b"reload");
        }
    }
    Ok(())
}

pub(super) fn worker(args: Vec<OsString>) -> Result<()> {
    let [size, operation @ ..] = args.as_slice() else {
        bail!("缺少桌布畫布尺寸");
    };
    let (width, height) = image_preview::dimensions(size)?;
    ensure!(width <= 1920 && height <= 1200, "桌布畫布超出系統上限");
    let path = layout_storage::location("wallpaper")?;
    let describe = |profile: &mut Profile| {
        let pixels = if operation.is_empty() {
            profile.render(width, height)?
        } else {
            // 寫入前先檢查生成結果，並保留待寫入的圖片。
            let mut render = Profile {
                mode: profile.mode,
                color: profile.color,
                picture: profile.picture.clone(),
            };
            render.render(width, height)?
        };
        Ok((profile.mode, profile.color, pixels))
    };
    let (mode, color, pixels) = if operation.is_empty() {
        describe(&mut Profile::load(&path)?)?
    } else {
        mutate(&path, operation, describe)?
    };
    let mut out = BufWriter::new(io::stdout().lock());
    let dimensions = if mode.image() {
        (width, height)
    } else {
        (0, 0)
    };
    writeln!(
        out,
        "W\t{}\t{color:06x}\t{}\t{}",
        mode.name(),
        dimensions.0,
        dimensions.1
    )?;
    if let Some(pixels) = pixels {
        image_preview::write_pixels(&pixels, &mut out)?;
    }
    out.flush()?;
    Ok(())
}
