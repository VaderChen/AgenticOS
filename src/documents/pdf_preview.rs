//! 以系統的 Poppler 工具逐頁繪製本機 PDF。
use crate::{
    files::file_bytes::revision_key,
    files::file_checksum::{changed, read_unchanged},
    process,
};
use image::{RgbImage, imageops::FilterType};
use std::{
    fs::File,
    io::{self, ErrorKind, Read},
    os::unix::process::CommandExt,
    path::Path,
    process::Command,
    time::{Duration, Instant},
};

const MAX_FILE: u64 = 64 * 1024 * 1024;
const RENDER_ADDRESS_GROWTH: u64 = 384 * 1024 * 1024;
const TIMEOUT: Duration = Duration::from_secs(10);
const INPUT: &str = "/proc/self/fd/0";

#[derive(Debug, Clone, Copy)]
pub enum Failure {
    Engine,
    Password,
    Invalid,
    Timeout,
}

impl std::fmt::Display for Failure {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::Engine => "尚未安裝 Poppler PDF 工具",
            Self::Password => "PDF 需要密碼",
            Self::Invalid => "無法預覽此 PDF",
            Self::Timeout => "PDF 預覽逾時",
        })
    }
}

impl std::error::Error for Failure {}

impl From<Failure> for io::Error {
    fn from(error: Failure) -> Self {
        let kind = match error {
            Failure::Engine => ErrorKind::Unsupported,
            Failure::Password => ErrorKind::PermissionDenied,
            Failure::Invalid => ErrorKind::InvalidData,
            Failure::Timeout => ErrorKind::TimedOut,
        };
        Self::new(kind, error)
    }
}

pub struct Page {
    pub pixels: RgbImage,
    pub count: u32,
    pub revision: String,
}

pub fn matches(signature: &[u8]) -> bool {
    signature.starts_with(b"%PDF-")
}

fn command(
    name: &str,
    args: &[&str],
    input: &File,
    limit: u64,
    deadline: Instant,
) -> io::Result<Vec<u8>> {
    let mut command = Command::new(Path::new("/usr/bin").join(name));
    command.args(args).env("LC_ALL", "C");
    let memory = process::worker_address_space(RENDER_ADDRESS_GROWTH)?;
    process::stop_with_parent(&mut command);
    // SAFETY: 僅在子程序執行無配置記憶體的 Linux 系統呼叫。
    unsafe {
        command.pre_exec(move || {
            if libc::setrlimit(libc::RLIMIT_AS, &memory) == 0
                && libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0
            {
                return Ok(());
            }
            Err(io::Error::last_os_error())
        });
    }
    let (status, output, errors) =
        process::bounded_file_output(&mut command, input.try_clone()?, limit, deadline).map_err(
            |error| {
                if Instant::now() >= deadline {
                    Failure::Timeout.into()
                } else if let Some(error) = error.downcast_ref::<io::Error>() {
                    if error.kind() == ErrorKind::NotFound {
                        Failure::Engine.into()
                    } else {
                        io::Error::new(error.kind(), error.to_string())
                    }
                } else {
                    Failure::Invalid.into()
                }
            },
        )?;
    if status.success() {
        Ok(output)
    } else {
        let password = b"Incorrect password";
        Err(
            if errors.windows(password.len()).any(|part| part == password) {
                Failure::Password.into()
            } else {
                Failure::Invalid.into()
            },
        )
    }
}

fn raster(mut data: Vec<u8>, max: u32) -> io::Result<RgbImage> {
    let mut parts = data.splitn(4, |&b| b == b'\n');
    if parts.next() != Some(b"P6") {
        return Err(Failure::Invalid.into());
    }
    let (width, height) = parts
        .next()
        .and_then(|line| std::str::from_utf8(line).ok()?.split_once(' '))
        .and_then(|(w, h)| Some((w.parse::<u32>().ok()?, h.parse::<u32>().ok()?)))
        .filter(|(w, h)| (1..=max).contains(w) && (1..=max).contains(h))
        .ok_or(Failure::Invalid)?;
    if parts.next() != Some(b"255") {
        return Err(Failure::Invalid.into());
    }
    let pixels = parts.next().ok_or(Failure::Invalid)?;
    let length = width as usize * height as usize * 3;
    if pixels.len() != length {
        return Err(Failure::Invalid.into());
    }
    let start = data.len() - length;
    data.copy_within(start.., 0);
    data.truncate(length);
    RgbImage::from_raw(width, height, data).ok_or_else(|| Failure::Invalid.into())
}

