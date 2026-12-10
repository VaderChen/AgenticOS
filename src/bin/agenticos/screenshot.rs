use anyhow::{Context, Result, bail, ensure};
use base64::{engine::general_purpose::STANDARD, write::EncoderWriter};
use std::{
    env,
    ffi::{OsStr, OsString},
    fs,
    io::{self, Read, Write},
    os::unix::{ffi::OsStrExt, fs::DirBuilderExt},
    path::{Path, PathBuf},
    time::Duration,
};

fn private_directory(path: &Path) -> Result<()> {
    match fs::DirBuilder::new().mode(0o700).create(path) {
        Ok(()) => (),
        Err(err) if err.kind() == io::ErrorKind::AlreadyExists => {
            ensure!(fs::symlink_metadata(path)?.is_dir(), "擷取目錄無法使用");
        }
        Err(err) => return Err(err.into()),
    }
    Ok(())
}

fn dimension(value: Option<OsString>) -> Result<u32> {
    Ok(value
        .as_deref()
        .and_then(OsStr::to_str)
        .context("圖片尺寸無效")?
        .parse()?)
}

fn has_extension(path: &Path, extension: &str) -> bool {
    path.extension()
        .and_then(OsStr::to_str)
        .is_some_and(|ext| ext.eq_ignore_ascii_case(extension))
}

fn destination(args: &mut impl Iterator<Item = OsString>, recording: bool) -> Result<PathBuf> {
    let (default_root, default_folder, prefix, extension) = if recording {
        ("Videos", "Recordings", "Screen-recording", "mkv")
    } else {
        ("Pictures", "Screenshots", "Screenshot", "png")
    };
    let (folder, name) = match args.next().as_deref() {
        None => {
            let pictures =
                PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?).join(default_root);
            private_directory(&pictures)?;
            let folder = pictures.join(default_folder);
            private_directory(&folder)?;
            (folder, None)
        }
        Some(flag) if flag == "--directory" => {
            let folder = PathBuf::from(args.next().context("缺少儲存目錄")?);
            (fs::canonicalize(folder)?, None)
        }
        Some(flag) if flag == "--output" => {
            let path = PathBuf::from(args.next().context("缺少輸出路徑")?);
            ensure!(
                path.is_absolute() && has_extension(&path, extension),
                "請指定 .{extension} 檔案路徑"
            );
            let folder = fs::canonicalize(path.parent().context("缺少儲存目錄")?)?;
            let name = path.file_name().context("缺少檔名")?.to_owned();
            (folder, Some(name))
        }
        Some(_) => bail!("截圖輸出參數無效"),
    };
    ensure!(
        args.next().is_none() && folder.is_dir(),
        "截圖儲存目錄無法使用"
    );
    let name = name.unwrap_or_else(|| {
        let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S-%3f");
        format!("{prefix}_{stamp}.{extension}").into()
    });
    Ok(folder.join(name))
}

fn write_png(
    output: impl Write,
    width: u32,
    height: u32,
    compression: png::Compression,
) -> Result<()> {
    let mut encoder = png::Encoder::new(output, width, height);
    encoder.set_color(png::ColorType::Rgb);
    encoder.set_depth(png::BitDepth::Eight);
    encoder.set_compression(compression);
    let mut png = encoder.write_header()?;
    let mut rows = png.stream_writer()?;
    let mut input = io::stdin().lock();
    let expected = u64::from(width) * u64::from(height) * 3;
    ensure!(
        io::copy(&mut (&mut input).take(expected), &mut rows)? == expected,
        "畫面資料不完整"
    );
    ensure!(input.read(&mut [0])? == 0, "畫面資料長度不符");
    rows.finish()?;
    png.finish()?;
    Ok(())
}

#[derive(Default)]
struct ClipboardPng {
    data: Vec<u8>,
    limit_reached: bool,
}

