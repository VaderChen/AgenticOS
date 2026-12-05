use anyhow::{Context, Result, bail, ensure};
use std::{
    env,
    ffi::{OsStr, OsString},
    fs,
    io::{self, Read, Write},
    os::unix::{ffi::OsStrExt, fs::DirBuilderExt},
    path::{Path, PathBuf},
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

fn png_path(path: &Path) -> bool {
    path.extension()
        .and_then(OsStr::to_str)
        .is_some_and(|ext| ext.eq_ignore_ascii_case("png"))
}

fn destination(args: &mut impl Iterator<Item = OsString>) -> Result<PathBuf> {
    let (folder, name) = match args.next().as_deref() {
        None => {
            let pictures =
                PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?).join("Pictures");
            private_directory(&pictures)?;
            let folder = pictures.join("Screenshots");
            private_directory(&folder)?;
            (folder, None)
        }
        Some(flag) if flag == "--directory" => {
            let folder = PathBuf::from(args.next().context("缺少儲存目錄")?);
            (fs::canonicalize(folder)?, None)
        }
        Some(flag) if flag == "--output" => {
            let path = PathBuf::from(args.next().context("缺少輸出路徑")?);
            ensure!(path.is_absolute() && png_path(&path), "請指定 PNG 檔案路徑");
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
        format!("Screenshot_{stamp}.png").into()
    });
    Ok(folder.join(name))
}

pub fn encode(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let width = dimension(args.next())?;
    let height = dimension(args.next())?;
    let pixels = u64::from(width) * u64::from(height);
    ensure!(pixels > 0 && pixels <= 4096 * 4096, "圖片尺寸無效");

    let path = destination(&mut args)?;

    let mut staged = tempfile::Builder::new()
        .prefix(".screenshot-")
        .tempfile_in(path.parent().context("缺少儲存目錄")?)?;
    let mut encoder = png::Encoder::new(staged.as_file_mut(), width, height);
    encoder.set_color(png::ColorType::Rgb);
    encoder.set_depth(png::BitDepth::Eight);
    encoder.set_compression(png::Compression::Fast);
    let mut png = encoder.write_header()?;
    let mut rows = png.stream_writer()?;
    let mut input = io::stdin().lock();
    let expected = pixels * 3;
    ensure!(
        io::copy(&mut (&mut input).take(expected), &mut rows)? == expected,
        "畫面資料不完整"
    );
    ensure!(input.read(&mut [0])? == 0, "畫面資料長度不符");
    rows.finish()?;
    png.finish()?;
    staged.as_file().sync_all()?;

    staged
        .persist_noclobber(&path)
        .map_err(|failure| failure.error)
        .context("無法提交截圖檔案")?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub fn request(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    const USAGE: &str =
        "用法  agenticos --screenshot [--window | --area X,Y,寬,高] [--output 檔案.png]";
    let mut region = None;
    let mut window = false;
    let mut output = None;
    while let Some(arg) = args.next() {
        match arg.to_str() {
            Some("--help")
                if region.is_none() && !window && output.is_none() && args.next().is_none() =>
            {
                println!("{USAGE}");
                return Ok(());
            }
            Some("--window") if !window && region.is_none() => window = true,
            Some("--area") if !window && region.is_none() => {
                let coords = args.next().context("缺少擷取區域")?;
                let mut values = coords.to_str().unwrap_or_default().split(',');
                let mut coordinates = [0u32; 4];
                for value in &mut coordinates {
                    *value = values.next().context(USAGE)?.parse()?;
                }
                let [x, y, w, h] = coordinates;
                ensure!(values.next().is_none(), "{USAGE}");
                ensure!(w > 0 && h > 0, "擷取區域的寬和高必須大於零");
                region = Some(format!("a{x},{y},{w},{h}"));
            }
            Some("--output") if output.is_none() => {
                let path = std::path::absolute(args.next().context("缺少輸出路徑")?)?;
                ensure!(png_path(&path), "請指定 PNG 檔案路徑");
                output = Some(path);
            }
            _ => bail!("{USAGE}"),
        }
    }
    let mut message = region
        .unwrap_or_else(|| if window { "w" } else { "f" }.into())
        .into_bytes();
    message.push(b'\n');
    if let Some(path) = output {
        message.extend_from_slice(path.as_os_str().as_bytes());
    }
    super::open::capture(&message)
}