pub(crate) fn page_count(file: &File, deadline: Instant) -> io::Result<u32> {
    let info = command("pdfinfo", &[INPUT], file, 128 * 1024, deadline)?;
    String::from_utf8_lossy(&info)
        .lines()
        .rev()
        .find_map(|line| line.strip_prefix("Pages:")?.trim().parse::<u32>().ok())
        .filter(|&count| count > 0)
        .ok_or_else(|| Failure::Invalid.into())
}

pub fn render(
    path: &Path,
    number: u32,
    fit: (u32, u32),
    expected: Option<&str>,
) -> io::Result<Page> {
    render_batch(path, &[number], fit, expected, || false, |_, page| Ok(page))?
        .pop()
        .ok_or_else(|| Failure::Invalid.into())
}

/// 首頁為必要頁，其餘頁可略過。共用檔案與頁數，在檢查版本前完成轉碼。
pub(crate) fn render_batch<T: Send>(
    path: &Path,
    numbers: &[u32],
    fit: (u32, u32),
    expected: Option<&str>,
    cancelled: impl Fn() -> bool,
    encode: impl Fn(u32, Page) -> io::Result<T> + Sync,
) -> io::Result<Vec<T>> {
    if !(1..=4).contains(&numbers.len())
        || numbers[0] == 0
        || !(1..=1600).contains(&fit.0)
        || !(1..=1200).contains(&fit.1)
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    let deadline = Instant::now() + TIMEOUT;
    read_unchanged(path, None, |file, metadata| {
        let revision = revision_key(metadata);
        if expected.is_some_and(|value| value != revision) {
            return Err(changed());
        }
        if metadata.len() > MAX_FILE {
            return Err(ErrorKind::FileTooLarge.into());
        }
        let mut signature = [0; 5];
        if file.read_exact(&mut signature).is_err() || !matches(&signature) {
            return Err(Failure::Invalid.into());
        }
        // 描述元提供相同的檔案，但 Poppler 重新開啟後會從檔案開頭讀取。
        let count = page_count(file, deadline)?;
        let draw = |number: u32| {
            if number == 0 || number > count {
                return Err(ErrorKind::InvalidInput.into());
            }
            let pixels = draw_page(file, number, fit, deadline)?;
            encode(
                number,
                Page {
                    pixels,
                    count,
                    revision: revision.clone(),
                },
            )
        };
        let mut result = Vec::with_capacity(numbers.len());
        for pair in numbers.chunks(2) {
            if !result.is_empty() && (cancelled() || Instant::now() >= deadline) {
                break;
            }
            // 最多兩張點陣圖同時在記憶體中。無法建立執行緒時依序處理。
            std::thread::scope(|scope| -> io::Result<()> {
                let other = pair.get(1).filter(|&&n| n <= count && !cancelled());
                let draw = &draw;
                let worker = other.and_then(|&n| {
                    std::thread::Builder::new()
                        .spawn_scoped(scope, move || draw(n))
                        .ok()
                });
                match draw(pair[0]) {
                    Ok(value) => result.push(value),
                    Err(error) if result.is_empty() => return Err(error),
                    Err(_) => {}
                }
                if let Some(&n) = other {
                    let value = match worker {
                        Some(job) => job.join().ok().and_then(Result::ok),
                        None => draw(n).ok(),
                    };
                    result.extend(value);
                }
                Ok(())
            })?;
        }
        Ok(result)
    })
}

fn draw_page(file: &File, number: u32, fit: (u32, u32), deadline: Instant) -> io::Result<RgbImage> {
    let scale = fit.0.max(fit.1);
    let args = [
        "-q",
        "-f",
        &number.to_string(),
        "-l",
        &number.to_string(),
        "-singlefile",
        "-scale-to",
        &scale.to_string(),
        INPUT,
    ];
    let limit = u64::from(scale + 1).pow(2) * 3 + 64 * 1024;
    let output = command("pdftoppm", &args, file, limit, deadline)?;
    let pixels = raster(output, scale + 1)?;
    let (w, h) = pixels.dimensions();
    let (max_w, max_h) = fit;
    let pixels = if w > max_w || h > max_h {
        let smaller =
            image::DynamicImage::ImageRgb8(pixels).resize(max_w, max_h, FilterType::Triangle);
        smaller.into_rgb8()
    } else {
        pixels
    };
    Ok(pixels)
}