impl Write for ClipboardPng {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        const MAX_PNG: usize = super::paint_file::MAX_TRANSFER / 4 * 3;
        if bytes.len() > MAX_PNG - self.data.len() {
            self.limit_reached = true;
            return Err(io::ErrorKind::FileTooLarge.into());
        }
        self.data.write(bytes)
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn encode_clipboard(width: u32, height: u32) -> Result<()> {
    let mut out = io::stdout().lock();
    let pixels = u64::from(width) * u64::from(height);
    if pixels > super::paint_file::MAX_BITMAP as u64 / 4 {
        io::copy(
            &mut io::stdin().lock().take(pixels * 3 + 1),
            &mut io::sink(),
        )?;
        out.write_all(b"E\tlimit")?;
        return Ok(());
    }
    let mut png = ClipboardPng::default();
    let encoded = write_png(&mut png, width, height, png::Compression::Balanced);
    if png.limit_reached {
        io::copy(
            &mut io::stdin().lock().take(pixels * 3 + 1),
            &mut io::sink(),
        )?;
        out.write_all(b"E\tlimit")?;
        return Ok(());
    }
    encoded?;
    let mut base64 = EncoderWriter::new(&mut out, &STANDARD);
    base64.write_all(&png.data)?;
    base64.finish()?;
    Ok(())
}

pub fn encode(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let width = dimension(args.next())?;
    let height = dimension(args.next())?;
    let pixels = u64::from(width) * u64::from(height);
    ensure!(pixels > 0 && pixels <= 4096 * 4096, "圖片尺寸無效");
    let mut options = args.peekable();
    if options.peek().is_some_and(|flag| flag == "--clipboard") {
        options.next();
        ensure!(options.next().is_none(), "截圖輸出參數無效");
        return encode_clipboard(width, height);
    }
    let path = destination(&mut options, false)?;
    let mut staged = tempfile::Builder::new()
        .prefix(".screenshot-")
        .tempfile_in(path.parent().context("缺少儲存目錄")?)?;
    write_png(staged.as_file_mut(), width, height, png::Compression::Fast)?;
    staged.as_file().sync_all()?;

    staged
        .persist_noclobber(&path)
        .map_err(|failure| failure.error)
        .context("無法提交截圖檔案")?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub fn encode_recording(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let width = dimension(args.next())?;
    let height = dimension(args.next())?;
    let path = destination(&mut args, true)?;
    match fs::symlink_metadata(&path) {
        Ok(_) => bail!("錄影目的檔案已存在"),
        Err(error) if error.kind() == io::ErrorKind::NotFound => (),
        Err(error) => return Err(error.into()),
    }
    let mut staged = tempfile::Builder::new()
        .prefix(".screen-recording-")
        .tempfile_in(path.parent().context("缺少儲存目錄")?)?;
    super::screen_record::encode(
        io::stdin().lock(),
        io::BufWriter::new(staged.as_file_mut()),
        width,
        height,
    )?;
    staged.as_file().sync_all()?;
    staged
        .persist_noclobber(&path)
        .map_err(|failure| failure.error)
        .context("無法提交錄影檔案")?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub fn request_recording(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let first = args.next();
    if first.as_deref() == Some(OsStr::new("stop")) {
        ensure!(
            args.next().is_none(),
            "用法  agenticos --screen-record stop"
        );
        return super::open::stop_recording();
    }
    request_capture(first.into_iter().chain(args), true)
}

pub fn request(args: impl Iterator<Item = OsString>) -> Result<()> {
    request_capture(args, false)
}

fn request_capture(mut args: impl Iterator<Item = OsString>, recording: bool) -> Result<()> {
    const MAX_DELAY: u32 = 60;
    const USAGE: &str = "用法  agenticos --screenshot [--window | --area X,Y,寬,高 | --select] [--delay 0–60] [--output 檔案.png | --clipboard]\n  --select 在桌面拖曳選區，選定後開始倒數。選區或倒數期間按 Esc 可取消。";
    let usage = if recording {
        "用法  agenticos --screen-record [--area X,Y,寬,高 | --select] [--delay 0–60] [--output 檔案.mkv]\n  以 agenticos --screen-record stop 或桌面停止按鈕結束錄影。"
    } else {
        USAGE
    };
    let extension = if recording { "mkv" } else { "png" };
    let mut region = None;
    let mut window = false;
    let mut interactive = false;
    let mut delay = None;
    let mut output = None;
    let mut clipboard = false;
    while let Some(arg) = args.next() {
        match arg.to_str() {
            Some("--help")
                if region.is_none()
                    && !window
                    && !interactive
                    && delay.is_none()
                    && !clipboard
                    && output.is_none()
                    && args.next().is_none() =>
            {
                println!("{usage}");
                return Ok(());
            }
            Some("--window") if !recording && !window && !interactive && region.is_none() => {
                window = true
            }
            Some("--select") if !window && !interactive && region.is_none() => interactive = true,
            Some("--area") if !window && !interactive && region.is_none() => {
                let coords = args.next().context("缺少擷取區域")?;
                let mut values = coords.to_str().unwrap_or_default().split(',');
                let mut coordinates = [0u32; 4];
                for value in &mut coordinates {
                    *value = values.next().context(usage)?.parse()?;
                }
                let [x, y, w, h] = coordinates;
                ensure!(values.next().is_none(), "{usage}");
                ensure!(w > 0 && h > 0, "擷取區域的寬和高必須大於零");
                region = Some(format!("a{x},{y},{w},{h}"));
            }
            Some("--delay") if delay.is_none() => {
                let value = args.next().context("缺少倒數秒數")?;
                let seconds: u32 = value
                    .to_str()
                    .context("無效的倒數秒數")?
                    .parse()
                    .context("倒數須為 0 至 60 秒的整數")?;
                ensure!(seconds <= MAX_DELAY, "倒數須為 0 至 60 秒的整數");
                delay = Some(seconds);
            }
            Some("--output") if output.is_none() => {
                let path = std::path::absolute(args.next().context("缺少輸出路徑")?)?;
                ensure!(
                    has_extension(&path, extension),
                    "請指定 .{extension} 檔案路徑"
                );
                output = Some(path);
            }
            Some("--clipboard") if !recording && !clipboard => clipboard = true,
            _ => bail!("{usage}"),
        }
    }
    ensure!(!clipboard || output.is_none(), "{usage}");
    let delay = delay.unwrap_or(0);
    let mode = region.unwrap_or_else(|| {
        if interactive {
            "i"
        } else if window {
            "w"
        } else {
            "f"
        }
        .into()
    });
    let mut message = Vec::new();
    if recording {
        message.push(b'v');
    } else if clipboard {
        message.push(b'c');
    }
    if delay != 0 {
        message.extend_from_slice(format!("d{delay}:").as_bytes());
    }
    message.extend_from_slice(mode.as_bytes());
    message.push(b'\n');
    if let Some(path) = output {
        message.extend_from_slice(path.as_os_str().as_bytes());
    }
    let wait = 30 + u64::from(delay) + if interactive { 120 } else { 0 };
    super::open::capture(
        &message,
        clipboard,
        (!recording).then(|| Duration::from_secs(wait)),
    )
}
